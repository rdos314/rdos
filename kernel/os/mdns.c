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
# Answers queries for <host name>.local (A) and for the reverse name
# of our IP address (PTR). Queries from port 5353 are answered by
# multicast. Queries from other ports ("legacy" one-shot queries, like
# the ones dns.c sends) are answered by unicast to the sender.
#
# The responder is only enabled when the HOST environment variable is
# defined. Resolving .local names works without it.
#
# Probing for name conflicts and unsolicited announcements are not
# implemented.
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

#define UDP_PROTOCOL        17
#define UDP_HEADER_SIZE     8

#define UserGate_get_ip_address 0x3e 0x67 0x9a 100 0 0 0 3 0

struct TMdnsWork
{
    char Host[DNS_MAX_NAME + 2];
    char Name[DNS_MAX_NAME + 2];
    char Reverse[DNS_REVERSE_SIZE];
    unsigned char Rdata[DNS_MAX_NAME + 2];
    unsigned char Msg[MDNS_MSG_SIZE];
};

typedef void __far (TUdpListenCallback)();

extern long GetIpAddress(void);
#pragma aux GetIpAddress = \
    UserGate_get_ip_address \
    __value [__edx]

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
#   Purpose....: Get our mDNS name: first label of HOST + .local
#
#   Returns....: Length of name, 0 if HOST is missing or invalid
#                (mDNS responder disabled)
#
##########################################################################*/
int MdnsGetLocalName(char *buf, int size)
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

    if (len == 0 || len > DNS_MAX_LABEL || len + 7 > size)
        return 0;

    memcpy(buf, host, len);
    strcpy(buf + len, ".local");
    return len + 6;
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

    if (pos + DNS_MAX_NAME + 2 + 10 + rdlen > MDNS_MSG_SIZE)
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
#   Name       : Respond
#
#   Purpose....: Answer mDNS query if it asks for our records
#
##########################################################################*/
static void Respond(struct TMdnsWork *work, long src_ip, int src_port, const unsigned char *query, int size)
{
    const struct TDnsHeader *hdr = (const struct TDnsHeader *)query;
    struct TDnsHeader *resp = (struct TDnsHeader *)work->Msg;
    long ip;
    long ttl;
    int legacy;
    int want_a = 0;
    int want_ptr = 0;
    int count;
    int answers = 0;
    int qtype;
    int qclass;
    int pos;
    int cls;
    int len;

    if (size < (int)sizeof(struct TDnsHeader))
        return;

    if (DnsGet16((const unsigned char *)&hdr->Flags) & (DNS_FLAG_RESPONSE | DNS_FLAG_OPCODE))
        return;

    ip = MdnsGetMyIp();
    if (!ip || !MdnsGetLocalName(work->Host, sizeof(work->Host)))
        return;

    DnsReverseName(ip, work->Reverse);

    /* check questions */

    count = DnsGet16((const unsigned char *)&hdr->QdCount);
    pos = sizeof(struct TDnsHeader);

    while (count--)
    {
        if (DnsReadName(query, size, pos, work->Name, sizeof(work->Name)) < 0)
            return;

        pos = DnsSkipName(query, size, pos);
        if (pos < 0 || pos + 4 > size)
            return;

        qtype = DnsGet16(query + pos);
        qclass = DnsGet16(query + pos + 2) & DNS_CLASS_MASK;
        pos += 4;

        if (qclass != DNS_CLASS_IN && qclass != DNS_CLASS_ANY)
            continue;

        if ((qtype == DNS_TYPE_A || qtype == DNS_TYPE_ANY) && DnsSameName(work->Name, work->Host))
            want_a = 1;

        if ((qtype == DNS_TYPE_PTR || qtype == DNS_TYPE_ANY) && DnsSameName(work->Name, work->Reverse))
            want_ptr = 1;
    }

    if (!want_a && !want_ptr)
        return;

    /* build response */

    legacy = src_port != MDNS_PORT;

    memset(resp, 0, sizeof(struct TDnsHeader));
    DnsPut16((unsigned char *)&resp->Flags, DNS_FLAG_RESPONSE | DNS_FLAG_AUTHORITY);

    if (legacy)
    {
        /* echo id and questions, no cache-flush bit, short TTL */

        if (pos > MDNS_MSG_SIZE / 2)
            return;

        resp->Id = hdr->Id;
        resp->QdCount = hdr->QdCount;
        memcpy(work->Msg + sizeof(struct TDnsHeader), query + sizeof(struct TDnsHeader), pos - sizeof(struct TDnsHeader));
        cls = DNS_CLASS_IN;
        ttl = MDNS_LEGACY_TTL;
    }
    else
    {
        pos = sizeof(struct TDnsHeader);
        cls = DNS_CLASS_IN | DNS_CLASS_FLAG;
        ttl = MDNS_TTL;
    }

    if (want_a)
    {
        pos = PutRecord(work->Msg, pos, work->Host, DNS_TYPE_A, cls, ttl, (const unsigned char *)&ip, 4);
        if (pos < 0)
            return;
        answers++;
    }

    if (want_ptr)
    {
        len = DnsEncodeName(work->Rdata, work->Host);
        pos = PutRecord(work->Msg, pos, work->Reverse, DNS_TYPE_PTR, cls, ttl, work->Rdata, len);
        if (pos < 0)
            return;
        answers++;
    }

    DnsPut16((unsigned char *)&resp->AnCount, answers);

    if (legacy)
        SendUdp(src_ip, src_port, work->Msg, pos);
    else
        SendUdp(MDNS_GROUP, MDNS_PORT, work->Msg, pos);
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
#   Returns....: CX         0 (replies are sent by Respond)
#
##########################################################################*/
#pragma aux MdnsReceive "*" rdosdev parm routine [edx] [eax] [ecx] [es edi] value [ecx] modify exact []
int __far MdnsReceive(long src_ip, int src_port, int size, unsigned char *data)
{
    struct TMdnsWork *work;

    work = (struct TMdnsWork *)RdosAllocateSmallGlobalMem(sizeof(struct TMdnsWork));
    Respond(work, src_ip, src_port & 0xFFFF, data, size & 0xFFFF);
    RdosFreeMem(RdosPointerToSelector(work));

    return 0;
}

/*##########################################################################
#
#   Name       : InitTaskMdns
#
#   Purpose....: Init mDNS, tasking part. Called from ip.asm
#
##########################################################################*/
#pragma aux InitTaskMdns "*" rdosdev modify exact []
void __far InitTaskMdns()
{
    char name[DNS_MAX_LABEL + 8];

    if (MdnsGetLocalName(name, sizeof(name)))
    ListenUdpPort(MDNS_PORT, (TUdpListenCallback *)&MdnsReceive);
}
