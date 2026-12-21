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
# Multicast DNS responder (RFC 6762) and DNS-SD service publishing
# (RFC 6763)
#
# Owns two unique host records: <label>.local (A) and the reverse name
# of our IP address (PTR). The label is the first label of the HOST
# environment variable. The responder is only enabled when HOST is
# defined. Resolving .local names (dns.c) works without it.
#
# Applications publish services with the publish_mdns_service gate.
# Each service has these records:
#
#   <type>.local                    PTR  <instance>     shared
#   _services._dns-sd._udp.local    PTR  <type>.local   shared
#   <instance>                      SRV  0 0 port <host>.local
#   <instance>                      TXT  key=value ...
#
# where <instance> is <label>.<type>.local, for example
# "Web server._http._tcp.local". The service is a process handle, so
# it is removed (with goodbye packets) when the process exits.
#
# The mDNS thread probes for the host name (8.1), renames on conflict
# (label-2, label-3, ...), announces (8.3), sends rate limited and
# deferred multicast responses (6, 7.2) and starts over on address
# change (8, 8.4) or conflict (9). Once the host name is ours, each
# service instance name is probed and announced the same way, and
# renamed to "label (2)", "label (3)", ... on conflict.
#
# The UDP callback answers legacy (6.7) and unicast-response (5.4)
# queries directly, applies known-answer suppression (7.1), handles
# simultaneous probe tiebreaking (8.2) and detects conflicts.
# Negative answers use NSEC records (6.1).
#
# All state is protected by Section. Messages are built while holding
# it, and sent after it is released.
#
########################################################################*/

#include <string.h>

#include "rdos.h"
#include "rdosdev.h"
#include "dnsmsg.h"
#include "ipcache.h"
#include "mdns.h"

#define MDNS_HOST_TTL       120         /* A, PTR, SRV, NSEC (10) */
#define MDNS_OTHER_TTL      4500        /* service PTR, TXT (10) */
#define MDNS_LEGACY_TTL     10          /* max TTL in legacy unicast replies */
#define MDNS_IP_TTL         255
#define MDNS_MSG_SIZE       1400

#define MDNS_QU             0x8000      /* unicast-response bit in qclass */

#define TICKS_PER_MS        1193
#define MS(x)               ((long long)(x) * TICKS_PER_MS)

#define CONFLICT_COUNT      15          /* 15 conflicts in 10 s => 5 s delay (8.1) */

#define UDP_PROTOCOL        17
#define UDP_HEADER_SIZE     8

#define MAX_SERVICES        8
#define MAX_TXT             400         /* TXT rdata size */
#define MAX_TYPE            32          /* _service._tcp.local */
#define MAX_CMP_REC         8           /* records compared in tiebreaking */
#define RDATA_SIZE          (DNS_MAX_NAME + 12)

/* host states */

#define STATE_IDLE          0           /* no IP address, or waiting */
#define STATE_PROBING       1
#define STATE_ACTIVE        2           /* name is ours */

/* service states */

#define SVC_FREE            0
#define SVC_WAIT            1           /* waiting for host name */
#define SVC_PROBING         2
#define SVC_ACTIVE          3           /* instance name is ours */
#define SVC_GOODBYE         4           /* closed, goodbye not sent yet */

/* records. Each service has SREC_COUNT records after the host records */

#define REC_A               0
#define REC_PTR             1
#define REC_NSEC_HOST       2
#define REC_NSEC_REV        3
#define REC_HOST_COUNT      4

#define SREC_PTR            0           /* <type>.local PTR <instance> */
#define SREC_ENUM           1           /* _services._dns-sd._udp.local PTR <type>.local */
#define SREC_SRV            2
#define SREC_TXT            3
#define SREC_NSEC           4
#define SREC_COUNT          5

#define REC_COUNT           (REC_HOST_COUNT + MAX_SERVICES * SREC_COUNT)

#define SVC_REC(s, k)       (REC_HOST_COUNT + (s) * SREC_COUNT + (k))
#define REC_SVC(r)          (((r) - REC_HOST_COUNT) / SREC_COUNT)
#define REC_KIND(r)         (((r) - REC_HOST_COUNT) % SREC_COUNT)

/* how records are written */

#define MODE_NORMAL         0
#define MODE_LEGACY         1           /* no cache-flush bit, TTL max 10 s */
#define MODE_GOODBYE        2           /* TTL 0 */
#define MODE_PROBE          3           /* no cache-flush bit */

#define UserGate_get_thread     0x3e 0x67 0x9a 30 0 0 0 3 0
#define UserGate_get_ip_address 0x3e 0x67 0x9a 100 0 0 0 3 0
#define UserGate_get_ip_mask    0x3e 0x67 0x9a 0x5d 1 0 0 3 0

struct TMdnsState
{
    int State;
    long Ip;
    char Host[DNS_MAX_LABEL + 8];
    char Reverse[DNS_REVERSE_SIZE];
};

struct TMdnsService
{
    int State;
    int Suffix;
    int Conflict;                       /* conflicting response seen */
    int ProbeLost;                      /* lost simultaneous probe tiebreak */
    int Count;                          /* probes or announcements left */
    long long Next;                     /* time of next probe or announcement */
    int Port;
    int TxtLen;
    char Base[DNS_MAX_LABEL + 1];       /* requested instance label */
    char Label[DNS_MAX_LABEL + 1];      /* current instance label */
    char Type[MAX_TYPE];                /* _http._tcp.local */
    char Inst[DNS_MAX_NAME + 2];        /* <label>.<type> */
    unsigned char Txt[MAX_TXT];
};

struct TMdnsHandle
{
    struct THandleHeader Header;
    int Index;
};

/* record for tiebreaking. Names in rdata are uncompressed */

struct TMdnsRec
{
    int Class;
    int Type;
    int Len;
    const unsigned char *Data;
};

typedef unsigned char TRecSet[REC_COUNT];

struct TMdnsWork
{
    char Name[DNS_MAX_NAME + 2];
    char Name2[DNS_MAX_NAME + 2];
    unsigned char Rdata[RDATA_SIZE];
    unsigned char OurSrv[RDATA_SIZE];
    unsigned char Canon[MAX_CMP_REC][RDATA_SIZE];
    struct TMdnsRec Ours[2];
    struct TMdnsRec Their[MAX_CMP_REC];
    TRecSet Uni;
    TRecSet Multi;
    TRecSet Known;
    TRecSet Add;
    TRecSet Done;
    TRecSet Set;
    TRecSet Before;
    long SendIp;
    int SendPort;
    int SendSize;
    int WakeUp;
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

static const char ServicesName[] = "_services._dns-sd._udp.local";

static char NoOptions = 0;

static struct TKernelSection Section;
static int Enabled;

static struct TMdnsState State;
static int Conflict;                    /* host: conflicting response seen */
static int ProbeLost;                   /* host: lost simultaneous probe tiebreak */

static struct TMdnsService Svc[MAX_SERVICES];

static long long LastMc[REC_COUNT];     /* time of last multicast */
static TRecSet Pending;                 /* records to multicast */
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
#   Name       : Lock / Unlock
#
#   Purpose....: Enter / leave Section
#
##########################################################################*/
static void Lock()
{
    RdosEnterKernelSection(&Section);
}

static void Unlock()
{
    RdosLeaveKernelSection(&Section);
}

/*##########################################################################
#
#   Name       : IsEmpty
#
#   Purpose....: Check if record set is empty
#
##########################################################################*/
static int IsEmpty(const unsigned char *set)
{
    int r;

    for (r = 0; r < REC_COUNT; r++)
        if (set[r])
            return 0;

    return 1;
}

/*##########################################################################
#
#   Name       : SameText
#
#   Purpose....: Compare n characters, ignoring ASCII case
#
##########################################################################*/
static int SameText(const char *s1, const char *s2, int n)
{
    char ch1;
    char ch2;

    while (n--)
    {
        ch1 = *s1++;
        ch2 = *s2++;

        if (ch1 >= 'A' && ch1 <= 'Z')
            ch1 = (char)(ch1 - 'A' + 'a');

        if (ch2 >= 'A' && ch2 <= 'Z')
            ch2 = (char)(ch2 - 'A' + 'a');

        if (ch1 != ch2)
            return 0;
    }
    return 1;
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
    int len = 0;

    if (!Enabled)
        return 0;

    Lock();

    if (State.State == STATE_ACTIVE)
    {
        len = strlen(State.Host);
        if (len < size)
            strcpy(buf, State.Host);
        else
            len = 0;
    }

    Unlock();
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

    return SameText(name + len - 6, ".local", 6);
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
#                (label, label-2, label-3, ...). Caller holds Section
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
#   Name       : RecTtl
#
#   Purpose....: Get TTL of record (10)
#
##########################################################################*/
static long RecTtl(int r)
{
    if (r < REC_HOST_COUNT)
        return MDNS_HOST_TTL;

    switch (REC_KIND(r))
    {
        case SREC_PTR:
        case SREC_ENUM:
        case SREC_TXT:
            return MDNS_OTHER_TTL;

        default:
            return MDNS_HOST_TTL;
    }
}

/*##########################################################################
#
#   Name       : IsShared
#
#   Purpose....: Check if record is shared (no cache-flush bit)
#
##########################################################################*/
static int IsShared(int r)
{
    return r >= REC_HOST_COUNT && (REC_KIND(r) == SREC_PTR || REC_KIND(r) == SREC_ENUM);
}

/*##########################################################################
#
#   Name       : IsNsec
#
#   Purpose....: Check if record is an NSEC record. These are always
#                put in the additional section
#
##########################################################################*/
static int IsNsec(int r)
{
    if (r < REC_HOST_COUNT)
        return r == REC_NSEC_HOST || r == REC_NSEC_REV;
    else
        return REC_KIND(r) == SREC_NSEC;
}

/*##########################################################################
#
#   Name       : IsValid
#
#   Purpose....: Check if record may be sent
#
##########################################################################*/
static int IsValid(int r, int goodbye)
{
    if (State.State != STATE_ACTIVE)
        return 0;

    if (r < REC_HOST_COUNT)
        return !goodbye;

    if (goodbye)
        return Svc[REC_SVC(r)].State == SVC_GOODBYE;
    else
        return Svc[REC_SVC(r)].State == SVC_ACTIVE;
}

/*##########################################################################
#
#   Name       : AddExtra
#
#   Purpose....: Add the additional records of an answer (RFC 6763, 12)
#
##########################################################################*/
static void AddExtra(unsigned char *add, int r)
{
    int s;

    if (r == REC_A)
        add[REC_NSEC_HOST] = 1;

    if (r < REC_HOST_COUNT)
        return;

    s = REC_SVC(r);

    switch (REC_KIND(r))
    {
        case SREC_PTR:
            add[SVC_REC(s, SREC_SRV)] = 1;
            add[SVC_REC(s, SREC_TXT)] = 1;
            add[REC_A] = 1;
            add[REC_NSEC_HOST] = 1;
            break;

        case SREC_SRV:
            add[REC_A] = 1;
            add[REC_NSEC_HOST] = 1;
            break;
    }
}

/*##########################################################################
#
#   Name       : DedupEnum
#
#   Purpose....: Remove duplicate service type enumeration records
#                (services with the same type)
#
##########################################################################*/
static void DedupEnum(unsigned char *set)
{
    int s;
    int i;

    for (s = 1; s < MAX_SERVICES; s++)
        if (set[SVC_REC(s, SREC_ENUM)])
            for (i = 0; i < s; i++)
                if (set[SVC_REC(i, SREC_ENUM)] && DnsSameName(Svc[i].Type, Svc[s].Type))
                {
                    set[SVC_REC(s, SREC_ENUM)] = 0;
                    break;
                }
}

/*##########################################################################
#
#   Name       : MakeSrv
#
#   Purpose....: Build SRV rdata of service
#
#   Returns....: Size, 0 if invalid
#
##########################################################################*/
static int MakeSrv(unsigned char *buf, const struct TMdnsService *svc)
{
    int len;

    DnsPut16(buf, 0);
    DnsPut16(buf + 2, 0);
    DnsPut16(buf + 4, svc->Port);

    len = DnsEncodeName(buf + 6, State.Host);
    if (!len)
        return 0;

    return len + 6;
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

    if (pos < 0 || rdlen <= 0 || pos + (int)strlen(name) + 2 + 10 + rdlen > MDNS_MSG_SIZE)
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
#                records of the given types (type2 0 = none) (6.1)
#
##########################################################################*/
static int PutNsec(struct TMdnsWork *work, int pos, const char *name, int type1, int type2, int cls, long ttl)
{
    int len;
    int bytes;

    len = DnsEncodeName(work->Rdata, name);
    if (!len)
        return -1;

    bytes = (type1 > type2 ? type1 : type2) / 8 + 1;

    work->Rdata[len] = 0;
    work->Rdata[len + 1] = (unsigned char)bytes;
    memset(work->Rdata + len + 2, 0, bytes);
    work->Rdata[len + 2 + type1 / 8] |= (unsigned char)(0x80 >> (type1 % 8));

    if (type2)
        work->Rdata[len + 2 + type2 / 8] |= (unsigned char)(0x80 >> (type2 % 8));

    return PutRecord(work->Msg, pos, name, DNS_TYPE_NSEC, cls, ttl, work->Rdata, len + 2 + bytes);
}

/*##########################################################################
#
#   Name       : PutRec
#
#   Purpose....: Append one of our records
#
#   Returns....: New position, -1 if it doesn't fit
#
##########################################################################*/
static int PutRec(struct TMdnsWork *work, int pos, int r, int mode)
{
    struct TMdnsService *svc;
    unsigned char *rd = work->Rdata;
    int cls = DNS_CLASS_IN;
    long ttl = RecTtl(r);
    int len;

    switch (mode)
    {
        case MODE_NORMAL:
            if (!IsShared(r))
                cls |= DNS_CLASS_FLAG;
            break;

        case MODE_LEGACY:
            if (ttl > MDNS_LEGACY_TTL)
                ttl = MDNS_LEGACY_TTL;
            break;

        case MODE_GOODBYE:
            ttl = 0;
            break;
    }

    if (r < REC_HOST_COUNT)
    {
        switch (r)
        {
            case REC_A:
                return PutRecord(work->Msg, pos, State.Host, DNS_TYPE_A, cls, ttl, (const unsigned char *)&State.Ip, 4);

            case REC_PTR:
                len = DnsEncodeName(rd, State.Host);
                return PutRecord(work->Msg, pos, State.Reverse, DNS_TYPE_PTR, cls, ttl, rd, len);

            case REC_NSEC_HOST:
                return PutNsec(work, pos, State.Host, DNS_TYPE_A, 0, cls, ttl);

            default:
                return PutNsec(work, pos, State.Reverse, DNS_TYPE_PTR, 0, cls, ttl);
        }
    }

    svc = &Svc[REC_SVC(r)];

    switch (REC_KIND(r))
    {
        case SREC_PTR:
            len = DnsEncodeName(rd, svc->Inst);
            return PutRecord(work->Msg, pos, svc->Type, DNS_TYPE_PTR, cls, ttl, rd, len);

        case SREC_ENUM:
            len = DnsEncodeName(rd, svc->Type);
            return PutRecord(work->Msg, pos, ServicesName, DNS_TYPE_PTR, cls, ttl, rd, len);

        case SREC_SRV:
            len = MakeSrv(rd, svc);
            return PutRecord(work->Msg, pos, svc->Inst, DNS_TYPE_SRV, cls, ttl, rd, len);

        case SREC_TXT:
            return PutRecord(work->Msg, pos, svc->Inst, DNS_TYPE_TXT, cls, ttl, svc->Txt, svc->TxtLen);

        default:
            return PutNsec(work, pos, svc->Inst, DNS_TYPE_TXT, DNS_TYPE_SRV, cls, ttl);
    }
}

/*##########################################################################
#
#   Name       : PutAnswers
#
#   Purpose....: Append the records of set. Answers go to the answer
#                section, NSEC and additional records to the additional
#                section. Records that are written or no longer valid
#                are removed from set, so records that didn't fit
#                remain. Additional records that are known answers
#                or don't fit are left out
#
#   Returns....: New position
#
##########################################################################*/
static int PutAnswers(struct TMdnsWork *work, int pos, unsigned char *set, int mode)
{
    struct TDnsHeader *hdr = (struct TDnsHeader *)work->Msg;
    int goodbye = mode == MODE_GOODBYE;
    int an = 0;
    int ar = 0;
    int next;
    int r;

    memset(work->Add, 0, REC_COUNT);
    memset(work->Done, 0, REC_COUNT);

    for (r = 0; r < REC_COUNT; r++)
    {
        if (!set[r])
            continue;

        if (!IsValid(r, goodbye))
        {
            set[r] = 0;
            continue;
        }

        if (IsNsec(r))
            continue;

        next = PutRec(work, pos, r, mode);
        if (next > 0)
        {
            pos = next;
            an++;
            set[r] = 0;
            work->Done[r] = 1;
            if (!goodbye)
                AddExtra(work->Add, r);
        }
    }

    for (r = 0; r < REC_COUNT; r++)
    {
        if (set[r])
        {
            if (!IsNsec(r))
                continue;
        }
        else
        {
            if (!work->Add[r] || work->Done[r] || work->Known[r] || !IsValid(r, 0))
                continue;
        }

        next = PutRec(work, pos, r, mode);
        if (next > 0)
        {
            pos = next;
            ar++;
            set[r] = 0;
            work->Done[r] = 1;
        }
    }

    DnsPut16((unsigned char *)&hdr->AnCount, an);
    DnsPut16((unsigned char *)&hdr->ArCount, ar);
    return pos;
}

/*##########################################################################
#
#   Name       : BuildResponse
#
#   Purpose....: Build mDNS response (id 0, no questions)
#
#   Returns....: Size, 0 if empty
#
##########################################################################*/
static int BuildResponse(struct TMdnsWork *work, unsigned char *set, int mode)
{
    struct TDnsHeader *hdr = (struct TDnsHeader *)work->Msg;
    int pos;

    memset(hdr, 0, sizeof(struct TDnsHeader));
    DnsPut16((unsigned char *)&hdr->Flags, DNS_FLAG_RESPONSE | DNS_FLAG_AUTHORITY);

    pos = PutAnswers(work, sizeof(struct TDnsHeader), set, mode);
    if (pos > (int)sizeof(struct TDnsHeader))
        return pos;
    else
        return 0;
}

/*##########################################################################
#
#   Name       : BuildLegacy
#
#   Purpose....: Build answer to legacy unicast query: same id,
#                questions repeated, no cache-flush bit, TTL max
#                10 s (6.7)
#
#   Returns....: Size, 0 if empty
#
##########################################################################*/
static int BuildLegacy(struct TMdnsWork *work, const unsigned char *query, int qend, unsigned char *set)
{
    const struct TDnsHeader *hdr = (const struct TDnsHeader *)query;
    struct TDnsHeader *resp = (struct TDnsHeader *)work->Msg;
    int pos;

    if (qend > MDNS_MSG_SIZE / 2)
        return 0;

    memset(resp, 0, sizeof(struct TDnsHeader));
    DnsPut16((unsigned char *)&resp->Flags, DNS_FLAG_RESPONSE | DNS_FLAG_AUTHORITY);
    resp->Id = hdr->Id;
    resp->QdCount = hdr->QdCount;
    memcpy(work->Msg + sizeof(struct TDnsHeader), query + sizeof(struct TDnsHeader), qend - sizeof(struct TDnsHeader));

    pos = PutAnswers(work, qend, set, MODE_LEGACY);
    if (pos > qend)
        return pos;
    else
        return 0;
}

/*##########################################################################
#
#   Name       : BuildProbe
#
#   Purpose....: Build probe: QU question of type ANY, proposed
#                records in authority section (8.1, 8.2). r2 is -1
#                for a single record
#
#   Returns....: Size, 0 if invalid
#
##########################################################################*/
static int BuildProbe(struct TMdnsWork *work, const char *name, int r1, int r2)
{
    struct TDnsHeader *hdr = (struct TDnsHeader *)work->Msg;
    int pos;
    int len;

    memset(hdr, 0, sizeof(struct TDnsHeader));
    DnsPut16((unsigned char *)&hdr->QdCount, 1);
    DnsPut16((unsigned char *)&hdr->NsCount, r2 >= 0 ? 2 : 1);

    pos = sizeof(struct TDnsHeader);
    len = DnsEncodeName(work->Msg + pos, name);
    if (!len)
        return 0;

    pos += len;
    DnsPut16(work->Msg + pos, DNS_TYPE_ANY);
    DnsPut16(work->Msg + pos + 2, DNS_CLASS_IN | MDNS_QU);
    pos += 4;

    pos = PutRec(work, pos, r1, MODE_PROBE);
    if (r2 >= 0)
        pos = PutRec(work, pos, r2, MODE_PROBE);

    if (pos > 0)
        return pos;
    else
        return 0;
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
#   Name       : GetRdata
#
#   Purpose....: Get rdata of record, with names in PTR & SRV records
#                uncompressed into buf (RDATA_SIZE bytes)
#
#   Returns....: Size, -1 if invalid
#
##########################################################################*/
static int GetRdata(struct TMdnsWork *work, const unsigned char *msg, int size, const struct TMdnsRecord *rec, unsigned char *buf, const unsigned char **data)
{
    int len;

    switch (rec->Type)
    {
        case DNS_TYPE_PTR:
            if (DnsReadName(msg, size, rec->RdPos, work->Name2, sizeof(work->Name2)) < 0)
                return -1;

            len = DnsEncodeName(buf, work->Name2);
            if (!len)
                return -1;

            *data = buf;
            return len;

        case DNS_TYPE_SRV:
            if (rec->RdLen < 7)
                return -1;

            if (DnsReadName(msg, size, rec->RdPos + 6, work->Name2, sizeof(work->Name2)) < 0)
                return -1;

            memcpy(buf, msg + rec->RdPos, 6);
            len = DnsEncodeName(buf + 6, work->Name2);
            if (!len)
                return -1;

            *data = buf;
            return len + 6;

        default:
            *data = msg + rec->RdPos;
            return rec->RdLen;
    }
}

/*##########################################################################
#
#   Name       : IsOurA
#
#   Purpose....: Check if record has the type, class & rdata of our
#                A record (name is checked by caller)
#
##########################################################################*/
static int IsOurA(const unsigned char *msg, const struct TMdnsRecord *rec)
{
    return rec->Type == DNS_TYPE_A &&
           rec->Class == DNS_CLASS_IN &&
           rec->RdLen == 4 &&
           memcmp(msg + rec->RdPos, &State.Ip, 4) == 0;
}

/*##########################################################################
#
#   Name       : IsOurSvcRecord
#
#   Purpose....: Check if record has the type, class & rdata of the
#                SRV or TXT record of service (name is checked by caller)
#
##########################################################################*/
static int IsOurSvcRecord(struct TMdnsWork *work, const unsigned char *msg, int size, const struct TMdnsRecord *rec, int s)
{
    struct TMdnsService *svc = &Svc[s];
    const unsigned char *ours;
    const unsigned char *theirs;
    int ourlen;
    int len;

    if (rec->Class != DNS_CLASS_IN)
        return 0;

    if (rec->Type == DNS_TYPE_SRV)
    {
        ourlen = MakeSrv(work->OurSrv, svc);
        ours = work->OurSrv;
    }
    else if (rec->Type == DNS_TYPE_TXT)
    {
        ourlen = svc->TxtLen;
        ours = svc->Txt;
    }
    else
        return 0;

    len = GetRdata(work, msg, size, rec, work->Canon[0], &theirs);

    return len == ourlen && memcmp(ours, theirs, len) == 0;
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
static int CompareRecord(const struct TMdnsRec *r1, const struct TMdnsRec *r2)
{
    int i;

    if (r1->Class != r2->Class)
        return r1->Class - r2->Class;

    if (r1->Type != r2->Type)
        return r1->Type - r2->Type;

    for (i = 0; i < r1->Len && i < r2->Len; i++)
        if (r1->Data[i] != r2->Data[i])
            return r1->Data[i] - r2->Data[i];

    return r1->Len - r2->Len;
}

/*##########################################################################
#
#   Name       : LostTiebreak
#
#   Purpose....: Simultaneous probe tiebreaking (8.2). Compare our
#                sorted records (work->Ours) with their proposed
#                records for name. pos is the position after the
#                questions
#
#   Returns....: TRUE if our records are lexicographically earlier
#
##########################################################################*/
static int LostTiebreak(struct TMdnsWork *work, const unsigned char *msg, int size, int pos, const char *name, int nours)
{
    const struct TDnsHeader *hdr = (const struct TDnsHeader *)msg;
    struct TMdnsRecord rec;
    struct TMdnsRec tmp;
    const unsigned char *data;
    int skip;
    int auth;
    int n = 0;
    int len;
    int res;
    int i;
    int j;

    skip = DnsGet16((const unsigned char *)&hdr->AnCount);
    auth = DnsGet16((const unsigned char *)&hdr->NsCount);

    while (skip--)
    {
        pos = ReadRecord(work, msg, size, pos, &rec);
        if (pos < 0)
            return 0;
    }

    while (auth--)
    {
        pos = ReadRecord(work, msg, size, pos, &rec);
        if (pos < 0)
            return 0;

        if (n < MAX_CMP_REC && DnsSameName(work->Name, name))
        {
            len = GetRdata(work, msg, size, &rec, work->Canon[n], &data);
            if (len >= 0)
            {
                work->Their[n].Class = rec.Class;
                work->Their[n].Type = rec.Type;
                work->Their[n].Len = len;
                work->Their[n].Data = data;
                n++;
            }
        }
    }

    if (!n)
        return 0;

    for (i = 1; i < n; i++)
    {
        tmp = work->Their[i];
        for (j = i; j > 0 && CompareRecord(&work->Their[j - 1], &tmp) > 0; j--)
            work->Their[j] = work->Their[j - 1];
        work->Their[j] = tmp;
    }

    for (i = 0; i < nours && i < n; i++)
    {
        res = CompareRecord(&work->Ours[i], &work->Their[i]);
        if (res)
            return res < 0;
    }

    /* identical sets are no conflict. Otherwise the longer set wins */

    return nours < n;
}

/*##########################################################################
#
#   Name       : HandleHostProbe
#
#   Purpose....: Tiebreaking while we probe for the host name. Our
#                set is a single A record
#
##########################################################################*/
static void HandleHostProbe(struct TMdnsWork *work, const unsigned char *msg, int size, int pos)
{
    work->Ours[0].Class = DNS_CLASS_IN;
    work->Ours[0].Type = DNS_TYPE_A;
    work->Ours[0].Len = 4;
    work->Ours[0].Data = (const unsigned char *)&State.Ip;

    if (LostTiebreak(work, msg, size, pos, State.Host, 1))
    {
        ProbeLost = 1;
        work->WakeUp = 1;
    }
}

/*##########################################################################
#
#   Name       : HandleSvcProbe
#
#   Purpose....: Tiebreaking while we probe for a service instance
#                name. Our set is TXT (type 16) and SRV (type 33)
#
##########################################################################*/
static void HandleSvcProbe(struct TMdnsWork *work, int s, const unsigned char *msg, int size, int pos)
{
    struct TMdnsService *svc = &Svc[s];

    work->Ours[0].Class = DNS_CLASS_IN;
    work->Ours[0].Type = DNS_TYPE_TXT;
    work->Ours[0].Len = svc->TxtLen;
    work->Ours[0].Data = svc->Txt;

    work->Ours[1].Class = DNS_CLASS_IN;
    work->Ours[1].Type = DNS_TYPE_SRV;
    work->Ours[1].Len = MakeSrv(work->OurSrv, svc);
    work->Ours[1].Data = work->OurSrv;

    if (LostTiebreak(work, msg, size, pos, svc->Inst, 2))
    {
        svc->ProbeLost = 1;
        work->WakeUp = 1;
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
    struct TMdnsService *svc;
    struct TMdnsRecord rec;
    int unique;
    int count;
    int pos;
    int s;

    if (src_port != MDNS_PORT || !IsOnLink(src_ip, State.Ip))
        return;

    if (State.State != STATE_PROBING && State.State != STATE_ACTIVE)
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

    while (count--)
    {
        pos = ReadRecord(work, msg, size, pos, &rec);
        if (pos < 0)
            return;

        if (rec.Ttl == 0)
            continue;

        /* host: while probing any other record with the name, else our
           A record with other rdata */

        if (DnsSameName(work->Name, State.Host) && !IsOurA(msg, &rec))
        {
            if (State.State == STATE_PROBING || (rec.Type == DNS_TYPE_A && rec.Class == DNS_CLASS_IN))
            {
                Conflict = 1;
                work->WakeUp = 1;
            }
        }

        if (State.State != STATE_ACTIVE)
            continue;

        /* services: the same with our SRV & TXT records */

        unique = (rec.Type == DNS_TYPE_SRV || rec.Type == DNS_TYPE_TXT) && rec.Class == DNS_CLASS_IN;

        for (s = 0; s < MAX_SERVICES; s++)
        {
            svc = &Svc[s];

            if (svc->State != SVC_PROBING && svc->State != SVC_ACTIVE)
                continue;

            if (!DnsSameName(work->Name, svc->Inst))
                continue;

            if (unique && IsOurSvcRecord(work, msg, size, &rec, s))
                continue;

            if (svc->State == SVC_PROBING || unique)
            {
                svc->Conflict = 1;
                work->WakeUp = 1;
            }
        }
    }
}

/*##########################################################################
#
#   Name       : SetKnown
#
#   Purpose....: Mark record as known if the querier's TTL is at
#                least half of ours (7.1)
#
##########################################################################*/
static void SetKnown(struct TMdnsWork *work, int r, long ttl)
{
    if (ttl >= RecTtl(r) / 2)
        work->Known[r] = 1;
}

/*##########################################################################
#
#   Name       : MarkKnown
#
#   Purpose....: Mark our records that match known answer
#
##########################################################################*/
static void MarkKnown(struct TMdnsWork *work, const unsigned char *msg, int size, const struct TMdnsRecord *rec)
{
    struct TMdnsService *svc;
    int s;

    if (rec->Class != DNS_CLASS_IN)
        return;

    switch (rec->Type)
    {
        case DNS_TYPE_A:
            if (DnsSameName(work->Name, State.Host) && IsOurA(msg, rec))
                SetKnown(work, REC_A, rec->Ttl);
            break;

        case DNS_TYPE_PTR:
            if (DnsReadName(msg, size, rec->RdPos, work->Name2, sizeof(work->Name2)) < 0)
                break;

            if (DnsSameName(work->Name, State.Reverse) && DnsSameName(work->Name2, State.Host))
                SetKnown(work, REC_PTR, rec->Ttl);

            for (s = 0; s < MAX_SERVICES; s++)
            {
                svc = &Svc[s];
                if (svc->State == SVC_ACTIVE)
                {
                    if (DnsSameName(work->Name, svc->Type) && DnsSameName(work->Name2, svc->Inst))
                        SetKnown(work, SVC_REC(s, SREC_PTR), rec->Ttl);

                    if (DnsSameName(work->Name, ServicesName) && DnsSameName(work->Name2, svc->Type))
                        SetKnown(work, SVC_REC(s, SREC_ENUM), rec->Ttl);
                }
            }
            break;

        case DNS_TYPE_SRV:
        case DNS_TYPE_TXT:
            for (s = 0; s < MAX_SERVICES; s++)
            {
                svc = &Svc[s];
                if (svc->State == SVC_ACTIVE &&
                    DnsSameName(work->Name, svc->Inst) &&
                    IsOurSvcRecord(work, msg, size, rec, s))
                {
                    if (rec->Type == DNS_TYPE_SRV)
                        SetKnown(work, SVC_REC(s, SREC_SRV), rec->Ttl);
                    else
                        SetKnown(work, SVC_REC(s, SREC_TXT), rec->Ttl);
                }
            }
            break;
    }
}

/*##########################################################################
#
#   Name       : Reply
#
#   Purpose....: Note message to send when Section is released
#
##########################################################################*/
static void Reply(struct TMdnsWork *work, long ip, int port, int size)
{
    if (size)
    {
        work->SendIp = ip;
        work->SendPort = port;
        work->SendSize = size;
    }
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
    struct TMdnsService *svc;
    struct TMdnsRecord rec;
    unsigned char probesvc[MAX_SERVICES];
    unsigned char *set;
    long long now;
    long long t;
    long long limit;
    int legacy;
    int local;
    int truncated;
    int auth;
    int probe = 0;
    int probehost = 0;
    int any;
    int count;
    int qtype;
    int qclass;
    int pos;
    int qend;
    int r;
    int s;

    legacy = src_port != MDNS_PORT;
    local = IsOnLink(src_ip, State.Ip);
    truncated = DnsGet16((const unsigned char *)&hdr->Flags) & DNS_FLAG_TRUNCATED;
    auth = hdr->NsCount != 0;

    /* unicast replies only go to our subnet (11) */

    if (legacy && !local)
        return;

    memset(work->Uni, 0, REC_COUNT);
    memset(work->Multi, 0, REC_COUNT);
    memset(work->Known, 0, REC_COUNT);
    memset(probesvc, 0, sizeof(probesvc));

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

        if (qclass & MDNS_QU)
            set = work->Uni;
        else
            set = work->Multi;

        if (DnsSameName(work->Name, State.Host))
        {
            if (auth)
                probehost = 1;

            /* A plus NSEC saying there is nothing else (no AAAA) (6.1, 6.2) */

            if (qtype == DNS_TYPE_A || qtype == DNS_TYPE_ANY)
                set[REC_A] = 1;

            set[REC_NSEC_HOST] = 1;
        }

        if (DnsSameName(work->Name, State.Reverse))
        {
            if (qtype == DNS_TYPE_PTR || qtype == DNS_TYPE_ANY)
                set[REC_PTR] = 1;
            else
                set[REC_NSEC_REV] = 1;
        }

        for (s = 0; s < MAX_SERVICES; s++)
        {
            svc = &Svc[s];

            if (svc->State == SVC_ACTIVE)
            {
                if (qtype == DNS_TYPE_PTR || qtype == DNS_TYPE_ANY)
                {
                    if (DnsSameName(work->Name, svc->Type))
                        set[SVC_REC(s, SREC_PTR)] = 1;

                    if (DnsSameName(work->Name, ServicesName))
                        set[SVC_REC(s, SREC_ENUM)] = 1;
                }

                if (DnsSameName(work->Name, svc->Inst))
                {
                    if (auth)
                        probe = 1;

                    if (qtype == DNS_TYPE_SRV || qtype == DNS_TYPE_ANY)
                        set[SVC_REC(s, SREC_SRV)] = 1;

                    if (qtype == DNS_TYPE_TXT || qtype == DNS_TYPE_ANY)
                        set[SVC_REC(s, SREC_TXT)] = 1;

                    if (qtype != DNS_TYPE_SRV && qtype != DNS_TYPE_TXT && qtype != DNS_TYPE_ANY)
                        set[SVC_REC(s, SREC_NSEC)] = 1;
                }
            }
            else if (svc->State == SVC_PROBING && auth && DnsSameName(work->Name, svc->Inst))
                probesvc[s] = 1;
        }
    }

    if (State.State == STATE_PROBING)
    {
        if (probehost && !legacy)
            HandleHostProbe(work, query, size, pos);
        return;
    }

    if (State.State != STATE_ACTIVE)
        return;

    if (probehost)
        probe = 1;

    if (!legacy)
        for (s = 0; s < MAX_SERVICES; s++)
            if (probesvc[s])
                HandleSvcProbe(work, s, query, size, pos);

    DedupEnum(work->Uni);
    DedupEnum(work->Multi);

    qend = pos;

    /* known-answer suppression (7.1) */

    count = DnsGet16((const unsigned char *)&hdr->AnCount);

    while (count--)
    {
        pos = ReadRecord(work, query, size, pos, &rec);
        if (pos < 0)
            break;

        MarkKnown(work, query, size, &rec);
    }

    if (legacy)
    {
        any = 0;
        for (r = 0; r < REC_COUNT; r++)
        {
            work->Set[r] = (work->Uni[r] || work->Multi[r]) && !work->Known[r];
            any |= work->Set[r];
        }

        if (any)
            Reply(work, src_ip, src_port, BuildLegacy(work, query, qend, work->Set));
        return;
    }

    for (r = 0; r < REC_COUNT; r++)
        if (work->Known[r])
        {
            work->Uni[r] = 0;
            work->Multi[r] = 0;
        }

    /* unicast-response questions (5.4). Multicast instead if the
       querier is not on our subnet, or if the record was not
       multicast within a quarter of its TTL. Probes always get the
       unicast answer */

    now = Now();

    for (r = 0; r < REC_COUNT; r++)
    {
        if (!work->Uni[r])
            continue;

        if (!local)
        {
            work->Multi[r] = 1;
            work->Uni[r] = 0;
        }
        else if (now - LastMc[r] >= MS(RecTtl(r) * 250L))
        {
            work->Multi[r] = 1;
            if (!probe)
                work->Uni[r] = 0;
        }
    }

    if (!IsEmpty(work->Uni))
        Reply(work, src_ip, src_port, BuildResponse(work, work->Uni, MODE_NORMAL));

    /* schedule multicast: max one per second and record, 250 ms
       when defending against a probe (6). Truncated queries are
       answered after 400-500 ms, so the known answers in the
       following packets can be applied (7.2) */

    limit = MS(probe ? 250 : 1000);

    for (r = 0; r < REC_COUNT; r++)
        if (work->Known[r])
            Pending[r] = 0;

    t = now;
    if (truncated)
        t += MS(400 + RdosGetRandom(100));

    if (!IsEmpty(work->Multi))
    {
        for (r = 0; r < REC_COUNT; r++)
            if (work->Multi[r] && LastMc[r] + limit > t)
                t = LastMc[r] + limit;

        if (IsEmpty(Pending) || t > PendTime)
            PendTime = t;

        for (r = 0; r < REC_COUNT; r++)
            if (work->Multi[r])
                Pending[r] = 1;

        work->WakeUp = 1;
    }
    else if (truncated && !IsEmpty(Pending) && t > PendTime)
        PendTime = t;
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
    work->SendSize = 0;
    work->WakeUp = 0;

    Lock();

    if (State.State != STATE_IDLE)
    {
        if (msgflags & DNS_FLAG_RESPONSE)
            HandleResponse(work, src_ip, src_port, data, size);
        else
            HandleQuery(work, src_ip, src_port, data, size);
    }

    Unlock();

    if (work->SendSize)
        SendUdp(work->SendIp, work->SendPort, work->Msg, work->SendSize);

    if (work->WakeUp)
        Wake();

    RdosFreeMem(RdosPointerToSelector(work));
    return 0;
}

/*##########################################################################
#
#   Name       : Multicast
#
#   Purpose....: Multicast records in set, in as many messages as
#                needed, and note the time
#
##########################################################################*/
static void Multicast(struct TMdnsWork *work, unsigned char *set, int mode)
{
    long long now;
    int size;
    int r;

    for (;;)
    {
        Lock();

        memset(work->Known, 0, REC_COUNT);
        memcpy(work->Before, set, REC_COUNT);

        size = BuildResponse(work, set, mode);

        if (size && mode == MODE_NORMAL)
        {
            now = Now();
            for (r = 0; r < REC_COUNT; r++)
                if (work->Before[r] && !set[r])
                    LastMc[r] = now;
        }

        Unlock();

        if (!size)
            break;

        SendUdp(MDNS_GROUP, MDNS_PORT, work->Msg, size);
    }
}

/*##########################################################################
#
#   Name       : SetState
#
#   Purpose....: Change host state and clear events
#
##########################################################################*/
static void SetState(int state, long ip)
{
    Lock();

    if (State.Ip != ip)
    {
        State.Ip = ip;
        DnsReverseName(ip, State.Reverse);
        memset(LastMc, 0, REC_HOST_COUNT * sizeof(long long));
    }

    State.State = state;
    Conflict = 0;
    ProbeLost = 0;
    memset(Pending, 0, REC_COUNT);

    Unlock();
}

/*##########################################################################
#
#   Name       : Rename
#
#   Purpose....: Pick next host name after a conflict (9)
#
##########################################################################*/
static void Rename()
{
    Lock();
    Suffix++;
    SetHostName();
    Unlock();
}

/*##########################################################################
#
#   Name       : ConflictBackoff
#
#   Purpose....: Record conflict. After 15 conflicts in 10 s each new
#                probe attempt is delayed 5 s (8.1). Only called by
#                the mDNS thread
#
#   Returns....: Delay
#
##########################################################################*/
static long long ConflictBackoff(long long now)
{
    long long oldest = ConflictTime[ConflictIndex];

    ConflictTime[ConflictIndex] = now;
    ConflictIndex = (ConflictIndex + 1) % CONFLICT_COUNT;

    if (oldest && now - oldest < MS(10000))
        return MS(5000);
    else
        return 0;
}

/*##########################################################################
#
#   Name       : ConflictDelay
#
#   Purpose....: Record host name conflict, and wait if needed
#
##########################################################################*/
static void ConflictDelay(long ip)
{
    long long end;

    end = Now();
    end += ConflictBackoff(end);

    while (Now() < end && GetIpAddress() == ip)
        WaitUntil(end);
}

/*##########################################################################
#
#   Name       : MakeLabel
#
#   Purpose....: Set service label from base label and suffix
#                (label, label (2), label (3), ...)
#
##########################################################################*/
static void MakeLabel(struct TMdnsService *svc)
{
    char digits[12];
    char num[16];
    int ndigits = 0;
    int numlen = 0;
    int len;
    int val;

    len = strlen(svc->Base);

    if (svc->Suffix > 1)
    {
        val = svc->Suffix;
        while (val)
        {
            digits[ndigits++] = (char)('0' + val % 10);
            val /= 10;
        }

        num[numlen++] = ' ';
        num[numlen++] = '(';
        while (ndigits)
            num[numlen++] = digits[--ndigits];
        num[numlen++] = ')';

        /* don't split an UTF-8 character */

        if (len + numlen > DNS_MAX_LABEL)
        {
            len = DNS_MAX_LABEL - numlen;
            while (len > 0 && (svc->Base[len] & 0xC0) == 0x80)
                len--;
        }
    }

    memcpy(svc->Label, svc->Base, len);
    memcpy(svc->Label + len, num, numlen);
    svc->Label[len + numlen] = 0;
}

/*##########################################################################
#
#   Name       : SetServiceName
#
#   Purpose....: Set label & instance name of service. The suffix is
#                increased until no other local service has the name.
#                Caller holds Section
#
##########################################################################*/
static void SetServiceName(int s)
{
    struct TMdnsService *svc = &Svc[s];
    int i;

    for (;;)
    {
        MakeLabel(svc);
        strcpy(svc->Inst, svc->Label);
        strcat(svc->Inst, ".");
        strcat(svc->Inst, svc->Type);

        for (i = 0; i < MAX_SERVICES; i++)
            if (i != s && Svc[i].State != SVC_FREE && DnsSameName(Svc[i].Inst, svc->Inst))
                break;

        if (i == MAX_SERVICES)
            return;

        svc->Suffix++;
    }
}

/*##########################################################################
#
#   Name       : StartService
#
#   Purpose....: Start probing for service. Caller holds Section
#
##########################################################################*/
static void StartService(int s, long long delay)
{
    struct TMdnsService *svc = &Svc[s];
    int k;

    svc->State = SVC_PROBING;
    svc->Conflict = 0;
    svc->ProbeLost = 0;
    svc->Count = 3;
    svc->Next = Now() + delay + MS(RdosGetRandom(250));

    for (k = 0; k < SREC_COUNT; k++)
    {
        LastMc[SVC_REC(s, k)] = 0;
        Pending[SVC_REC(s, k)] = 0;
    }
}

/*##########################################################################
#
#   Name       : StartServices
#
#   Purpose....: Start probing for all services, now that the host
#                name is ours
#
##########################################################################*/
static void StartServices()
{
    int s;

    Lock();

    for (s = 0; s < MAX_SERVICES; s++)
        if (Svc[s].State != SVC_FREE && Svc[s].State != SVC_GOODBYE)
            StartService(s, 0);

    Unlock();
}

/*##########################################################################
#
#   Name       : StopServices
#
#   Purpose....: Stop all services, when the host name is lost
#
##########################################################################*/
static void StopServices()
{
    int s;

    Lock();

    for (s = 0; s < MAX_SERVICES; s++)
    {
        switch (Svc[s].State)
        {
            case SVC_PROBING:
            case SVC_ACTIVE:
                Svc[s].State = SVC_WAIT;
                break;

            case SVC_GOODBYE:
                Svc[s].State = SVC_FREE;
                break;
        }
    }

    Unlock();
}

/*##########################################################################
#
#   Name       : RunService
#
#   Purpose....: Probe, announce or remove service
#
#   Returns....: Time of next event, 0 if none
#
##########################################################################*/
static long long RunService(struct TMdnsWork *work, int s)
{
    struct TMdnsService *svc = &Svc[s];
    long long now = Now();
    long long next = 0;
    int probe = 0;
    int announce = 0;
    int goodbye = 0;
    int i;

    Lock();

    switch (svc->State)
    {
        case SVC_PROBING:
            if (svc->Conflict)
            {
                svc->Suffix++;
                SetServiceName(s);
                StartService(s, ConflictBackoff(now));
            }
            else if (svc->ProbeLost)
            {
                /* lost tiebreak: wait 1 s, then probe again */

                StartService(s, MS(1000));
            }
            else if (now >= svc->Next)
            {
                if (svc->Count)
                {
                    probe = BuildProbe(work, svc->Inst, SVC_REC(s, SREC_TXT), SVC_REC(s, SREC_SRV));
                    svc->Count--;
                    svc->Next = now + MS(250);
                }
                else
                {
                    svc->State = SVC_ACTIVE;
                    svc->Count = 2;
                    svc->Next = now;
                }
            }
            break;

        case SVC_ACTIVE:
            if (svc->Conflict)
            {
                svc->Suffix++;
                SetServiceName(s);
                StartService(s, ConflictBackoff(now));
            }
            break;

        case SVC_GOODBYE:
            goodbye = 1;
            break;
    }

    /* announce twice, 1 s apart (8.3), also after TXT change (8.4) */

    if (svc->State == SVC_ACTIVE && svc->Count && now >= svc->Next)
    {
        announce = 1;
        svc->Count--;
        svc->Next = now + MS(1000);
    }

    if (svc->State == SVC_PROBING || (svc->State == SVC_ACTIVE && svc->Count))
        next = svc->Next;

    memset(work->Set, 0, REC_COUNT);

    if (announce)
    {
        for (i = 0; i < SREC_COUNT; i++)
            work->Set[SVC_REC(s, i)] = 1;
    }

    if (goodbye)
    {
        work->Set[SVC_REC(s, SREC_PTR)] = 1;
        work->Set[SVC_REC(s, SREC_SRV)] = 1;
        work->Set[SVC_REC(s, SREC_TXT)] = 1;
        work->Set[SVC_REC(s, SREC_ENUM)] = 1;

        /* the type is still enumerated if another service has it */

        for (i = 0; i < MAX_SERVICES; i++)
            if (i != s && Svc[i].State == SVC_ACTIVE && DnsSameName(Svc[i].Type, svc->Type))
                work->Set[SVC_REC(s, SREC_ENUM)] = 0;
    }

    Unlock();

    if (probe)
        SendUdp(MDNS_GROUP, MDNS_PORT, work->Msg, probe);

    if (announce)
        Multicast(work, work->Set, MODE_NORMAL);

    if (goodbye)
    {
        Multicast(work, work->Set, MODE_GOODBYE);

        Lock();
        svc->State = SVC_FREE;
        Unlock();
    }

    return next;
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
#   Purpose....: Probe until we own a host name (8.1, 8.2, 9). The
#                reverse PTR record is derived from our unique IP
#                address and is not probed
#
#   Returns....: FALSE if the IP address changed
#
##########################################################################*/
static int Claim(struct TMdnsWork *work, long ip)
{
    long long t;
    int size;
    int i;
    int ok;

    for (;;)
    {
        SetState(STATE_PROBING, ip);

        ok = WaitProbe(Now() + MS(RdosGetRandom(250)), ip);

        for (i = 0; i < 3 && ok; i++)
        {
            Lock();
            size = BuildProbe(work, State.Host, REC_A, -1);
            Unlock();

            if (size)
                SendUdp(MDNS_GROUP, MDNS_PORT, work->Msg, size);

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
#                multicast responses and run services until the IP
#                address changes or a conflict is seen
#
##########################################################################*/
static void Serve(struct TMdnsWork *work, long ip)
{
    long long now;
    long long next;
    long long announce;
    long long t;
    int left = 2;
    int send;
    int s;

    StartServices();
    announce = Now();

    for (;;)
    {
        if (GetIpAddress() != ip || Conflict)
            return;

        now = Now();

        if (left && now >= announce)
        {
            memset(work->Set, 0, REC_COUNT);
            work->Set[REC_A] = 1;
            work->Set[REC_PTR] = 1;
            work->Set[REC_NSEC_HOST] = 1;
            Multicast(work, work->Set, MODE_NORMAL);

            left--;
            announce = now + MS(1000);
        }

        send = 0;
        Lock();

        if (!IsEmpty(Pending) && PendTime <= now)
        {
            memcpy(work->Set, Pending, REC_COUNT);
            memset(Pending, 0, REC_COUNT);
            send = 1;
        }

        Unlock();

        if (send)
            Multicast(work, work->Set, MODE_NORMAL);

        next = now + MS(1000);

        if (left && announce < next)
            next = announce;

        for (s = 0; s < MAX_SERVICES; s++)
        {
            t = RunService(work, s);
            if (t && t < next)
                next = t;
        }

        Lock();
        if (!IsEmpty(Pending) && PendTime < next)
            next = PendTime;
        Unlock();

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

        StopServices();
    }
}

/*##########################################################################
#
#   Name       : ParseServiceName
#
#   Purpose....: Split "<label>._service._tcp" into label and type
#                ("_service._tcp.local"). "._udp" is also accepted, and
#                so is a trailing ".local" or ".". The label is 1-63
#                bytes of UTF-8 without dots or control characters.
#                The label is optional ("_service._tcp"); the first
#                label of the host name is then used. The service
#                name is 1-15 letters, digits or hyphens (RFC 6335),
#                and its leading underscore is optional ("ux700._tcp")
#
#   Returns....: TRUE if valid
#
##########################################################################*/
static int ParseServiceName(const char *name, char *label, char *type)
{
    int len = strlen(name);
    int dot;
    int start;
    int svc;
    int i;
    char ch;

    if (len > DNS_MAX_NAME)
        return 0;

    if (len && name[len - 1] == '.')
        len--;

    if (len > 6 && SameText(name + len - 6, ".local", 6))
        len -= 6;

    if (len < 6 || name[len - 5] != '.')
        return 0;

    if (!SameText(name + len - 4, "_tcp", 4) && !SameText(name + len - 4, "_udp", 4))
        return 0;

    /* service name */

    dot = len - 5;
    start = dot - 1;
    while (start >= 0 && name[start] != '.')
        start--;

    /* start < 0: no instance label, so the host name is used */

    if (start == 0 || start > DNS_MAX_LABEL)
        return 0;

    /* the leading underscore of the service name is optional */

    svc = start + 1;
    if (name[svc] == '_')
        svc++;

    if (dot - svc < 1 || dot - svc > 15)
        return 0;

    for (i = svc; i < dot; i++)
    {
        ch = name[i];
        if (!(ch >= 'a' && ch <= 'z') && !(ch >= 'A' && ch <= 'Z') && !(ch >= '0' && ch <= '9') && ch != '-')
            return 0;
    }

    /* instance label */

    if (start < 0)
        strcpy(label, BaseLabel);
    else
    {
        for (i = 0; i < start; i++)
        {
            ch = name[i];
            if ((unsigned char)ch < 0x20 || ch == 0x7F || ch == '.')
                return 0;
        }

        memcpy(label, name, start);
        label[start] = 0;
    }

    type[0] = '_';
    memcpy(type + 1, name + svc, len - svc);
    strcpy(type + 1 + len - svc, ".local");
    return 1;
}

/*##########################################################################
#
#   Name       : PublishService
#
#   Purpose....: Publish service
#
#   Returns....: Handle, 0 on failure
#
##########################################################################*/
static int PublishService(const char *name, int port)
{
    struct TMdnsHandle *handle;
    struct TMdnsService *svc;
    char label[DNS_MAX_LABEL + 1];
    char type[MAX_TYPE];
    int s;

    if (!Enabled || port <= 0 || port > 0xFFFF)
        return 0;

    if (!ParseServiceName(name, label, type))
        return 0;

    handle = (struct TMdnsHandle *)RdosAllocateHandle(MDNS_HANDLE, sizeof(struct TMdnsHandle));
    if (!handle)
        return 0;

    handle->Header.sign = MDNS_HANDLE;

    Lock();

    for (s = 0; s < MAX_SERVICES; s++)
        if (Svc[s].State == SVC_FREE)
            break;

    if (s < MAX_SERVICES)
    {
        svc = &Svc[s];
        memset(svc, 0, sizeof(struct TMdnsService));
        strcpy(svc->Base, label);
        strcpy(svc->Type, type);
        svc->Port = port;
        svc->Txt[0] = 0;                /* empty TXT is a single empty string */
        svc->TxtLen = 1;
        svc->Suffix = 1;
        SetServiceName(s);

        if (State.State == STATE_ACTIVE)
            StartService(s, 0);
        else
            svc->State = SVC_WAIT;
    }

    Unlock();

    if (s == MAX_SERVICES)
    {
        RdosFreeHandle((struct THandleHeader *)handle);
        return 0;
    }

    handle->Index = s;
    Wake();
    return (unsigned short)handle->Header.handle;
}

/*##########################################################################
#
#   Name       : SetServiceTxt
#
#   Purpose....: Set TXT record of service. txt is a list of strings
#                (normally key=value), each ended by a null, and the
#                list is ended by an empty string
#
#   Returns....: TRUE if ok
#
##########################################################################*/
static int SetServiceTxt(int h, const char *txt)
{
    struct TMdnsHandle *handle;
    struct TMdnsService *svc;
    unsigned char *buf;
    int len = 0;
    int ok = 1;
    int n;

    buf = (unsigned char *)RdosAllocateSmallGlobalMem(MAX_TXT);

    while (*txt && ok)
    {
        n = strlen(txt);
        if (n > 255 || len + n + 1 > MAX_TXT)
            ok = 0;
        else
        {
            buf[len++] = (unsigned char)n;
            memcpy(buf + len, txt, n);
            len += n;
            txt += n + 1;
        }
    }

    if (!len)
        buf[len++] = 0;

    if (ok)
    {
        handle = (struct TMdnsHandle *)RdosDerefHandle(MDNS_HANDLE, h);
        if (handle)
        {
            Lock();

            svc = &Svc[handle->Index];
            if (svc->TxtLen != len || memcmp(svc->Txt, buf, len))
            {
                memcpy(svc->Txt, buf, len);
                svc->TxtLen = len;

                /* announce the new TXT record (8.4) */

                if (svc->State == SVC_ACTIVE)
                {
                    svc->Count = 2;
                    svc->Next = Now();
                }
            }

            Unlock();
            Wake();
        }
        else
            ok = 0;
    }

    RdosFreeMem(RdosPointerToSelector(buf));
    return ok;
}

/*##########################################################################
#
#   Name       : GetServiceName
#
#   Purpose....: Get current instance label of service
#
#   Returns....: Length, -1 if the name isn't ours yet or buf is
#                too small
#
##########################################################################*/
static int GetServiceName(int h, char *buf, int size)
{
    struct TMdnsHandle *handle;
    struct TMdnsService *svc;
    char label[DNS_MAX_LABEL + 1];
    int len = -1;

    handle = (struct TMdnsHandle *)RdosDerefHandle(MDNS_HANDLE, h);
    if (!handle)
        return -1;

    Lock();

    svc = &Svc[handle->Index];
    if (svc->State == SVC_ACTIVE)
    {
        strcpy(label, svc->Label);
        len = strlen(label);
    }

    Unlock();

    if (len < 0 || len >= size)
        return -1;

    memcpy(buf, label, len + 1);
    return len;
}

/*##########################################################################
#
#   Name       : CloseService
#
#   Purpose....: Remove service. Goodbye packets are sent if the
#                service was announced
#
##########################################################################*/
static void CloseService(int h)
{
    struct TMdnsHandle *handle;
    struct TMdnsService *svc;
    int s;
    int k;

    handle = (struct TMdnsHandle *)RdosDerefHandle(MDNS_HANDLE, h);
    if (!handle)
        return;

    s = handle->Index;

    Lock();

    svc = &Svc[s];
    if (svc->State == SVC_ACTIVE)
        svc->State = SVC_GOODBYE;
    else
        svc->State = SVC_FREE;

    for (k = 0; k < SREC_COUNT; k++)
        Pending[SVC_REC(s, k)] = 0;

    Unlock();

    RdosFreeHandle((struct THandleHeader *)handle);
    Wake();
}

/*##########################################################################
#
#   Name       : ImplPublishMdnsService16 / ImplPublishMdnsService32
#
#   Purpose....: Publish mDNS service gate
#
#   In params..: ES:(E)DI   Service instance name ("label._http._tcp"),
#                           or "_http._tcp" / "http._tcp" to use the host name
#                CX         Port
#   Returns....: BX         Handle, CY on failure
#
##########################################################################*/
#pragma aux ImplPublishMdnsService32 "*" rdosdev parm routine [es edi] [ecx] value [ebx] modify exact []
int __far ImplPublishMdnsService32(char *name, int port)
{
    int handle;

    handle = PublishService(name, port & 0xFFFF);
    if (handle)
    {
        RdosSetSuccess();
        return handle;
    }

    RdosSetFailure();
    return 0;
}

#pragma aux ImplPublishMdnsService16 "*" rdosdev parm routine [es edi] [ecx] value [ebx] modify exact []
int __far ImplPublishMdnsService16(char *name, int port)
{
    int handle;

    handle = PublishService(RdosSelectorOffsetToPointer(RdosPointerToSelector(name), RdosPointerToOffset(name) & 0xFFFF),
                            port & 0xFFFF);
    if (handle)
    {
        RdosSetSuccess();
        return handle;
    }

    RdosSetFailure();
    return 0;
}

/*##########################################################################
#
#   Name       : ImplSetMdnsServiceTxt16 / ImplSetMdnsServiceTxt32
#
#   Purpose....: Set mDNS service TXT gate
#
#   In params..: BX         Handle
#                ES:(E)DI   TXT strings, each ended by a null. The
#                           list is ended by an empty string
#   Returns....: CY on failure
#
##########################################################################*/
#pragma aux ImplSetMdnsServiceTxt32 "*" rdosdev parm routine [ebx] [es edi] modify exact []
void __far ImplSetMdnsServiceTxt32(int handle, char *txt)
{
    if (SetServiceTxt(handle & 0xFFFF, txt))
        RdosSetSuccess();
    else
        RdosSetFailure();
}

#pragma aux ImplSetMdnsServiceTxt16 "*" rdosdev parm routine [ebx] [es edi] modify exact []
void __far ImplSetMdnsServiceTxt16(int handle, char *txt)
{
    if (SetServiceTxt(handle & 0xFFFF, RdosSelectorOffsetToPointer(RdosPointerToSelector(txt), RdosPointerToOffset(txt) & 0xFFFF)))
        RdosSetSuccess();
    else
        RdosSetFailure();
}

/*##########################################################################
#
#   Name       : ImplGetMdnsServiceName16 / ImplGetMdnsServiceName32
#
#   Purpose....: Get mDNS service name gate
#
#   In params..: BX         Handle
#                ES:(E)DI   Buffer
#                (E)CX      Size of buffer
#   Returns....: EAX        Length of instance label, CY if not
#                           published yet (still probing)
#
##########################################################################*/
#pragma aux ImplGetMdnsServiceName32 "*" rdosdev parm routine [ebx] [es edi] [ecx] value [eax] modify exact []
int __far ImplGetMdnsServiceName32(int handle, char *buf, int size)
{
    int len;

    len = GetServiceName(handle & 0xFFFF, buf, size);
    if (len >= 0)
    {
        RdosSetSuccess();
        return len;
    }

    RdosSetFailure();
    return 0;
}

#pragma aux ImplGetMdnsServiceName16 "*" rdosdev parm routine [ebx] [es edi] [ecx] value [eax] modify exact []
int __far ImplGetMdnsServiceName16(int handle, char *buf, int size)
{
    int len;

    len = GetServiceName(handle & 0xFFFF,
                         RdosSelectorOffsetToPointer(RdosPointerToSelector(buf), RdosPointerToOffset(buf) & 0xFFFF),
                         size & 0xFFFF);
    if (len >= 0)
    {
        RdosSetSuccess();
        return len;
    }

    RdosSetFailure();
    return 0;
}

/*##########################################################################
#
#   Name       : ImplCloseMdnsService
#
#   Purpose....: Close mDNS service gate
#
#   In params..: BX         Handle
#
##########################################################################*/
#pragma aux ImplCloseMdnsService "*" rdosdev parm routine [ebx] modify exact []
void __far ImplCloseMdnsService(int handle)
{
    CloseService(handle & 0xFFFF);
}

/*##########################################################################
#
#   Name       : MdnsDeleteHandle
#
#   Purpose....: Delete handle callback (process exit)
#
#   In params..: BX         Handle
#
##########################################################################*/
#pragma aux MdnsDeleteHandle "*" rdosdev parm routine [ebx] modify exact []
void __far MdnsDeleteHandle(int handle)
{
    CloseService(handle & 0xFFFF);
}

/*##########################################################################
#
#   Name       : InitTaskMdns
#
#   Purpose....: Init mDNS, tasking part. Called from ip.asm. The
#                responder is disabled if HOST is not defined, and
#                then services cannot be published
#
##########################################################################*/
#pragma aux InitTaskMdns "*" rdosdev modify exact []
void __far InitTaskMdns()
{
    RdosInitKernelSection(&Section);

    RdosRegisterHandle(MDNS_HANDLE, (__rdos_handle_delete_callback *)&MdnsDeleteHandle);

    RdosRegisterSegUserGate(usergate_publish_mdns_service, GATE_ES_IN,
                            (__rdos_gate_callback *)&ImplPublishMdnsService16,
                            (__rdos_gate_callback *)&ImplPublishMdnsService32,
                            "Publish mDNS Service");

    RdosRegisterSegUserGate(usergate_set_mdns_service_txt, GATE_ES_IN,
                            (__rdos_gate_callback *)&ImplSetMdnsServiceTxt16,
                            (__rdos_gate_callback *)&ImplSetMdnsServiceTxt32,
                            "Set mDNS Service TXT");

    RdosRegisterSegUserGate(usergate_get_mdns_service_name, GATE_ES_IN,
                            (__rdos_gate_callback *)&ImplGetMdnsServiceName16,
                            (__rdos_gate_callback *)&ImplGetMdnsServiceName32,
                            "Get mDNS Service Name");

    RdosRegisterBimodalUserGate(usergate_close_mdns_service, (__rdos_gate_callback *)&ImplCloseMdnsService, "Close mDNS Service");

    if (!GetBaseLabel())
        return;

    State.State = STATE_IDLE;
    SetHostName();
    Enabled = 1;

    ListenUdpPort(MDNS_PORT, (TUdpListenCallback *)&MdnsReceive);
    RdosCreateKernelThread(5, 0x2000, &MdnsThread, "mDNS", 0);
}
