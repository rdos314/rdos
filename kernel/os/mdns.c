/*#######################################################################
# RDOS operating system
# Copyright (C) 1988-2026, Leif Ekblad
#
# MIT License
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.
#
# The author of this program may be contacted at leif@rdos.net
#
# mdns.c
# Multicast DNS responder (RFC 6762)
#
# Owns two unique records: <label>.local (A) and the reverse name of
# our IP address (PTR). The label is the first label of the HOST
# environment variable. The responder is only enabled when HOST is
# defined. Resolving .local names (dns.c) works without it.
#
# The mDNS thread probes for the name (8.1), renames on conflict
# (label-2, label-3, ...), announces (8.3), sends rate limited and
# deferred multicast responses (6, 7.2) and starts over on address
# change (8, 8.4) or conflict (9).
#
# The UDP callback answers legacy (6.7) and unicast-response (5.4)
# queries directly, applies known-answer suppression (7.1), handles
# simultaneous probe tiebreaking (8.2) and detects conflicts.
# Negative answers use NSEC records (6.1).
#
########################################################################*/

#include <string.h>

#include "rdos.h"
#include "rdosdev.h"
#include "dnsmsg.h"
#include "ipcache.h"
#include "mdns.h"

#define MDNS_TTL            120         /* TTL of host records */
#define MDNS_LEGACY_TTL     10          /* max TTL in legacy unicast replies */
#define MDNS_IP_TTL         255
#define MDNS_MSG_SIZE       1024

#define MDNS_QU             0x8000      /* unicast-response bit in qclass */

#define TICKS_PER_MS        1193
#define MS(x)               ((long long)(x) * TICKS_PER_MS)

#define CONFLICT_COUNT      15          /* 15 conflicts in 10 s => 5 s delay (8.1) */

#define UDP_PROTOCOL        17
#define UDP_HEADER_SIZE     8

/* states */

#define STATE_IDLE          0           /* no IP address, or waiting */
#define STATE_PROBING       1
#define STATE_ACTIVE        2           /* name is ours */

/* records */

#define REC_A               0
#define REC_PTR             1
#define REC_NSEC_HOST       2
#define REC_NSEC_REV        3
#define REC_COUNT           4

#define BIT_A               (1 << REC_A)
#define BIT_PTR             (1 << REC_PTR)
#define BIT_NSEC_HOST       (1 << REC_NSEC_HOST)
#define BIT_NSEC_REV        (1 << REC_NSEC_REV)

#define UserGate_get_thread     0x3e 0x67 0x9a 30 0 0 0 3 0
#define UserGate_get_ip_address 0x3e 0x67 0x9a 100 0 0 0 3 0
#define UserGate_get_ip_mask    0x3e 0x67 0x9a 0x5d 1 0 0 3 0

/* names and timing, protected by Lock */

struct TMdnsState
{
    int State;
    long Ip;
    char Host[DNS_MAX_LABEL + 8];
    char Reverse[DNS_REVERSE_SIZE];
    long long LastMc[REC_COUNT];
};

struct TMdnsWork
{
    struct TMdnsState Snap;
    char Name[DNS_MAX_NAME + 2];
    unsigned char Rdata[DNS_MAX_NAME + 6];
    unsigned char Msg[MDNS_MSG_SIZE];
};

struct TMdnsRecord
{
    int Type;
    int Class;
    long Ttl;
    int RdPos;
    int RdLen;
};

typedef void __far (TUdpListenCallback)();

extern long GetIpAddress(void);
#pragma aux GetIpAddress = \
    UserGate_get_ip_address \
    __value [__edx]

extern long GetIpMask(void);
#pragma aux GetIpMask = \
    UserGate_get_ip_mask \
    __value [__edx]

extern unsigned short GetThread(void);
#pragma aux GetThread = \
    UserGate_get_thread \
    __value [__ax]

/* ip.asm: selector of host name from HOST environment variable, 0 if not defined */

extern unsigned short get_env_host_name(void);
#pragma aux get_env_host_name "*" __value [__ax] __modify [__eax]

/* RdosCreateIpHeader in rdosdev.h has an invalid register spec for options */

extern char *CreateIpHeader(char protocol, char ttl, int size, long dest_ip, int options_sel, long options_offset);
#pragma aux CreateIpHeader = \
    "push ds" \
    "mov ds,ebx" \
    OsGate_create_ip_header \
    "pop ds" \
    __parm [__al] [__ah] [__ecx] [__edx] [__ebx] [__esi] \
    __value [__es __edi]

extern void ListenUdpPort(int port, TUdpListenCallback *callback);
#pragma aux ListenUdpPort = \
    OsGate_listen_udp_port \
    __parm [__si] [__es __edi]

static char NoOptions = 0;

static struct TSpinlock Lock;
static struct TMdnsState State;
static int Conflict;                    /* conflicting response seen */
static int ProbeLost;                   /* lost simultaneous probe tiebreak */
static int Pending;                     /* records to multicast */
static long long PendTime;

static char BaseLabel[DNS_MAX_LABEL + 1];
static int Suffix = 1;
static int ThreadId;

static long long ConflictTime[CONFLICT_COUNT];
static int ConflictIndex;

/*##########################################################################
#
#   Name       : Now
#
#   Purpose....: Get system time (1193 ticks per ms)
#
##########################################################################*/
static long long Now()
{
    return RdosGetLongSysTime();
}

/*##########################################################################
#
#   Name       : WaitUntil
#
#   Purpose....: Wait until time, or until signalled
#
##########################################################################*/
static void WaitUntil(long long t)
{
    if (t > Now())
        RdosWaitForSignalWithTimeout((long)(t >> 32), (long)t);
}

/*##########################################################################
#
#   Name       : Wake
#
#   Purpose....: Wake mDNS thread
#
##########################################################################*/
static void Wake()
{
    if (ThreadId)
        RdosSignal(ThreadId);
}

/*##########################################################################
#
#   Name       : TakeSnapshot
#
#   Purpose....: Copy state
#
##########################################################################*/
static void TakeSnapshot(struct TMdnsState *snap)
{
    short int flags;

    flags = RdosRequestSpinlock(&Lock);
    memcpy(snap, &State, sizeof(struct TMdnsState));
    RdosReleaseSpinlock(&Lock, flags);
}

/*##########################################################################
#
#   Name       : MdnsGetMyIp
#
#   Purpose....: Get our IP address
#
##########################################################################*/
long MdnsGetMyIp()
{
    return GetIpAddress();
}

/*##########################################################################
#
#   Name       : MdnsGetLocalName
#
#   Purpose....: Get our mDNS name
#
#   Returns....: Length of name, 0 if the responder doesn't own a name
#
##########################################################################*/
int MdnsGetLocalName(char *buf, int size)
{
    short int flags;
    int len = 0;

    flags = RdosRequestSpinlock(&Lock);

    if (State.State == STATE_ACTIVE)
    {
        len = strlen(State.Host);
        if (len < size)
            strcpy(buf, State.Host);
        else
            len = 0;
    }

    RdosReleaseSpinlock(&Lock, flags);
    return len;
}

/*##########################################################################
#
#   Name       : MdnsIsLocalName
#
#   Purpose....: Check if name ends with .local
#
##########################################################################*/
int MdnsIsLocalName(const char *name)
{
    int len = strlen(name);

    if (len && name[len - 1] == '.')
        len--;

    if (len <= 6)
        return 0;

    name += len - 6;

    return name[0] == '.' &&
           (name[1] | 0x20) == 'l' &&
           (name[2] | 0x20) == 'o' &&
           (name[3] | 0x20) == 'c' &&
           (name[4] | 0x20) == 'a' &&
           (name[5] | 0x20) == 'l';
}

/*##########################################################################
#
#   Name       : GetBaseLabel
#
#   Purpose....: Get first label of HOST
#
#   Returns....: TRUE if HOST is defined and valid
#
##########################################################################*/
static int GetBaseLabel()
{
    unsigned short sel;
    const char *host;
    int len = 0;

    sel = get_env_host_name();
    if (!sel)
        return 0;

    host = (const char *)RdosSelectorToPointer(sel);
    if (!GetHostNameSize(host))
        return 0;

    while (host[len] && host[len] != '.')
        len++;

    if (len == 0 || len > DNS_MAX_LABEL)
        return 0;

    memcpy(BaseLabel, host, len);
    BaseLabel[len] = 0;
    return 1;
}

/*##########################################################################
#
#   Name       : SetHostName
#
#   Purpose....: Set State.Host from base label and suffix
#                (label, label-2, label-3, ...). Caller holds Lock
#
##########################################################################*/
static void SetHostName()
{
    char num[12];
    int numlen = 0;
    int len;
    int val;

    len = strlen(BaseLabel);

    if (Suffix > 1)
    {
        val = Suffix;
        while (val)
        {
            num[numlen++] = (char)('0' + val % 10);
            val /= 10;
        }

        if (len + numlen + 1 > DNS_MAX_LABEL)
            len = DNS_MAX_LABEL - numlen - 1;
    }

    memcpy(State.Host, BaseLabel, len);

    if (Suffix > 1)
    {
        State.Host[len++] = '-';
        while (numlen)
            State.Host[len++] = num[--numlen];
    }

    strcpy(State.Host + len, ".local");
}

/*##########################################################################
#
#   Name       : IsOnLink
#
#   Purpose....: Check if address is on our subnet (11)
#
##########################################################################*/
static int IsOnLink(long ip, long my_ip)
{
    long mask = GetIpMask();

    return (ip & mask) == (my_ip & mask);
}

/*##########################################################################
#
#   Name       : SendUdp
#
#   Purpose....: Send UDP datagram from port 5353 with IP TTL 255
#
##########################################################################*/
static void SendUdp(long dest_ip, int dest_port, const unsigned char *msg, int size)
{
    unsigned char *data;
    unsigned long sum;
    int len = size + UDP_HEADER_SIZE;
    int i;

    data = (unsigned char *)CreateIpHeader(UDP_PROTOCOL, (char)MDNS_IP_TTL, len, dest_ip,
                                           RdosPointerToSelector(&NoOptions), RdosPointerToOffset(&NoOptions));
    if (RdosPointerToSelector(data) == 0)
        return;

    DnsPut16(data, MDNS_PORT);
    DnsPut16(data + 2, dest_port);
    DnsPut16(data + 4, len);
    DnsPut16(data + 6, 0);
    memcpy(data + UDP_HEADER_SIZE, msg, size);

    /* pseudo header: source & destination IP are the last 8 bytes of the IP header */

    sum = UDP_PROTOCOL + len;

    for (i = -8; i < len - 1; i += 2)
        sum += (data[i] << 8) | data[i + 1];

    if (len & 1)
        sum += data[len - 1] << 8;

    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);

    sum = ~sum & 0xFFFF;
    if (sum == 0)
        sum = 0xFFFF;

    DnsPut16(data + 6, (int)sum);
    RdosSendIp((char *)data);
}

/*##########################################################################
#
#   Name       : PutRecord
#
#   Purpose....: Append resource record to message
#
#   Returns....: New position, -1 if it doesn't fit
#
##########################################################################*/
static int PutRecord(unsigned char *msg, int pos, const char *name, int type, int cls, long ttl, const unsigned char *rdata, int rdlen)
{
    int len;

    if (pos < 0 || pos + DNS_MAX_NAME + 2 + 10 + rdlen > MDNS_MSG_SIZE)
        return -1;

    len = DnsEncodeName(msg + pos, name);
    if (!len)
        return -1;

    pos += len;
    DnsPut16(msg + pos, type);
    DnsPut16(msg + pos + 2, cls);
    DnsPut32(msg + pos + 4, ttl);
    DnsPut16(msg + pos + 8, rdlen);
    pos += 10;

    memcpy(msg + pos, rdata, rdlen);
    return pos + rdlen;
}

/*##########################################################################
#
#   Name       : PutNsec
#
#   Purpose....: Append NSEC record asserting that name only has
#                records of the given type (6.1)
#
##########################################################################*/
static int PutNsec(struct TMdnsWork *work, int pos, const char *name, int type, int cls, long ttl)
{
    int len;
    int bytes = type / 8 + 1;

    len = DnsEncodeName(work->Rdata, name);
    if (!len)
        return -1;

    work->Rdata[len] = 0;
    work->Rdata[len + 1] = (unsigned char)bytes;
    memset(work->Rdata + len + 2, 0, bytes);
    work->Rdata[len + 2 + type / 8] = (unsigned char)(0x80 >> (type % 8));

    return PutRecord(work->Msg, pos, name, DNS_TYPE_NSEC, cls, ttl, work->Rdata, len + 2 + bytes);
}

/*##########################################################################
#
#   Name       : PutRecords
#
#   Purpose....: Append our records. A & PTR go to the answer
#                section, NSEC to the additional section
#
#   Returns....: New position, -1 if it doesn't fit
#
##########################################################################*/
static int PutRecords(struct TMdnsWork *work, int pos, int bits, int legacy)
{
    struct TMdnsState *snap = &work->Snap;
    struct TDnsHeader *hdr = (struct TDnsHeader *)work->Msg;
    int cls;
    long ttl;
    int len;
    int an = 0;
    int ar = 0;

    if (legacy)
    {
        cls = DNS_CLASS_IN;
        ttl = MDNS_LEGACY_TTL;
    }
    else
    {
        cls = DNS_CLASS_IN | DNS_CLASS_FLAG;
        ttl = MDNS_TTL;
    }

    if (bits & BIT_A)
    {
        pos = PutRecord(work->Msg, pos, snap->Host, DNS_TYPE_A, cls, ttl, (const unsigned char *)&snap->Ip, 4);
        an++;
    }

    if (bits & BIT_PTR)
    {
        len = DnsEncodeName(work->Rdata, snap->Host);
        pos = PutRecord(work->Msg, pos, snap->Reverse, DNS_TYPE_PTR, cls, ttl, work->Rdata, len);
        an++;
    }

    if (bits & BIT_NSEC_HOST)
    {
        if (pos >= 0)
            pos = PutNsec(work, pos, snap->Host, DNS_TYPE_A, cls, ttl);
        ar++;
    }

    if (bits & BIT_NSEC_REV)
    {
        if (pos >= 0)
            pos = PutNsec(work, pos, snap->Reverse, DNS_TYPE_PTR, cls, ttl);
        ar++;
    }

    DnsPut16((unsigned char *)&hdr->AnCount, an);
    DnsPut16((unsigned char *)&hdr->ArCount, ar);
    return pos;
}

/*##########################################################################
#
#   Name       : SendResponse
#
#   Purpose....: Send mDNS response (id 0, no questions)
#
##########################################################################*/
static void SendResponse(struct TMdnsWork *work, long ip, int port, int bits)
{
    struct TDnsHeader *hdr = (struct TDnsHeader *)work->Msg;
    int pos;

    memset(hdr, 0, sizeof(struct TDnsHeader));
    DnsPut16((unsigned char *)&hdr->Flags, DNS_FLAG_RESPONSE | DNS_FLAG_AUTHORITY);

    pos = PutRecords(work, sizeof(struct TDnsHeader), bits, 0);
    if (pos > 0)
        SendUdp(ip, port, work->Msg, pos);
}

/*##########################################################################
#
#   Name       : SendMulticast
#
#   Purpose....: Multicast records and note the time
#
##########################################################################*/
static void SendMulticast(struct TMdnsWork *work, int bits)
{
    short int flags;
    long long now;
    int i;

    TakeSnapshot(&work->Snap);
    if (work->Snap.State != STATE_ACTIVE)
        return;

    SendResponse(work, MDNS_GROUP, MDNS_PORT, bits);

    now = Now();
    flags = RdosRequestSpinlock(&Lock);

    for (i = 0; i < REC_COUNT; i++)
        if (bits & (1 << i))
            State.LastMc[i] = now;

    RdosReleaseSpinlock(&Lock, flags);
}

/*##########################################################################
#
#   Name       : SendProbe
#
#   Purpose....: Send probe for host name: QU question of type ANY,
#                proposed A record in authority section (8.1, 8.2)
#
##########################################################################*/
static void SendProbe(struct TMdnsWork *work)
{
    struct TMdnsState *snap = &work->Snap;
    struct TDnsHeader *hdr = (struct TDnsHeader *)work->Msg;
    int pos;
    int len;

    memset(hdr, 0, sizeof(struct TDnsHeader));
    DnsPut16((unsigned char *)&hdr->QdCount, 1);
    DnsPut16((unsigned char *)&hdr->NsCount, 1);

    pos = sizeof(struct TDnsHeader);
    len = DnsEncodeName(work->Msg + pos, snap->Host);
    if (!len)
        return;

    pos += len;
    DnsPut16(work->Msg + pos, DNS_TYPE_ANY);
    DnsPut16(work->Msg + pos + 2, DNS_CLASS_IN | MDNS_QU);
    pos += 4;

    pos = PutRecord(work->Msg, pos, snap->Host, DNS_TYPE_A, DNS_CLASS_IN, MDNS_TTL, (const unsigned char *)&snap->Ip, 4);
    if (pos > 0)
        SendUdp(MDNS_GROUP, MDNS_PORT, work->Msg, pos);
}

/*##########################################################################
#
#   Name       : ReadRecord
#
#   Purpose....: Parse resource record. The name goes to work->Name,
#                which is empty if the name cannot be decoded
#
#   Returns....: Position after record, -1 if invalid
#
##########################################################################*/
static int ReadRecord(struct TMdnsWork *work, const unsigned char *msg, int size, int pos, struct TMdnsRecord *rec)
{
    if (DnsReadName(msg, size, pos, work->Name, sizeof(work->Name)) < 0)
        work->Name[0] = 0;

    pos = DnsSkipName(msg, size, pos);
    if (pos < 0 || pos + 10 > size)
        return -1;

    rec->Type = DnsGet16(msg + pos);
    rec->Class = DnsGet16(msg + pos + 2) & DNS_CLASS_MASK;
    rec->Ttl = ((long)DnsGet16(msg + pos + 4) << 16) | DnsGet16(msg + pos + 6);
    rec->RdLen = DnsGet16(msg + pos + 8);
    rec->RdPos = pos + 10;

    pos = rec->RdPos + rec->RdLen;
    if (pos > size)
        return -1;

    return pos;
}

/*##########################################################################
#
#   Name       : IsOurA
#
#   Purpose....: Check if record has the type, class & rdata of our
#                A record (name is checked by caller)
#
##########################################################################*/
static int IsOurA(struct TMdnsWork *work, const unsigned char *msg, struct TMdnsRecord *rec)
{
    return rec->Type == DNS_TYPE_A &&
           rec->Class == DNS_CLASS_IN &&
           rec->RdLen == 4 &&
           memcmp(msg + rec->RdPos, &work->Snap.Ip, 4) == 0;
}

/*##########################################################################
#
#   Name       : CompareRecord
#
#   Purpose....: Lexicographical comparison for probe tiebreaking (8.2)
#
#   Returns....: <0, 0 or >0
#
##########################################################################*/
static int CompareRecord(int cls1, int type1, const unsigned char *data1, int len1,
                         int cls2, int type2, const unsigned char *data2, int len2)
{
    int i;

    if (cls1 != cls2)
        return cls1 - cls2;

    if (type1 != type2)
        return type1 - type2;

    for (i = 0; i < len1 && i < len2; i++)
        if (data1[i] != data2[i])
            return data1[i] - data2[i];

    return len1 - len2;
}

/*##########################################################################
#
#   Name       : HandleProbe
#
#   Purpose....: Simultaneous probe tiebreaking while we probe (8.2).
#                pos is the position after the questions
#
##########################################################################*/
static void HandleProbe(struct TMdnsWork *work, const unsigned char *msg, int size, int pos)
{
    const struct TDnsHeader *hdr = (const struct TDnsHeader *)msg;
    struct TMdnsRecord rec;
    const unsigned char *min = 0;
    int mincls = 0;
    int mintype = 0;
    int minlen = 0;
    int count = 0;
    int skip;
    int res;
    short int flags;

    skip = DnsGet16((const unsigned char *)&hdr->AnCount);
    res = DnsGet16((const unsigned char *)&hdr->NsCount);

    while (skip--)
    {
        pos = ReadRecord(work, msg, size, pos, &rec);
        if (pos < 0)
            return;
    }

    /* find the lexicographically earliest of their records for our name */

    while (res--)
    {
        pos = ReadRecord(work, msg, size, pos, &rec);
        if (pos < 0)
            return;

        if (DnsSameName(work->Name, work->Snap.Host))
        {
            count++;
            if (!min || CompareRecord(rec.Class, rec.Type, msg + rec.RdPos, rec.RdLen, mincls, mintype, min, minlen) < 0)
            {
                min = msg + rec.RdPos;
                mincls = rec.Class;
                mintype = rec.Type;
                minlen = rec.RdLen;
            }
        }
    }

    if (!count)
        return;

    /* our set is a single A record. Identical sets are no conflict */

    res = CompareRecord(DNS_CLASS_IN, DNS_TYPE_A, (const unsigned char *)&work->Snap.Ip, 4, mincls, mintype, min, minlen);

    if (res < 0 || (res == 0 && count > 1))
    {
        flags = RdosRequestSpinlock(&Lock);
        if (State.State == STATE_PROBING)
            ProbeLost = 1;
        RdosReleaseSpinlock(&Lock, flags);
        Wake();
    }
}

/*##########################################################################
#
#   Name       : HandleResponse
#
#   Purpose....: Check response for conflicts (8.1, 9)
#
##########################################################################*/
static void HandleResponse(struct TMdnsWork *work, long src_ip, int src_port, const unsigned char *msg, int size)
{
    const struct TDnsHeader *hdr = (const struct TDnsHeader *)msg;
    struct TMdnsRecord rec;
    int count;
    int pos;
    int conflict = 0;
    short int flags;

    if (src_port != MDNS_PORT || !IsOnLink(src_ip, work->Snap.Ip))
        return;

    if (work->Snap.State != STATE_PROBING && work->Snap.State != STATE_ACTIVE)
        return;

    pos = sizeof(struct TDnsHeader);
    count = DnsGet16((const unsigned char *)&hdr->QdCount);

    while (count--)
    {
        pos = DnsSkipName(msg, size, pos);
        if (pos < 0 || pos + 4 > size)
            return;
        pos += 4;
    }

    count = DnsGet16((const unsigned char *)&hdr->AnCount) +
            DnsGet16((const unsigned char *)&hdr->NsCount) +
            DnsGet16((const unsigned char *)&hdr->ArCount);

    while (count-- && !conflict)
    {
        pos = ReadRecord(work, msg, size, pos, &rec);
        if (pos < 0)
            return;

        if (rec.Ttl == 0 || !DnsSameName(work->Name, work->Snap.Host))
            continue;

        if (IsOurA(work, msg, &rec))
            continue;

        if (work->Snap.State == STATE_PROBING)
            conflict = 1;               /* any other record with the name */
        else if (rec.Type == DNS_TYPE_A && rec.Class == DNS_CLASS_IN)
            conflict = 1;               /* our A record with other rdata */
    }

    if (conflict)
    {
        flags = RdosRequestSpinlock(&Lock);
        if (State.State == work->Snap.State && !strcmp(State.Host, work->Snap.Host))
            Conflict = 1;
        RdosReleaseSpinlock(&Lock, flags);
        Wake();
    }
}

/*##########################################################################
#
#   Name       : SendLegacy
#
#   Purpose....: Answer legacy unicast query: same id, questions
#                repeated, no cache-flush bit, TTL max 10 s (6.7)
#
##########################################################################*/
static void SendLegacy(struct TMdnsWork *work, long ip, int port, const unsigned char *query, int qend, int bits)
{
    const struct TDnsHeader *hdr = (const struct TDnsHeader *)query;
    struct TDnsHeader *resp = (struct TDnsHeader *)work->Msg;
    int pos;

    if (qend > MDNS_MSG_SIZE / 2)
        return;

    memset(resp, 0, sizeof(struct TDnsHeader));
    DnsPut16((unsigned char *)&resp->Flags, DNS_FLAG_RESPONSE | DNS_FLAG_AUTHORITY);
    resp->Id = hdr->Id;
    resp->QdCount = hdr->QdCount;
    memcpy(work->Msg + sizeof(struct TDnsHeader), query + sizeof(struct TDnsHeader), qend - sizeof(struct TDnsHeader));

    pos = PutRecords(work, qend, bits, 1);
    if (pos > 0)
        SendUdp(ip, port, work->Msg, pos);
}

/*##########################################################################
#
#   Name       : HandleQuery
#
#   Purpose....: Answer query if it asks for our records
#
##########################################################################*/
static void HandleQuery(struct TMdnsWork *work, long src_ip, int src_port, const unsigned char *query, int size)
{
    const struct TDnsHeader *hdr = (const struct TDnsHeader *)query;
    struct TMdnsState *snap = &work->Snap;
    struct TMdnsRecord rec;
    long long now;
    long long t;
    long long limit;
    int legacy;
    int local;
    int probe = 0;
    int truncated;
    int ubits = 0;
    int mbits = 0;
    int known = 0;
    int bits;
    int count;
    int qtype;
    int qclass;
    int pos;
    int qend;
    int i;
    short int flags;

    legacy = src_port != MDNS_PORT;
    local = IsOnLink(src_ip, snap->Ip);
    truncated = DnsGet16((const unsigned char *)&hdr->Flags) & DNS_FLAG_TRUNCATED;

    /* unicast replies only go to our subnet (11) */

    if (legacy && !local)
        return;

    /* questions */

    count = DnsGet16((const unsigned char *)&hdr->QdCount);
    pos = sizeof(struct TDnsHeader);

    while (count--)
    {
        if (DnsReadName(query, size, pos, work->Name, sizeof(work->Name)) < 0)
            work->Name[0] = 0;

        pos = DnsSkipName(query, size, pos);
        if (pos < 0 || pos + 4 > size)
            return;

        qtype = DnsGet16(query + pos);
        qclass = DnsGet16(query + pos + 2);
        pos += 4;

        if ((qclass & DNS_CLASS_MASK) != DNS_CLASS_IN && (qclass & DNS_CLASS_MASK) != DNS_CLASS_ANY)
            continue;

        bits = 0;

        if (DnsSameName(work->Name, snap->Host))
        {
            if (hdr->NsCount)
                probe = 1;

            /* A plus NSEC saying there is nothing else (no AAAA) (6.1, 6.2) */

            if (qtype == DNS_TYPE_A || qtype == DNS_TYPE_ANY)
                bits |= BIT_A | BIT_NSEC_HOST;
            else
                bits |= BIT_NSEC_HOST;
        }

        if (DnsSameName(work->Name, snap->Reverse))
        {
            if (qtype == DNS_TYPE_PTR || qtype == DNS_TYPE_ANY)
                bits |= BIT_PTR;
            else
                bits |= BIT_NSEC_REV;
        }

        if (qclass & MDNS_QU)
            ubits |= bits;
        else
            mbits |= bits;
    }

    if (snap->State == STATE_PROBING)
    {
        if (probe && !legacy)
            HandleProbe(work, query, size, pos);
        return;
    }

    if (snap->State != STATE_ACTIVE)
        return;

    qend = pos;

    /* known-answer suppression (7.1) */

    count = DnsGet16((const unsigned char *)&hdr->AnCount);

    while (count--)
    {
        pos = ReadRecord(work, query, size, pos, &rec);
        if (pos < 0)
            break;

        if (rec.Ttl < MDNS_TTL / 2)
            continue;

        if (DnsSameName(work->Name, snap->Host) && IsOurA(work, query, &rec))
            known |= BIT_A;
        else if (DnsSameName(work->Name, snap->Reverse) &&
                 rec.Type == DNS_TYPE_PTR && rec.Class == DNS_CLASS_IN &&
                 DnsReadName(query, size, rec.RdPos, work->Name, sizeof(work->Name)) >= 0 &&
                 DnsSameName(work->Name, snap->Host))
            known |= BIT_PTR;
    }

    if (legacy)
    {
        bits = (ubits | mbits) & ~known;
        if (bits)
            SendLegacy(work, src_ip, src_port, query, qend, bits);
        return;
    }

    ubits &= ~known;
    mbits &= ~known;

    /* unicast-response questions (5.4). Multicast instead if the
       querier is not on our subnet, or if the record was not
       multicast within a quarter of its TTL. Probes always get the
       unicast answer */

    now = Now();

    if (!local)
    {
        mbits |= ubits;
        ubits = 0;
    }

    for (i = 0; i < REC_COUNT; i++)
    {
        bits = 1 << i;
        if ((ubits & bits) && now - snap->LastMc[i] >= MS(MDNS_TTL * 1000L / 4))
        {
            mbits |= bits;
            if (!probe)
                ubits &= ~bits;
        }
    }

    if (ubits)
        SendResponse(work, src_ip, src_port, ubits);

    /* schedule multicast: max one per second and record, 250 ms
       when defending against a probe (6). Truncated queries are
       answered after 400-500 ms, so the known answers in the
       following packets can be applied (7.2) */

    limit = MS(probe ? 250 : 1000);

    flags = RdosRequestSpinlock(&Lock);

    if (State.State == STATE_ACTIVE)
    {
        Pending &= ~known;

        t = now;
        if (truncated)
            t += MS(400 + RdosGetRandom(100));

        if (mbits)
        {
            for (i = 0; i < REC_COUNT; i++)
                if ((mbits & (1 << i)) && State.LastMc[i] + limit > t)
                    t = State.LastMc[i] + limit;

            if (!Pending || t > PendTime)
                PendTime = t;

            Pending |= mbits;
        }
        else if (Pending && truncated && t > PendTime)
            PendTime = t;
    }

    RdosReleaseSpinlock(&Lock, flags);

    if (mbits)
        Wake();
}

/*##########################################################################
#
#   Name       : MdnsReceive
#
#   Purpose....: UDP port 5353 callback
#
#   In params..: EDX        Source IP
#                AX         Source port
#                CX         Size
#                ES:EDI     Data
#   Returns....: CX         0 (replies are sent separately)
#
##########################################################################*/
#pragma aux MdnsReceive "*" rdosdev parm routine [edx] [eax] [ecx] [es edi] value [ecx] modify exact []
int __far MdnsReceive(long src_ip, int src_port, int size, unsigned char *data)
{
    struct TMdnsWork *work;
    int msgflags;

    src_port &= 0xFFFF;
    size &= 0xFFFF;

    if (size < (int)sizeof(struct TDnsHeader))
        return 0;

    /* non-zero opcode or rcode: ignore (18.3, 18.11) */

    msgflags = DnsGet16(data + 2);
    if (msgflags & (DNS_FLAG_OPCODE | DNS_FLAG_RCODE))
        return 0;

    work = (struct TMdnsWork *)RdosAllocateSmallGlobalMem(sizeof(struct TMdnsWork));
    TakeSnapshot(&work->Snap);

    if (work->Snap.State != STATE_IDLE)
    {
        if (msgflags & DNS_FLAG_RESPONSE)
            HandleResponse(work, src_ip, src_port, data, size);
        else
            HandleQuery(work, src_ip, src_port, data, size);
    }

    RdosFreeMem(RdosPointerToSelector(work));
    return 0;
}

/*##########################################################################
#
#   Name       : SetState
#
#   Purpose....: Change state and clear events
#
##########################################################################*/
static void SetState(int state, long ip)
{
    short int flags;

    flags = RdosRequestSpinlock(&Lock);

    if (State.Ip != ip)
    {
        State.Ip = ip;
        DnsReverseName(ip, State.Reverse);
        memset(State.LastMc, 0, sizeof(State.LastMc));
    }

    State.State = state;
    Conflict = 0;
    ProbeLost = 0;
    Pending = 0;

    RdosReleaseSpinlock(&Lock, flags);
}

/*##########################################################################
#
#   Name       : Rename
#
#   Purpose....: Pick next name after a conflict (9)
#
##########################################################################*/
static void Rename()
{
    short int flags;

    flags = RdosRequestSpinlock(&Lock);
    Suffix++;
    SetHostName();
    RdosReleaseSpinlock(&Lock, flags);
}

/*##########################################################################
#
#   Name       : ConflictDelay
#
#   Purpose....: Record conflict. After 15 conflicts in 10 s each new
#                probe attempt is delayed 5 s (8.1)
#
##########################################################################*/
static void ConflictDelay(long ip)
{
    long long now = Now();
    long long oldest = ConflictTime[ConflictIndex];
    long long end;

    ConflictTime[ConflictIndex] = now;
    ConflictIndex = (ConflictIndex + 1) % CONFLICT_COUNT;

    if (oldest && now - oldest < MS(10000))
    {
        end = now + MS(5000);
        while (Now() < end && GetIpAddress() == ip)
            WaitUntil(end);
    }
}

/*##########################################################################
#
#   Name       : WaitProbe
#
#   Purpose....: Wait while probing
#
#   Returns....: FALSE if probing must stop
#
##########################################################################*/
static int WaitProbe(long long t, long ip)
{
    for (;;)
    {
        if (Conflict || ProbeLost || GetIpAddress() != ip)
            return 0;

        if (Now() >= t)
            return 1;

        WaitUntil(t);
    }
}

/*##########################################################################
#
#   Name       : Claim
#
#   Purpose....: Probe until we own a name (8.1, 8.2, 9). The reverse
#                PTR record is derived from our unique IP address and
#                is not probed
#
#   Returns....: FALSE if the IP address changed
#
##########################################################################*/
static int Claim(struct TMdnsWork *work, long ip)
{
    long long t;
    int i;
    int ok;

    for (;;)
    {
        SetState(STATE_PROBING, ip);
        TakeSnapshot(&work->Snap);

        ok = WaitProbe(Now() + MS(RdosGetRandom(250)), ip);

        for (i = 0; i < 3 && ok; i++)
        {
            SendProbe(work);
            ok = WaitProbe(Now() + MS(250), ip);
        }

        if (GetIpAddress() != ip)
            return 0;

        if (ok)
        {
            SetState(STATE_ACTIVE, ip);
            return 1;
        }

        if (Conflict)
        {
            Rename();
            ConflictDelay(ip);
        }
        else
        {
            /* lost tiebreak: wait 1 s, then probe again */

            SetState(STATE_IDLE, ip);
            t = Now() + MS(1000);
            while (Now() < t)
                WaitUntil(t);
        }
    }
}

/*##########################################################################
#
#   Name       : Serve
#
#   Purpose....: Announce twice, 1 s apart (8.3), then send scheduled
#                multicast responses until the IP address changes or
#                a conflict is seen
#
##########################################################################*/
static void Serve(struct TMdnsWork *work, long ip)
{
    long long now;
    long long next;
    long long announce;
    int left = 2;
    int bits;
    short int flags;

    announce = Now();

    for (;;)
    {
        if (GetIpAddress() != ip || Conflict)
            return;

        now = Now();

        if (left && now >= announce)
        {
            SendMulticast(work, BIT_A | BIT_PTR | BIT_NSEC_HOST);
            left--;
            announce = now + MS(1000);
        }

        bits = 0;
        flags = RdosRequestSpinlock(&Lock);

        if (Pending && PendTime <= now)
        {
            bits = Pending;
            Pending = 0;
        }

        RdosReleaseSpinlock(&Lock, flags);

        if (bits)
            SendMulticast(work, bits);

        next = now + MS(1000);

        if (left && announce < next)
            next = announce;

        flags = RdosRequestSpinlock(&Lock);
        if (Pending && PendTime < next)
            next = PendTime;
        RdosReleaseSpinlock(&Lock, flags);

        WaitUntil(next);
    }
}

/*##########################################################################
#
#   Name       : MdnsThread
#
#   Purpose....: mDNS responder thread
#
##########################################################################*/
#pragma aux MdnsThread "*" rdosdev parm routine [es edi]
void __far MdnsThread(void *param)
{
    struct TMdnsWork *work;
    long ip;

    ThreadId = GetThread();
    work = (struct TMdnsWork *)RdosAllocateSmallGlobalMem(sizeof(struct TMdnsWork));

    for (;;)
    {
        ip = GetIpAddress();

        if (!ip)
        {
            SetState(STATE_IDLE, 0);
            RdosWaitMilli(1000);
            continue;
        }

        if (Claim(work, ip))
            Serve(work, ip);
    }
}

/*##########################################################################
#
#   Name       : InitTaskMdns
#
#   Purpose....: Init mDNS, tasking part. Called from ip.asm. The
#                responder is disabled if HOST is not defined
#
##########################################################################*/
#pragma aux InitTaskMdns "*" rdosdev modify exact []
void __far InitTaskMdns()
{
    if (!GetBaseLabel())
        return;

    RdosInitSpinlock(&Lock);
    State.State = STATE_IDLE;
    SetHostName();

    ListenUdpPort(MDNS_PORT, (TUdpListenCallback *)&MdnsReceive);
    RdosCreateKernelThread(5, 0x2000, &MdnsThread, "mDNS", 0);
}
