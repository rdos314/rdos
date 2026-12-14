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
# dns.c
# Simple client-only DNS implementation. Names ending in .local are
# resolved with one-shot multicast DNS queries
#
########################################################################*/

#include <string.h>

#include "rdos.h"
#include "rdosdev.h"
#include "dnsmsg.h"
#include "ipcache.h"
#include "mdns.h"

#define DNS_PORT            53
#define DNS_TIMEOUT         2000
#define MDNS_TIMEOUT        1000

#define DNS_MAX_SERVERS     4

#define UserGate_get_ppp_dns 0x3e 0x67 0x9a 89 0 0 0 3 0

struct TDnsResult
{
    unsigned char *Msg;
    int Size;
    int DataPos;
    int DataLen;
};

union TDnsPair
{
    long long Both;
    long Ip[2];
};

/* environment (ip.asm) */

extern long GetIPNumber(const char *name);
#pragma aux GetIPNumber "*" parm [es edi] value [eax] modify [eax]

extern void WriteIpEnv(long ip, const char *name);
#pragma aux WriteIpEnv "*" parm [edx] [es edi] modify []

/* gates */

extern long long GetPppDns(void);
#pragma aux GetPppDns = \
    UserGate_get_ppp_dns \
    __value [__edx __eax]

/* returns size of answer, or 0 on failure */

extern int UdpQuery(long timeout_ms, short dest_port, long ip, void *req, int size, unsigned char **answer);
#pragma aux UdpQuery = \
    OsGate_query_udp \
    "jc uq_fail" \
    "mov fs:[esi],edi" \
    "mov fs:[esi+04],es" \
    "jmp uq_done" \
    "uq_fail: " \
    "xor ecx,ecx" \
    "uq_done: " \
    __parm [__eax] [__bx] [__edx] [__es __edi] [__ecx] [__fs __esi] \
    __value [__ecx] \
    __modify [__eax __ebx __edx __esi __edi __es __fs]

static long Dns1;
static long Dns2;
static unsigned short CurrId;
static struct TSpinlock IdLock;

/*##########################################################################
#
#   Name       : Extend16
#
#   Purpose....: Clear upper half of offset in pointer from 16-bit caller
#
##########################################################################*/
static void *Extend16(void *p)
{
    return RdosSelectorOffsetToPointer(RdosPointerToSelector(p), RdosPointerToOffset(p) & 0xFFFF);
}

/*##########################################################################
#
#   Name       : FreeBuf
#
#   Purpose....: Free buffer allocated with RdosAllocateSmallGlobalMem
#                or returned by UdpQuery
#
##########################################################################*/
static void FreeBuf(void *p)
{
    RdosFreeMem(RdosPointerToSelector(p));
}

/*##########################################################################
#
#   Name       : NextId
#
#   Purpose....: Allocate DNS transaction id
#
##########################################################################*/
static unsigned short NextId()
{
    short int flags;
    unsigned short id;

    flags = RdosRequestSpinlock(&IdLock);
    id = CurrId++;
    RdosReleaseSpinlock(&IdLock, flags);

    return id;
}

/*##########################################################################
#
#   Name       : CreateQuery
#
#   Purpose....: Create DNS query for name
#
#   Returns....: Query, 0 if name is invalid
#
##########################################################################*/
static unsigned char *CreateQuery(const char *name, int type, int flags, int *size)
{
    struct TDnsHeader *hdr;
    unsigned char *msg;
    int namelen;
    int pos;

    namelen = strlen(name);
    if (namelen == 0 || namelen > DNS_MAX_NAME)
        return 0;

    msg = (unsigned char *)RdosAllocateSmallGlobalMem(sizeof(struct TDnsHeader) + namelen + 2 + 4);

    hdr = (struct TDnsHeader *)msg;
    memset(hdr, 0, sizeof(struct TDnsHeader));
    hdr->Id = NextId();
    DnsPut16((unsigned char *)&hdr->Flags, flags);
    DnsPut16((unsigned char *)&hdr->QdCount, 1);

    pos = DnsEncodeName(msg + sizeof(struct TDnsHeader), name);
    if (pos == 0)
    {
        FreeBuf(msg);
        return 0;
    }

    pos += sizeof(struct TDnsHeader);
    DnsPut16(msg + pos, type);
    DnsPut16(msg + pos + 2, DNS_CLASS_IN);
    *size = pos + 4;

    return msg;
}

/*##########################################################################
#
#   Name       : FindAnswer
#
#   Purpose....: Validate reply and find first answer of type
#
#   Returns....: TRUE if found (DataPos & DataLen set)
#
##########################################################################*/
static int FindAnswer(struct TDnsResult *res, unsigned short id, int type)
{
    const unsigned char *msg = res->Msg;
    const struct TDnsHeader *hdr = (const struct TDnsHeader *)msg;
    int size = res->Size;
    int count;
    int pos;
    int atype;
    int aclass;
    int len;

    if (size < (int)sizeof(struct TDnsHeader))
        return 0;

    if (hdr->Id != id)
        return 0;

    if ((DnsGet16((const unsigned char *)&hdr->Flags) & DNS_FLAG_RESPONSE) == 0)
        return 0;

    if (DnsGet16((const unsigned char *)&hdr->QdCount) != 1)
        return 0;

    count = DnsGet16((const unsigned char *)&hdr->AnCount);

    pos = DnsSkipName(msg, size, sizeof(struct TDnsHeader));
    if (pos < 0 || pos + 4 > size)
        return 0;

    if (DnsGet16(msg + pos) != type || (DnsGet16(msg + pos + 2) & DNS_CLASS_MASK) != DNS_CLASS_IN)
        return 0;

    pos += 4;

    while (count--)
    {
        pos = DnsSkipName(msg, size, pos);
        if (pos < 0 || pos + 10 > size)
            return 0;

        atype = DnsGet16(msg + pos);
        aclass = DnsGet16(msg + pos + 2) & DNS_CLASS_MASK;
        len = DnsGet16(msg + pos + 8);
        pos += 10;

        if (pos + len > size)
            return 0;

        if (atype == type && aclass == DNS_CLASS_IN && (type != DNS_TYPE_A || len == 4))
        {
            res->DataPos = pos;
            res->DataLen = len;
            return 1;
        }

        pos += len;
    }
    return 0;
}

/*##########################################################################
#
#   Name       : GetServers
#
#   Purpose....: Get DNS servers to try, in order
#
#   Returns....: Number of servers
#
##########################################################################*/
static int GetServers(long *servers)
{
    union TDnsPair ppp;
    int count = 0;

    if (Dns1)
        servers[count++] = Dns1;

    if (Dns2)
        servers[count++] = Dns2;

    ppp.Both = GetPppDns();

    if (ppp.Ip[0])
        servers[count++] = ppp.Ip[0];

    if (ppp.Ip[1])
        servers[count++] = ppp.Ip[1];

    return count;
}

/*##########################################################################
#
#   Name       : QueryServer
#
#   Purpose....: Send query to one server
#
#   Returns....: TRUE if answered. Caller must free res->Msg
#
##########################################################################*/
static int QueryServer(long server, int port, long timeout, unsigned char *req, int size, int type, struct TDnsResult *res)
{
    unsigned short id = ((struct TDnsHeader *)req)->Id;

    res->Size = UdpQuery(timeout, (short)port, server, req, size, &res->Msg);

    if (res->Size)
    {
        if (FindAnswer(res, id, type))
            return 1;

        FreeBuf(res->Msg);
    }
    return 0;
}

/*##########################################################################
#
#   Name       : QueryDns
#
#   Purpose....: Query DNS servers until one answers
#
#   Returns....: TRUE if answered. Caller must free res->Msg
#
##########################################################################*/
static int QueryDns(const char *name, int type, struct TDnsResult *res)
{
    long servers[DNS_MAX_SERVERS];
    unsigned char *req;
    int count;
    int size;
    int i;
    int ok = 0;

    count = GetServers(servers);
    if (!count)
        return 0;

    req = CreateQuery(name, type, DNS_FLAG_RECURSION, &size);
    if (!req)
        return 0;

    for (i = 0; i < count && !ok; i++)
        ok = QueryServer(servers[i], DNS_PORT, DNS_TIMEOUT, req, size, type, res);

    FreeBuf(req);
    return ok;
}

/*##########################################################################
#
#   Name       : QueryMdns
#
#   Purpose....: Send one-shot mDNS query. Responders answer by unicast
#                since the query isn't sent from port 5353
#
#   Returns....: TRUE if answered. Caller must free res->Msg
#
##########################################################################*/
static int QueryMdns(const char *name, int type, struct TDnsResult *res)
{
    unsigned char *req;
    int size;
    int ok;

    req = CreateQuery(name, type, 0, &size);
    if (!req)
        return 0;

    ok = QueryServer(MDNS_GROUP, MDNS_PORT, MDNS_TIMEOUT, req, size, type, res);

    FreeBuf(req);
    return ok;
}

/*##########################################################################
#
#   Name       : NameToIp
#
#   Purpose....: Convert host name to IP address
#
#   Returns....: TRUE if found
#
##########################################################################*/
static int NameToIp(const char *name, long *ip)
{
    struct TDnsResult res;
    char local[DNS_MAX_LABEL + 8];
    int ok;

    *ip = CacheFindIpByName(name);
    if (*ip)
        return 1;

    if (GetHostNameSize(name) == 0)
        return 0;

    if (MdnsIsLocalName(name))
    {
        if (MdnsGetLocalName(local, sizeof(local)) && DnsSameName(name, local))
        {
            *ip = MdnsGetMyIp();
            return *ip != 0;
        }

        ok = QueryMdns(name, DNS_TYPE_A, &res);
    }
    else
        ok = QueryDns(name, DNS_TYPE_A, &res);

    if (!ok)
        return 0;

    memcpy(ip, res.Msg + res.DataPos, 4);
    FreeBuf(res.Msg);

    DefineHostByName(*ip, name);
    return 1;
}

/*##########################################################################
#
#   Name       : IpToName
#
#   Purpose....: Convert IP address to host name. Tries DNS first,
#                then mDNS
#
#   Returns....: Bytes copied to buf, -1 if not found
#
##########################################################################*/
static int IpToName(long ip, char *buf, int size)
{
    struct TDnsResult res;
    char revname[DNS_REVERSE_SIZE];
    int len;

    len = CacheGetNameByIp(ip, buf, size);
    if (len >= 0)
        return len;

    DnsReverseName(ip, revname);

    if (!QueryDns(revname, DNS_TYPE_PTR, &res))
        if (!QueryMdns(revname, DNS_TYPE_PTR, &res))
            return -1;

    len = DnsReadName(res.Msg, res.Size, res.DataPos, buf, size);
    if (len >= 0)
        len++;

    FreeBuf(res.Msg);
    return len;
}

/*##########################################################################
#
#   Name       : ImplNameToIp16 / ImplNameToIp32
#
#   Purpose....: Name to IP gate
#
#   In params..: ES:(E)DI   Host name
#   Returns....: EDX        IP address, CY on failure
#
##########################################################################*/
#pragma aux ImplNameToIp32 "*" rdosdev parm routine [es edi] value [edx] modify exact []
long __far ImplNameToIp32(char *name)
{
    long ip;

    if (NameToIp(name, &ip))
    {
        RdosSetSuccess();
        return ip;
    }

    RdosSetFailure();
    return 0;
}

#pragma aux ImplNameToIp16 "*" rdosdev parm routine [es edi] value [edx] modify exact []
long __far ImplNameToIp16(char *name)
{
    long ip;

    if (NameToIp((char *)Extend16(name), &ip))
    {
        RdosSetSuccess();
        return ip;
    }

    RdosSetFailure();
    return 0;
}

/*##########################################################################
#
#   Name       : ImplIpToName16 / ImplIpToName32
#
#   Purpose....: IP to name gate
#
#   In params..: EDX        IP address
#                ES:(E)DI   Name buffer
#                (E)CX      Size of buffer
#   Returns....: EAX        Length of name, CY on failure
#
##########################################################################*/
#pragma aux ImplIpToName32 "*" rdosdev parm routine [edx] [es edi] [ecx] value [eax] modify exact []
int __far ImplIpToName32(long ip, char *buf, int size)
{
    int len;

    len = IpToName(ip, buf, size);
    if (len >= 0)
    {
        RdosSetSuccess();
        return len;
    }

    RdosSetFailure();
    return 0;
}

#pragma aux ImplIpToName16 "*" rdosdev parm routine [edx] [es edi] [ecx] value [eax] modify exact []
int __far ImplIpToName16(long ip, char *buf, int size)
{
    int len;

    len = IpToName(ip, (char *)Extend16(buf), size & 0xFFFF);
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
#   Name       : ImplGetDns
#
#   Purpose....: Get DNS gate
#
#   Returns....: EAX        Primary DNS
#                EDX        Secondary DNS
#
##########################################################################*/
#pragma aux ImplGetDns "*" rdosdev value [edx eax] modify exact []
long long __far ImplGetDns()
{
    union TDnsPair dns;

    dns.Ip[0] = Dns1;
    dns.Ip[1] = Dns2;
    return dns.Both;
}

/*##########################################################################
#
#   Name       : DefineDns
#
#   Purpose....: DHCP option 6 (DNS servers) callback
#
#   In params..: ECX        Size of option
#                ES:EDI     Option data
#
##########################################################################*/
#pragma aux DefineDns "*" rdosdev parm routine [ecx] [es edi] modify exact []
void __far DefineDns(int size, char *data)
{
    long ip;

    if (size >= 4)
    {
        memcpy(&ip, data, 4);
        if (ip != Dns1)
        {
            Dns1 = ip;
            WriteIpEnv(ip, "DNS1");
        }
    }

    if (size >= 8)
    {
        memcpy(&ip, data + 4, 4);
        if (ip != Dns2)
        {
            Dns2 = ip;
            WriteIpEnv(ip, "DNS2");
        }
    }
}

/*##########################################################################
#
#   Name       : InitTaskDns
#
#   Purpose....: Init DNS, tasking part. Called from ip.asm
#
##########################################################################*/
#pragma aux InitTaskDns "*" rdosdev modify exact []
void __far InitTaskDns()
{
    CurrId = 1;
    RdosInitSpinlock(&IdLock);

    Dns1 = GetIPNumber("DNS1");
    Dns2 = GetIPNumber("DNS2");

    RdosRegisterSegUserGate(usergate_name_to_ip, GATE_ES_IN,
                            (__rdos_gate_callback *)&ImplNameToIp16,
                            (__rdos_gate_callback *)&ImplNameToIp32,
                            "Name To IP");

    RdosRegisterSegUserGate(usergate_ip_to_name, GATE_ES_IN,
                            (__rdos_gate_callback *)&ImplIpToName16,
                            (__rdos_gate_callback *)&ImplIpToName32,
                            "IP To Name");

    RdosRegisterBimodalUserGate(usergate_get_dns, (__rdos_gate_callback *)&ImplGetDns, "Get DNS IP");

    RdosAddDhcpOption(6, (__rdos_dhcp_option_callback *)&DefineDns);
}
