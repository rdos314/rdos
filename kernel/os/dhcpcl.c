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
# dhcpcl.c
# DHCP client (RFC 2131, RFC 2132)
#
# dhcp.asm contains the relay / server part that links a second network
# adapter to the primary network, and it validates and dispatches all
# received DHCP messages. It shares dhcp_server, dhcp_driver_sel,
# dhcp_done and dhcp_ip_lost with this module.
#
# The client suggests an IP address (option 50) in DHCPDISCOVER. This is
# initially the configured IP, and then the last address we got, so the
# server can give us the same address again. It is only suggested when
# the gateway we have for it answers ARP, since it is otherwise for
# another network. It is also left out in every second DHCPDISCOVER if
# there are no answers.
#
# If we have been moved to another network, the old server might still be
# reachable and offer the old address, which will not work. Therefore, the
# offered gateway must answer ARP on the adapter that received the offer.
# If it doesn't, the offer is ignored. It is only accepted if there are no
# better offers.
#
# All timing and all state changes are done in the DHCP thread. The
# receive callback only validates replies, and copies those that the
# current state is waiting for to Msg.
#
# IsNetAddressValid and CreateIpHeader wait for a signal from the ARP
# thread, and would return too early if somebody else signalled the DHCP
# thread. Therefore, it is only signalled when Waiting is set.
#
########################################################################*/

#include <string.h>

#include "rdos.h"
#include "rdosdev.h"

#define DHCP_SERVER_PORT    67
#define DHCP_CLIENT_PORT    68

#define UDP_PROTOCOL        17
#define UDP_HEADER_SIZE     8
#define IP_TTL              30

#define MSG_SIZE            1500
#define OUT_SIZE            576
#define MIN_MSG_SIZE        300         /* minimum BOOTP message (RFC 1542) */
#define MAX_PARAM           64
#define MAX_HOST_NAME       128

#define DEFAULT_LEASE       (60 * 60)
#define MIN_LEASE           10
#define INFINITE_LEASE      0xFFFFFFFF

#define DONE_TIMEOUT        12          /* let IP start without DHCP after this time */
#define FIRST_DELAY         4           /* retransmission (4.1) */
#define MAX_DELAY           64
#define REQUEST_TRIES       3
#define REBOOT_TRIES        2
#define REBOOT_DELAY        2
#define RENEW_DELAY         60          /* min time between renewals (4.4.5) */
#define DECLINE_DELAY       10          /* (3.1) */
#define MAX_REJECT          4           /* unreachable gateways */
#define REJECT_TRIES        2           /* before accepting any gateway */

#define TICKS_PER_SEC       1193182
#define SEC(x)              ((long long)(x) * TICKS_PER_SEC)

#define DHCP_MAGIC          0x63538263
#define FLAG_BROADCAST      0x80        /* network byte order */

/* options */

#define OPT_PAD             0
#define OPT_GATEWAY         3
#define OPT_HOST_NAME       12
#define OPT_REQ_IP          50
#define OPT_LEASE           51
#define OPT_OVERLOAD        52
#define OPT_MSG_TYPE        53
#define OPT_SERVER          54
#define OPT_PARAM           55
#define OPT_T1              58
#define OPT_T2              59
#define OPT_CLIENT_ID       61
#define OPT_END             255

/* message types */

#define DHCP_DISCOVER       1
#define DHCP_OFFER          2
#define DHCP_REQUEST        3
#define DHCP_DECLINE        4
#define DHCP_ACK            5
#define DHCP_NAK            6

/* states */

#define STATE_IDLE          0           /* ignore all replies */
#define STATE_SELECTING     1
#define STATE_REQUESTING    2
#define STATE_BOUND         3
#define STATE_RENEWING      4
#define STATE_REBINDING     5
#define STATE_REBOOTING     6

/* events from WaitEvent, and results */

#define EV_TIMEOUT          0
#define EV_REPLY            1
#define EV_LINK             2

#define RES_FAIL            0
#define RES_OK              1
#define RES_LINK            2

/* layout of class_data & driver_data in net.inc */

#define DRIVER_CLASS        8
#define CLASS_ID            0
#define CLASS_ADDR_LEN      1

#define UserGate_get_thread     0x3e 0x67 0x9a 30 0 0 0 3 0
#define UserGate_get_ip_address 0x3e 0x67 0x9a 100 0 0 0 3 0
#define UserGate_get_gateway    0x3e 0x67 0x9a 88 1 0 0 3 0

struct TDhcpHeader
{
    unsigned char Op;
    unsigned char HwType;
    unsigned char HwLen;
    unsigned char Hops;
    long Xid;
    unsigned short Secs;
    unsigned short Flags;
    long ClientIp;
    long YourIp;
    long ServerIp;
    long RelayIp;
    unsigned char HwAddr[16];
    unsigned char ServerName[64];
    unsigned char FileName[128];
    long Magic;
};

struct TDhcpOption
{
    struct TDhcpOption *Next;
    unsigned char Code;
    __rdos_dhcp_option_callback *Callback;
};

/* shared with dhcp.asm */

extern long dhcp_server;
#pragma aux dhcp_server "*"

extern unsigned short dhcp_driver_sel;
#pragma aux dhcp_driver_sel "*"

extern volatile char dhcp_done;
#pragma aux dhcp_done "*"

/* our IP might belong to somebody else. Ping isn't answered, and the
   gateway is re-ARPed at next ACK */

extern volatile char dhcp_ip_lost;
#pragma aux dhcp_ip_lost "*"

/* dhcp.asm: returns TRUE if IP is used by another node */

extern int DhcpIsIpInUse(long ip);
#pragma aux DhcpIsIpInUse "*" parm [edx] value [eax] modify [eax]

/* dhcp.asm: returns TRUE if a node on the local network has this IP */

extern int DhcpIsIpLocal(long ip, int driver);
#pragma aux DhcpIsIpLocal "*" parm [edx] [eax] value [eax] modify [eax]

/* ip.asm */

extern void define_ip(long ip);
#pragma aux define_ip "*" parm [eax] modify []

extern void RebindGateway(void);
#pragma aux RebindGateway "*" modify []

extern unsigned short get_host_name(void);
#pragma aux get_host_name "*" value [ax] modify [eax]

/* dhcp.asm: these take the driver in EAX, since wcc386 ignores segment
   and byte registers in pragmas for functions that are not inline */

extern unsigned char *DhcpCreateUnboundIp(int driver, int size);
#pragma aux DhcpCreateUnboundIp "*" parm [eax] [ecx] value [es edi] modify []

extern void DhcpBroadcast(void);
#pragma aux DhcpBroadcast "*" modify []

/* options is an offset in our data segment. Returns selector 0 on failure */

extern unsigned char *CreateBroadcastIp(char protocol, char ttl, int size, int driver, int options);
#pragma aux CreateBroadcastIp = \
    OsGate_create_broadcast_ip \
    __parm [__al] [__ah] [__ecx] [__fs] [__esi] \
    __value [__es __edi] \
    __modify [__eax __ebx __ecx __edx __esi]

extern unsigned char *CreateIpHeader(char protocol, char ttl, int size, long dest_ip, int options);
#pragma aux CreateIpHeader = \
    OsGate_create_ip_header \
    __parm [__al] [__ah] [__ecx] [__edx] [__esi] \
    __value [__es __edi] \
    __modify [__eax __ebx __ecx __edx __esi]

/* d_address in driver_data (net.inc) */

extern unsigned char *GetDriverAddress(int driver);
#pragma aux GetDriverAddress = \
    "push ds" \
    "push fs" \
    "mov fs,eax" \
    "call fword ptr fs:[34h]" \
    "mov eax,ds" \
    "mov es,eax" \
    "pop fs" \
    "pop ds" \
    __parm [__eax] \
    __value [__es __esi] \
    __modify [__eax __ebx __ecx __edx __edi]

extern long GetIpAddress(void);
#pragma aux GetIpAddress = \
    UserGate_get_ip_address \
    __value [__edx]

extern long GetGateway(void);
#pragma aux GetGateway = \
    UserGate_get_gateway \
    __value [__edx]

extern unsigned short GetThread(void);
#pragma aux GetThread = \
    UserGate_get_thread \
    __value [__ax]

static char NoOptions = 0;

static struct TKernelSection Section;
static struct TDhcpOption *OptionList;

static int ThreadId;
static volatile int Waiting;            /* thread waits in WaitEvent */
static volatile int LinkUp;             /* link up seen */

/* received reply. Owned by the thread when MsgReady is set */

static volatile int State;
static volatile int MsgReady;
static int MsgSize;
static int MsgDriver;
static unsigned char Msg[MSG_SIZE];

/* message to send */

static int OutType;
static int OutDriver;                   /* 0 = all drivers */
static int OutCount;                    /* number of drivers sent to */
static unsigned char Out[OUT_SIZE];

static long Xid;
static unsigned short Secs;             /* network byte order */

static long WantedIp;                   /* address to suggest */
static int Suggest;                     /* add WantedIp to DHCPDISCOVER */
static long ProbeIp;                    /* DhcpSendToDriver checks if this is local instead of sending */
static int ProbeFound;

static int RejectCount;                 /* unreachable gateways, protected by Section */
static long RejectArr[MAX_REJECT];
static int AcceptAny;                   /* accept unreachable gateways */

static long OfferIp;
static long OfferServer;
static int OfferDriver;

static long BoundIp;
static int Infinite;
static long long T1;
static long long T2;
static long long Expire;

static long long DoneTime;

/*##########################################################################
#
#   Name       : Now
#
#   Purpose....: Get system time
#
##########################################################################*/
static long long Now()
{
    return RdosGetLongSysTime();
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
#   Name       : Swap32
#
#   Purpose....: Convert between network and host byte order
#
##########################################################################*/
static unsigned long Swap32(unsigned long val)
{
    return (val >> 24) | ((val >> 8) & 0xFF00) | ((val << 8) & 0xFF0000) | (val << 24);
}

/*##########################################################################
#
#   Name       : Put16
#
#   Purpose....: Write 16-bit value in network byte order
#
##########################################################################*/
static void Put16(unsigned char *p, int val)
{
    p[0] = (unsigned char)(val >> 8);
    p[1] = (unsigned char)val;
}

/*##########################################################################
#
#   Name       : ScanOptions
#
#   Purpose....: Find option in option field
#
#   Returns....: Option data, 0 if not found
#
##########################################################################*/
static const unsigned char *ScanOptions(const unsigned char *data, int size, int code, int *len)
{
    int pos = 0;
    int optlen;

    while (pos < size)
    {
        if (data[pos] == OPT_END)
            return 0;

        if (data[pos] == OPT_PAD)
        {
            pos++;
            continue;
        }

        if (pos + 2 > size)
            return 0;

        optlen = data[pos + 1];
        if (pos + 2 + optlen > size)
            return 0;

        if (data[pos] == code)
        {
            *len = optlen;
            return data + pos + 2;
        }

        pos += 2 + optlen;
    }
    return 0;
}

/*##########################################################################
#
#   Name       : FindOption
#
#   Purpose....: Find option in message, with at least minlen bytes of
#                data. Handles option overload (RFC 2132, 9.3)
#
#   Returns....: Option data, 0 if not found
#
##########################################################################*/
static const unsigned char *FindOption(const unsigned char *msg, int size, int code, int minlen, int *len)
{
    const struct TDhcpHeader *hdr = (const struct TDhcpHeader *)msg;
    const unsigned char *data;
    const unsigned char *opt;
    int overload = 0;

    msg += sizeof(struct TDhcpHeader);
    size -= sizeof(struct TDhcpHeader);

    data = ScanOptions(msg, size, code, len);

    if (!data)
    {
        opt = ScanOptions(msg, size, OPT_OVERLOAD, len);
        if (opt && *len == 1)
            overload = *opt;

        if (overload & 1)
            data = ScanOptions(hdr->FileName, sizeof(hdr->FileName), code, len);

        if (!data && (overload & 2))
            data = ScanOptions(hdr->ServerName, sizeof(hdr->ServerName), code, len);
    }

    if (data && *len < minlen)
        return 0;

    return data;
}

/*##########################################################################
#
#   Name       : GetLongOption
#
#   Purpose....: Get 32-bit option, unconverted
#
#   Returns....: 0 if not found
#
##########################################################################*/
static long GetLongOption(const unsigned char *msg, int size, int code)
{
    const unsigned char *data;
    long val;
    int len;

    data = FindOption(msg, size, code, 4, &len);
    if (!data)
        return 0;

    memcpy(&val, data, 4);
    return val;
}

/*##########################################################################
#
#   Name       : GetMsgType
#
#   Purpose....: Get DHCP message type
#
#   Returns....: 0 if not found
#
##########################################################################*/
static int GetMsgType(const unsigned char *msg, int size)
{
    const unsigned char *data;
    int len;

    data = FindOption(msg, size, OPT_MSG_TYPE, 1, &len);
    if (!data)
        return 0;

    return *data;
}

/*##########################################################################
#
#   Name       : GetClass
#
#   Purpose....: Get class data of driver
#
##########################################################################*/
static const unsigned char *GetClass(int driver)
{
    const unsigned short *sel;

    sel = (const unsigned short *)RdosSelectorOffsetToPointer(driver, DRIVER_CLASS);
    return (const unsigned char *)RdosSelectorOffsetToPointer(*sel, 0);
}

/*##########################################################################
#
#   Name       : PutLongOption
#
#   Purpose....: Add 32-bit option (network byte order)
#
#   Returns....: New position
#
##########################################################################*/
static int PutLongOption(int pos, int code, long val)
{
    Out[pos] = (unsigned char)code;
    Out[pos + 1] = 4;
    memcpy(Out + pos + 2, &val, 4);
    return pos + 6;
}

/*##########################################################################
#
#   Name       : PutParam
#
#   Purpose....: Add parameter request list
#
#   Returns....: New position
#
##########################################################################*/
static int PutParam(int pos)
{
    struct TDhcpOption *opt;
    int count = 3;

    Out[pos] = OPT_PARAM;
    Out[pos + 2] = OPT_LEASE;
    Out[pos + 3] = OPT_T1;
    Out[pos + 4] = OPT_T2;

    for (opt = OptionList; opt && count < MAX_PARAM; opt = opt->Next)
    {
        Out[pos + 2 + count] = opt->Code;
        count++;
    }

    Out[pos + 1] = (unsigned char)count;
    return pos + 2 + count;
}

/*##########################################################################
#
#   Name       : PutHostName
#
#   Purpose....: Add host name
#
#   Returns....: New position
#
##########################################################################*/
static int PutHostName(int pos)
{
    const char *name;
    int len = 0;

    name = (const char *)RdosSelectorOffsetToPointer(get_host_name(), 0);

    while (len < MAX_HOST_NAME && name[len])
    {
        Out[pos + 2 + len] = name[len];
        len++;
    }

    if (len == 0)
        return pos;

    Out[pos] = OPT_HOST_NAME;
    Out[pos + 1] = (unsigned char)len;
    return pos + 2 + len;
}

/*##########################################################################
#
#   Name       : BuildMsg
#
#   Purpose....: Build message of type OutType in Out, according to
#                table 4 & 5 in RFC 2131
#
#   Returns....: Size of message
#
##########################################################################*/
static int BuildMsg(int driver)
{
    struct TDhcpHeader *hdr = (struct TDhcpHeader *)Out;
    const unsigned char *cls = GetClass(driver);
    const unsigned char *addr = GetDriverAddress(driver);
    int addrlen = cls[CLASS_ADDR_LEN];
    int pos;

    if (addrlen > (int)sizeof(hdr->HwAddr))
        addrlen = sizeof(hdr->HwAddr);

    memset(Out, 0, OUT_SIZE);

    hdr->Op = 1;
    hdr->HwType = cls[CLASS_ID];
    hdr->HwLen = (unsigned char)addrlen;
    hdr->Xid = Xid;
    hdr->Secs = Secs;
    hdr->Magic = DHCP_MAGIC;
    memcpy(hdr->HwAddr, addr, addrlen);

    if (State == STATE_RENEWING || State == STATE_REBINDING)
        hdr->ClientIp = BoundIp;
    else if (OutType != DHCP_DECLINE)
        hdr->Flags = FLAG_BROADCAST;

    pos = sizeof(struct TDhcpHeader);

    Out[pos] = OPT_MSG_TYPE;
    Out[pos + 1] = 1;
    Out[pos + 2] = (unsigned char)OutType;
    pos += 3;

    /* This should start with the hardware type (RFC 2132, 9.14), but
       adding it would make servers see us as another client */

    Out[pos] = OPT_CLIENT_ID;
    Out[pos + 1] = (unsigned char)addrlen;
    memcpy(Out + pos + 2, addr, addrlen);
    pos += 2 + addrlen;

    if (OutType == DHCP_DECLINE)
    {
        pos = PutLongOption(pos, OPT_REQ_IP, OfferIp);
        pos = PutLongOption(pos, OPT_SERVER, OfferServer);
    }
    else
    {
        pos = PutParam(pos);
        pos = PutLongOption(pos, OPT_LEASE, Swap32(DEFAULT_LEASE));

        switch (State)
        {
            case STATE_SELECTING:
                if (WantedIp && Suggest)
                    pos = PutLongOption(pos, OPT_REQ_IP, WantedIp);
                break;

            case STATE_REQUESTING:
                pos = PutLongOption(pos, OPT_REQ_IP, OfferIp);
                pos = PutLongOption(pos, OPT_SERVER, OfferServer);
                break;

            case STATE_REBOOTING:
                pos = PutLongOption(pos, OPT_REQ_IP, BoundIp);
                break;
        }

        pos = PutHostName(pos);
    }

    Out[pos] = OPT_END;
    pos++;

    if (pos < MIN_MSG_SIZE)
        pos = MIN_MSG_SIZE;

    return pos;
}

/*##########################################################################
#
#   Name       : FillUdp
#
#   Purpose....: Fill in UDP datagram with contents of Out. The IP header
#                is just before data
#
##########################################################################*/
static void FillUdp(unsigned char *data, int size)
{
    unsigned long sum;
    int len = size + UDP_HEADER_SIZE;
    int i;

    Put16(data, DHCP_CLIENT_PORT);
    Put16(data + 2, DHCP_SERVER_PORT);
    Put16(data + 4, len);
    Put16(data + 6, 0);
    memcpy(data + UDP_HEADER_SIZE, Out, size);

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

    Put16(data + 6, (int)sum);
}

/*##########################################################################
#
#   Name       : DhcpSendToDriver
#
#   Purpose....: Broadcast message on driver. Called for each driver by
#                DhcpBroadcast in dhcp.asm. The source IP is 0 unless we
#                have a valid lease
#
#   In params..: EAX        Driver
#
##########################################################################*/
#pragma aux DhcpSendToDriver "*" rdosdev parm routine [eax] modify exact []
void __far DhcpSendToDriver(int driver)
{
    unsigned char *data;
    int size;

    driver &= 0xFFFF;

    if (ProbeIp)
    {
        if (!ProbeFound)
            ProbeFound = DhcpIsIpLocal(ProbeIp, driver);
        return;
    }

    if (OutDriver && OutDriver != driver)
        return;

    size = BuildMsg(driver);

    if (State == STATE_REBINDING)
        data = CreateBroadcastIp(UDP_PROTOCOL, IP_TTL, size + UDP_HEADER_SIZE, driver, RdosPointerToOffset(&NoOptions));
    else
        data = DhcpCreateUnboundIp(driver, size + UDP_HEADER_SIZE);

    if (RdosPointerToSelector(data) == 0)
        return;

    FillUdp(data, size);
    RdosSendBroadcastIp((char *)data, driver);
    OutCount++;
}

/*##########################################################################
#
#   Name       : Broadcast
#
#   Purpose....: Broadcast message on one driver, or on all (0)
#
#   Returns....: Number of drivers sent to
#
##########################################################################*/
static int Broadcast(int type, int driver)
{
    OutType = type;
    OutDriver = driver;
    OutCount = 0;
    DhcpBroadcast();
    return OutCount;
}

/*##########################################################################
#
#   Name       : IsWantedLocal
#
#   Purpose....: Check if our current gateway, which WantedIp belongs to, is
#                on a network that we are connected to
#
##########################################################################*/
static int IsWantedLocal()
{
    ProbeFound = 0;
    ProbeIp = GetGateway();

    if (ProbeIp == 0)
        return 1;

    DhcpBroadcast();
    ProbeIp = 0;
    return ProbeFound;
}

/*##########################################################################
#
#   Name       : SendToServer
#
#   Purpose....: Send DHCPREQUEST with unicast to the server
#
##########################################################################*/
static void SendToServer()
{
    unsigned char *data;
    int size;

    OutType = DHCP_REQUEST;
    size = BuildMsg(dhcp_driver_sel);

    data = CreateIpHeader(UDP_PROTOCOL, IP_TTL, size + UDP_HEADER_SIZE, dhcp_server, RdosPointerToOffset(&NoOptions));
    if (RdosPointerToSelector(data) == 0)
        return;

    FillUdp(data, size);
    RdosSendIp((char *)data);
}

/*##########################################################################
#
#   Name       : SetState
#
#   Purpose....: Set state, and discard any received reply
#
##########################################################################*/
static void SetState(int state)
{
    Lock();
    State = state;
    MsgReady = 0;
    Unlock();
}

/*##########################################################################
#
#   Name       : ClearRejected
#
#   Purpose....: Forget unreachable gateways. Section must be owned
#
##########################################################################*/
static void ClearRejected()
{
    RejectCount = 0;
    AcceptAny = 0;
}

/*##########################################################################
#
#   Name       : IsRejected
#
#   Purpose....: Check if gateway is known to be unreachable
#
##########################################################################*/
static int IsRejected(long gateway)
{
    int i;

    for (i = 0; i < RejectCount; i++)
        if (RejectArr[i] == gateway)
            return 1;

    return 0;
}

/*##########################################################################
#
#   Name       : IsGatewayLocal
#
#   Purpose....: Check if the gateway in Msg is on the network that the
#                message was received from
#
##########################################################################*/
static int IsGatewayLocal()
{
    long gateway = GetLongOption(Msg, MsgSize, OPT_GATEWAY);

    if (gateway == 0)
        return 1;

    return DhcpIsIpLocal(gateway, MsgDriver);
}

/*##########################################################################
#
#   Name       : WaitEvent
#
#   Purpose....: Wait for reply, link up or until time. IP is allowed to
#                start without DHCP at DoneTime
#
#   Returns....: EV_xxx
#
##########################################################################*/
static int WaitEvent(long long until)
{
    long long now;
    long long t;
    int ev = -1;

    for (;;)
    {
        now = Now();
        t = until;

        if (!dhcp_done)
        {
            if (now >= DoneTime)
                dhcp_done = 1;
            else if (DoneTime < t)
                t = DoneTime;
        }

        Lock();

        if (LinkUp)
        {
            /* might be another network */

            LinkUp = 0;
            ClearRejected();
            ev = EV_LINK;
        }
        else if (MsgReady)
            ev = EV_REPLY;
        else if (now >= until)
            ev = EV_TIMEOUT;

        Waiting = (ev < 0);
        Unlock();

        if (ev >= 0)
        {
            RdosClearSignal();
            return ev;
        }

        RdosWaitForSignalWithTimeout((long)(t >> 32), (long)t);
    }
}

/*##########################################################################
#
#   Name       : Pause
#
#   Purpose....: Wait some seconds, ignoring replies. Ends at link up
#
##########################################################################*/
static void Pause(int seconds)
{
    SetState(STATE_IDLE);
    WaitEvent(Now() + SEC(seconds));
}

/*##########################################################################
#
#   Name       : RandomDelay
#
#   Purpose....: Randomize delay with +/- 1 second (4.1)
#
##########################################################################*/
static long long RandomDelay(int seconds)
{
    unsigned long r = (unsigned long)Now();

    r = (r * 1103515245 + 12345) >> 11;
    return SEC(seconds - 1) + r % (2 * TICKS_PER_SEC);
}

/*##########################################################################
#
#   Name       : SetSecs
#
#   Purpose....: Set secs field from time when transaction started
#
##########################################################################*/
static void SetSecs(long long start)
{
    long long val = (Now() - start) / TICKS_PER_SEC;

    if (val > 0xFFFF)
        val = 0xFFFF;

    Put16((unsigned char *)&Secs, (int)val);
}

/*##########################################################################
#
#   Name       : Bind
#
#   Purpose....: Handle DHCPACK in Msg. Our IP is defined last, after
#                all options
#
#   In params..: Time when request was sent
#
##########################################################################*/
static void Bind(long long start)
{
    const struct TDhcpHeader *hdr = (const struct TDhcpHeader *)Msg;
    struct TDhcpOption *opt;
    const unsigned char *data;
    unsigned long lease;
    unsigned long t1;
    unsigned long t2;
    long server;
    int minlen;
    int len;

    lease = Swap32(GetLongOption(Msg, MsgSize, OPT_LEASE));
    if (lease == 0)
        lease = DEFAULT_LEASE;
    if (lease < MIN_LEASE)
        lease = MIN_LEASE;

    t1 = Swap32(GetLongOption(Msg, MsgSize, OPT_T1));
    t2 = Swap32(GetLongOption(Msg, MsgSize, OPT_T2));

    if (t2 == 0 || t2 >= lease)
        t2 = lease - lease / 8;

    if (t1 == 0 || t1 >= t2)
        t1 = lease / 2;

    if (t1 >= t2)
        t1 = t2 / 2;

    Infinite = (lease == INFINITE_LEASE);
    T1 = start + SEC(t1);
    T2 = start + SEC(t2);
    Expire = start + SEC(lease);

    for (opt = OptionList; opt; opt = opt->Next)
    {
        /* callbacks for netmask, gateway and NTP don't check size */

        minlen = 1;
        if (opt->Code == 1 || opt->Code == 3 || opt->Code == 42)
            minlen = 4;

        data = FindOption(Msg, MsgSize, opt->Code, minlen, &len);
        if (data)
            (*opt->Callback)(len, (char *)data);
    }

    server = GetLongOption(Msg, MsgSize, OPT_SERVER);
    if (server)
        dhcp_server = server;
    else if (State == STATE_REQUESTING)
        dhcp_server = OfferServer;

    BoundIp = hdr->YourIp;
    WantedIp = BoundIp;
    dhcp_driver_sel = (unsigned short)MsgDriver;

    define_ip(BoundIp);
    dhcp_done = 1;

    if (dhcp_ip_lost)
    {
        RebindGateway();
        dhcp_ip_lost = 0;
    }
}

/*##########################################################################
#
#   Name       : Request
#
#   Purpose....: Request offered address
#
#   Returns....: TRUE if we got a lease
#
##########################################################################*/
static int Request()
{
    long long start;
    long ip;
    int delay = FIRST_DELAY;
    int i;

    for (i = 0; i < REQUEST_TRIES; i++)
    {
        SetState(STATE_REQUESTING);
        start = Now();
        Broadcast(DHCP_REQUEST, OfferDriver);

        switch (WaitEvent(start + RandomDelay(delay)))
        {
            case EV_REPLY:
                if (GetMsgType(Msg, MsgSize) != DHCP_ACK)
                {
                    dhcp_ip_lost = 1;
                    Pause(1);
                    return 0;
                }

                ip = ((const struct TDhcpHeader *)Msg)->YourIp;
                if (DhcpIsIpInUse(ip))
                {
                    OfferIp = ip;
                    Broadcast(DHCP_DECLINE, OfferDriver);
                    if (WantedIp == ip)
                    {
                        WantedIp = 0;
                        dhcp_ip_lost = 1;
                    }
                    Pause(DECLINE_DELAY);
                    return 0;
                }

                Bind(start);
                return 1;

            case EV_LINK:
                return 0;
        }
        delay *= 2;
    }
    return 0;
}

/*##########################################################################
#
#   Name       : RejectOffer
#
#   Purpose....: Ignore offers with the gateway in Msg
#
##########################################################################*/
static void RejectOffer()
{
    long gateway = GetLongOption(Msg, MsgSize, OPT_GATEWAY);

    Lock();

    if (RejectCount < MAX_REJECT)
    {
        RejectArr[RejectCount] = gateway;
        RejectCount++;
    }
    else
    {
        ClearRejected();
        AcceptAny = 1;
    }

    Unlock();
}

/*##########################################################################
#
#   Name       : Acquire
#
#   Purpose....: Get a new lease. Doesn't return until we have one
#
##########################################################################*/
static void Acquire()
{
    long long start = Now();
    int delay = FIRST_DELAY;
    int tries = 0;
    int silent = 0;                     /* unanswered DHCPDISCOVER */
    int local = 0;
    int sent;

    /* The address is kept until we get a new one */

    dhcp_server = 0;
    dhcp_driver_sel = 0;
    Xid++;

    Lock();
    ClearRejected();
    Unlock();

    for (;;)
    {
        /* checked again if there are no offers, since the network might not be ready */

        if (WantedIp && !local && !RejectCount && !AcceptAny)
            local = IsWantedLocal();

        Suggest = local && (silent & 1) == 0;

        SetState(STATE_SELECTING);
        SetSecs(start);
        sent = Broadcast(DHCP_DISCOVER, 0);

        switch (WaitEvent(Now() + (sent ? RandomDelay(delay) : SEC(1))))
        {
            case EV_REPLY:
                silent = 0;

                if (!AcceptAny && !IsGatewayLocal())
                {
                    /* keep Xid, since other servers might be slower */

                    RejectOffer();
                    delay = FIRST_DELAY;
                    tries = 0;
                    break;
                }

                OfferIp = ((const struct TDhcpHeader *)Msg)->YourIp;
                OfferServer = GetLongOption(Msg, MsgSize, OPT_SERVER);
                OfferDriver = MsgDriver;

                if (Request())
                    return;

                Xid++;
                start = Now();
                delay = FIRST_DELAY;
                break;

            case EV_LINK:
                Xid++;
                delay = FIRST_DELAY;
                tries = 0;
                silent = 0;
                local = 0;
                break;

            default:
                if (sent)
                    silent++;

                if (RejectCount)
                {
                    tries++;
                    if (tries == REJECT_TRIES)
                    {
                        /* no better offers */

                        Lock();
                        ClearRejected();
                        AcceptAny = 1;
                        Unlock();
                    }
                }
                else if (sent && delay < MAX_DELAY)
                    delay *= 2;
                break;
        }
    }
}

/*##########################################################################
#
#   Name       : Verify
#
#   Purpose....: Check if our address is still valid after link up, since
#                we might have been moved to another network (3.2)
#
#   Returns....: TRUE if it is
#
##########################################################################*/
static int Verify()
{
    long long start = Now();
    long long sent;
    int i;

    Xid++;

    for (i = 0; i < REBOOT_TRIES; i++)
    {
        SetState(STATE_REBOOTING);
        SetSecs(start);
        sent = Now();
        Broadcast(DHCP_REQUEST, dhcp_driver_sel);

        if (WaitEvent(sent + SEC(REBOOT_DELAY)) == EV_REPLY)
        {
            if (GetMsgType(Msg, MsgSize) != DHCP_ACK)
                return 0;

            /* the old server might still be reachable */

            if (!IsGatewayLocal())
                return 0;

            Bind(sent);
            return 1;
        }
    }
    return 0;
}

/*##########################################################################
#
#   Name       : Renew
#
#   Purpose....: Extend lease. Asks our server until T2, and then any
#                server until the lease expires (4.4.5)
#
#   Returns....: RES_xxx
#
##########################################################################*/
static int Renew()
{
    long long start = Now();
    long long now;
    long long limit;
    long long wait;

    Xid++;

    for (;;)
    {
        now = Now();
        if (now >= Expire)
            return RES_FAIL;

        SetSecs(start);

        if (now < T2)
        {
            limit = T2;
            SetState(STATE_RENEWING);
            SendToServer();
        }
        else
        {
            limit = Expire;
            SetState(STATE_REBINDING);
            Broadcast(DHCP_REQUEST, dhcp_driver_sel);
        }

        wait = (limit - now) / 2;
        if (wait < SEC(RENEW_DELAY))
            wait = SEC(RENEW_DELAY);
        if (wait > limit - now)
            wait = limit - now;

        switch (WaitEvent(now + wait))
        {
            case EV_REPLY:
                if (GetMsgType(Msg, MsgSize) != DHCP_ACK)
                    return RES_FAIL;

                Bind(now);
                return RES_OK;

            case EV_LINK:
                return RES_LINK;
        }
    }
}

/*##########################################################################
#
#   Name       : Maintain
#
#   Purpose....: Keep lease. Returns when the lease is lost
#
##########################################################################*/
static void Maintain()
{
    int link;

    for (;;)
    {
        SetState(STATE_BOUND);

        if (Infinite)
            link = (WaitEvent(Now() + SEC(DEFAULT_LEASE)) == EV_LINK);
        else
        {
            link = (WaitEvent(T1) == EV_LINK);

            if (!link)
            {
                switch (Renew())
                {
                    case RES_FAIL:
                        return;

                    case RES_LINK:
                        link = 1;
                        break;
                }
            }
        }

        if (link && !Verify())
            return;
    }
}

/*##########################################################################
#
#   Name       : DhcpClientThread
#
#   Purpose....: Client part of DHCP thread. Called from dhcp.asm when
#                DHCP is enabled. Never returns
#
##########################################################################*/
#pragma aux DhcpClientThread "*" rdosdev modify exact []
void __far DhcpClientThread()
{
    WantedIp = GetIpAddress();
    Xid = (long)Now();
    DoneTime = Now() + SEC(DONE_TIMEOUT);
    LinkUp = 0;
    ThreadId = GetThread();

    for (;;)
    {
        Acquire();
        Maintain();
        dhcp_ip_lost = 1;
    }
}

/*##########################################################################
#
#   Name       : DhcpClientLinkUp
#
#   Purpose....: Notify link up. Called from dhcp.asm
#
##########################################################################*/
#pragma aux DhcpClientLinkUp "*" rdosdev modify exact []
void __far DhcpClientLinkUp()
{
    if (!ThreadId)
        return;

    Lock();

    LinkUp = 1;
    if (Waiting)
    {
        Waiting = 0;
        RdosSignal(ThreadId);
    }

    Unlock();
}

/*##########################################################################
#
#   Name       : IsWanted
#
#   Purpose....: Check if the current state waits for this reply
#
##########################################################################*/
static int IsWanted(const unsigned char *msg, int size)
{
    const struct TDhcpHeader *hdr = (const struct TDhcpHeader *)msg;
    int type = GetMsgType(msg, size);
    long server = GetLongOption(msg, size, OPT_SERVER);

    if (type != DHCP_NAK && hdr->YourIp == 0)
        return 0;

    switch (State)
    {
        case STATE_SELECTING:
            return type == DHCP_OFFER && server && !IsRejected(GetLongOption(msg, size, OPT_GATEWAY));

        case STATE_REQUESTING:
            if (server && server != OfferServer)
                return 0;
            return type == DHCP_ACK || type == DHCP_NAK;

        case STATE_RENEWING:
        case STATE_REBINDING:
        case STATE_REBOOTING:
            return type == DHCP_ACK || type == DHCP_NAK;
    }
    return 0;
}

/*##########################################################################
#
#   Name       : DhcpClientReceive
#
#   Purpose....: Receive BOOTREPLY that isn't for the relay. Called from
#                dhcp.asm. Replies to other clients are ignored
#
#   In params..: EAX        Driver
#                ECX        Size
#                ES:EDI     DHCP message
#
##########################################################################*/
#pragma aux DhcpClientReceive "*" rdosdev parm routine [eax] [ecx] [es edi] modify exact []
void __far DhcpClientReceive(int driver, int size, const unsigned char *msg)
{
    const struct TDhcpHeader *hdr = (const struct TDhcpHeader *)msg;
    const unsigned char *addr;
    int addrlen;
    int i;

    driver &= 0xFFFF;

    if (!ThreadId || size < (int)sizeof(struct TDhcpHeader) || size > MSG_SIZE)
        return;

    if (hdr->Xid != Xid || hdr->Magic != DHCP_MAGIC)
        return;

    addrlen = GetClass(driver)[CLASS_ADDR_LEN];
    if (addrlen > (int)sizeof(hdr->HwAddr))
        addrlen = sizeof(hdr->HwAddr);

    if (hdr->HwLen != addrlen)
        return;

    addr = GetDriverAddress(driver);
    for (i = 0; i < addrlen; i++)
        if (addr[i] != hdr->HwAddr[i])
            return;

    Lock();

    if (!MsgReady && IsWanted(msg, size))
    {
        memcpy(Msg, msg, size);
        MsgSize = size;
        MsgDriver = driver;
        MsgReady = 1;

        if (Waiting)
        {
            Waiting = 0;
            RdosSignal(ThreadId);
        }
    }

    Unlock();
}

/*##########################################################################
#
#   Name       : ImplAddDhcpOption
#
#   Purpose....: Add option to ask for
#
#   In params..: AL         Option code
#                ES:EDI     Callback
#
##########################################################################*/
#pragma aux ImplAddDhcpOption "*" rdosdev parm routine [eax] [es edi] modify exact []
void __far ImplAddDhcpOption(int code, void *callback)
{
    struct TDhcpOption *opt;

    opt = (struct TDhcpOption *)RdosAllocateSmallGlobalMem(sizeof(struct TDhcpOption));
    opt->Code = (unsigned char)code;
    opt->Callback = (__rdos_dhcp_option_callback *)callback;
    opt->Next = OptionList;
    OptionList = opt;
}

/*##########################################################################
#
#   Name       : InitDhcpClient
#
#   Purpose....: Init DHCP client. Called from dhcp.asm
#
##########################################################################*/
#pragma aux InitDhcpClient "*" rdosdev modify exact []
void __far InitDhcpClient()
{
    RdosInitKernelSection(&Section);
    RdosRegisterOsGate(osgate_add_dhcp_option, (__rdos_gate_callback *)&ImplAddDhcpOption, "Add DHCP Option");
}
