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
# ipcache.c
# Cache of various IP parameters
#
# Entries and host names are allocated in one memory block (blk.asm).
# Entries have a fixed size and never move or get freed, so other
# drivers can keep the entry offset as a handle. Host names are
# separate allocations, which are swapped when a host is renamed.
# Names are only read while holding CacheSection.
#
########################################################################*/

#include <string.h>

#include "rdos.h"
#include "rdosdev.h"
#include "ipcache.h"

#define MAX_HOOKS           16

#define BLK_HEADER_SIZE     12
#define BLK_ALLOC_SIZE      16

#define INITIAL_RTO         (3 * 1193000)
#define MAX_RTO             (240 * 1193000)

struct THostEntry
{
    long Next;                      /* offset of next entry, 0 = last */
    long Name;                      /* offset of host name, 0 = none */
    long Addr;
    long Rtm;
    long Rtt;
    long Rto;
    struct TKernelSection Section;
                                    /* AllocateIpCacheMem data follows */
};

union TCachePair
{
    long long Both;
    long Part[2];
};

typedef void __far (TCacheHook)(struct THostEntry *entry);

#pragma aux TCacheHook "*" \
                    __parm [__es __ebx] \
                    __modify [__eax __ebx __ecx __edx __esi __edi __es __fs __gs]

/* block interface (blk.asm) */

extern int BlkCreate(int base_size, int reserved_size);
#pragma aux BlkCreate = \
    "push ds" \
    OsGate_create_blk \
    "mov eax,ds" \
    "pop ds" \
    __parm [__eax] [__esi] \
    __value [__eax] \
    __modify [__eax]

/* returns offset, or 0 on failure */

extern long BlkAllocate(int sel, int size);
#pragma aux BlkAllocate = \
    "push ds" \
    "mov ds,ebx" \
    OsGate_allocate_blk \
    "pop ds" \
    "jnc ba_ok" \
    "xor edx,edx" \
    "ba_ok: " \
    __parm [__ebx] [__ecx] \
    __value [__edx] \
    __modify [__edx]

extern void BlkFree(int sel, long offset, int size);
#pragma aux BlkFree = \
    "push ds" \
    "mov ds,ebx" \
    OsGate_free_blk \
    "pop ds" \
    __parm [__ebx] [__edx] [__ecx]

static int CacheSel;
static long CacheList;
static int EntrySize;
static int HookCount;
static TCacheHook *Hooks[MAX_HOOKS];
static struct TKernelSection CacheSection;

/*##########################################################################
#
#   Name       : AllocBlock
#
#   Purpose....: Allocate memory in cache block
#
#   Returns....: Offset, 0 on failure
#
##########################################################################*/
static long AllocBlock(int size)
{
    return BlkAllocate(CacheSel, size);
}

/*##########################################################################
#
#   Name       : Entry
#
#   Purpose....: Get pointer to entry
#
##########################################################################*/
static struct THostEntry *Entry(long offset)
{
    return (struct THostEntry *)RdosSelectorOffsetToPointer(CacheSel, offset);
}

/*##########################################################################
#
#   Name       : Text
#
#   Purpose....: Get pointer to host name
#
##########################################################################*/
static char *Text(long offset)
{
    return (char *)RdosSelectorOffsetToPointer(CacheSel, offset);
}

/*##########################################################################
#
#   Name       : NormChar
#
#   Purpose....: Normalize host name character
#
#   Returns....: Upper case character, 0 if not valid in host names
#
##########################################################################*/
static char NormChar(char ch)
{
    if (ch >= 'a' && ch <= 'z')
        return (char)(ch - 'a' + 'A');

    if (ch >= 'A' && ch <= 'Z')
        return ch;

    if (ch >= '0' && ch <= '9')
        return ch;

    if (ch == '-' || ch == '.')
        return ch;

    return 0;
}

/*##########################################################################
#
#   Name       : SameName
#
#   Purpose....: Compare host names, ignoring case
#
##########################################################################*/
static int SameName(const char *name, const char *cached)
{
    char ch;

    for (;;)
    {
        ch = *name++;
        if (!ch)
            return *cached == 0;

        ch = NormChar(ch);
        if (!ch || ch != NormChar(*cached))
            return 0;

        cached++;
    }
}

/*##########################################################################
#
#   Name       : CopyName
#
#   Purpose....: Copy name, including terminator if it fits
#
#   Returns....: Bytes copied
#
##########################################################################*/
static int CopyName(char *dst, int size, const char *src)
{
    int count = 0;
    char ch;

    while (count < size)
    {
        ch = src[count];
        dst[count++] = ch;
        if (!ch)
            break;
    }
    return count;
}

/*##########################################################################
#
#   Name       : FindByAddress
#
#   Purpose....: Find entry by IP address. Caller holds CacheSection
#
#   Returns....: Entry offset, 0 if not found
#
##########################################################################*/
static long FindByAddress(long ip)
{
    long offset = CacheList;

    while (offset)
    {
        if (Entry(offset)->Addr == ip)
            break;

        offset = Entry(offset)->Next;
    }
    return offset;
}

/*##########################################################################
#
#   Name       : FindByName
#
#   Purpose....: Find entry by host name. Caller holds CacheSection
#
#   Returns....: Entry offset, 0 if not found
#
##########################################################################*/
static long FindByName(const char *name)
{
    long offset = CacheList;
    long text;

    while (offset)
    {
        text = Entry(offset)->Name;

        if (text && SameName(name, Text(text)))
            break;

        offset = Entry(offset)->Next;
    }
    return offset;
}

/*##########################################################################
#
#   Name       : StoreName
#
#   Purpose....: Store host name in cache block
#
#   Returns....: Name offset, 0 on failure
#
##########################################################################*/
static long StoreName(const char *name, int len)
{
    long offset;
    char *text;

    offset = AllocBlock(len + 1);
    if (offset)
    {
        text = Text(offset);
        memcpy(text, name, len);
        text[len] = 0;
    }
    return offset;
}

/*##########################################################################
#
#   Name       : FreeName
#
#   Purpose....: Free host name in cache block
#
##########################################################################*/
static void FreeName(long offset)
{
    if (offset)
        BlkFree(CacheSel, offset, strlen(Text(offset)) + 1);
}

/*##########################################################################
#
#   Name       : SetName
#
#   Purpose....: Replace host name of entry
#
##########################################################################*/
static void SetName(long offset, long name)
{
    long old;

    RdosEnterKernelSection(&CacheSection);
    old = Entry(offset)->Name;
    Entry(offset)->Name = name;
    RdosLeaveKernelSection(&CacheSection);

    FreeName(old);
}

/*##########################################################################
#
#   Name       : CreateEntry
#
#   Purpose....: Create entry and run IP cache hooks on it
#
#   Returns....: Entry offset, 0 on failure
#
##########################################################################*/
static long CreateEntry(long ip, long name)
{
    struct THostEntry *entry;
    long offset;
    int i;

    offset = AllocBlock(EntrySize);
    if (!offset)
        return 0;

    entry = Entry(offset);
    memset(entry, 0, EntrySize);
    entry->Name = name;
    entry->Addr = ip;
    entry->Rto = INITIAL_RTO;
    RdosInitKernelSection(&entry->Section);

    for (i = 0; i < HookCount; i++)
        (*Hooks[i])(entry);

    return offset;
}

/*##########################################################################
#
#   Name       : InsertEntry
#
#   Purpose....: Insert new entry, unless another thread added the
#                same IP address meanwhile
#
#   Returns....: Offset of the entry in the cache
#
##########################################################################*/
static long InsertEntry(long offset)
{
    struct THostEntry *entry = Entry(offset);
    long found;

    RdosEnterKernelSection(&CacheSection);

    found = FindByAddress(entry->Addr);
    if (!found)
    {
        entry->Next = CacheList;
        CacheList = offset;
        found = offset;
    }

    RdosLeaveKernelSection(&CacheSection);

    return found;
}

/*##########################################################################
#
#   Name       : LookupEntry
#
#   Purpose....: Find entry by IP address, creating it if needed
#
#   Returns....: Entry offset, 0 on failure
#
##########################################################################*/
static long LookupEntry(long ip)
{
    long offset;
    long found;

    RdosEnterKernelSection(&CacheSection);
    offset = FindByAddress(ip);
    RdosLeaveKernelSection(&CacheSection);

    if (offset || !CacheSel)
        return offset;

    offset = CreateEntry(ip, 0);
    if (!offset)
        return 0;

    found = InsertEntry(offset);
    if (found != offset)
        BlkFree(CacheSel, offset, EntrySize);

    return found;
}

/*##########################################################################
#
#   Name       : GetHostNameSize
#
#   Purpose....: Get size of host name
#
#   Returns....: Length, 0 if empty or containing invalid characters
#
##########################################################################*/
int GetHostNameSize(const char *name)
{
    int len = 0;

    while (name[len])
    {
        if (!NormChar(name[len]))
            return 0;
        len++;
    }
    return len;
}

/*##########################################################################
#
#   Name       : CacheFindIpByName
#
#   Purpose....: Find IP address of cached host
#
#   Returns....: IP address, 0 if not cached
#
##########################################################################*/
long CacheFindIpByName(const char *name)
{
    long offset;
    long ip = 0;

    RdosEnterKernelSection(&CacheSection);

    offset = FindByName(name);
    if (offset)
        ip = Entry(offset)->Addr;

    RdosLeaveKernelSection(&CacheSection);

    return ip;
}

/*##########################################################################
#
#   Name       : CacheGetNameByIp
#
#   Purpose....: Copy name of cached host
#
#   Returns....: Bytes copied (including terminator if it fits),
#                -1 if not cached or no name is known
#
##########################################################################*/
int CacheGetNameByIp(long ip, char *buf, int size)
{
    long offset;
    long text;
    int len = -1;

    RdosEnterKernelSection(&CacheSection);

    offset = FindByAddress(ip);
    if (offset)
    {
        text = Entry(offset)->Name;
        if (text && *Text(text))
            len = CopyName(buf, size, Text(text));
    }

    RdosLeaveKernelSection(&CacheSection);

    return len;
}

/*##########################################################################
#
#   Name       : DefineHostByName
#
#   Purpose....: Define (or rename) host
#
##########################################################################*/
void DefineHostByName(long ip, const char *name)
{
    long text;
    long offset;
    long found;
    int len;

    len = GetHostNameSize(name);
    if (!len || !CacheSel)
        return;

    text = StoreName(name, len);
    if (!text)
        return;

    RdosEnterKernelSection(&CacheSection);
    offset = FindByAddress(ip);
    RdosLeaveKernelSection(&CacheSection);

    if (offset)
    {
        SetName(offset, text);
        return;
    }

    offset = CreateEntry(ip, text);
    if (!offset)
    {
        FreeName(text);
        return;
    }

    found = InsertEntry(offset);
    if (found != offset)
    {
        Entry(offset)->Name = 0;
        BlkFree(CacheSel, offset, EntrySize);
        SetName(found, text);
    }
}

/*##########################################################################
#
#   Name       : ImplHookIpCache
#
#   Purpose....: Hook IP cache gate. The callback is called with
#                ES:EBX = new entry
#
#   In params..: ES:EDI     Callback
#
##########################################################################*/
#pragma aux ImplHookIpCache "*" rdosdev parm routine [es edi] modify exact []
void __far ImplHookIpCache(TCacheHook *hook)
{
    if (HookCount < MAX_HOOKS)
        Hooks[HookCount++] = hook;
}

/*##########################################################################
#
#   Name       : ImplAllocateIpCacheMem
#
#   Purpose....: Allocate IP cache memory gate
#
#   In params..: AX         Size
#   Returns....: EBX        Offset within entry
#
##########################################################################*/
#pragma aux ImplAllocateIpCacheMem "*" rdosdev parm routine [eax] value [ebx] modify exact []
int __far ImplAllocateIpCacheMem(int size)
{
    int offset;

    offset = EntrySize;
    EntrySize += size & 0xFFFF;
    return offset;
}

/*##########################################################################
#
#   Name       : ImplLookupIpCache
#
#   Purpose....: Lookup IP cache gate. Creates the entry if needed
#
#   In params..: EDX        IP address
#   Returns....: AX         IP cache selector
#                EBX        Entry offset
#                CY on failure
#
##########################################################################*/
#pragma aux ImplLookupIpCache "*" rdosdev parm routine [edx] value [eax ebx] modify exact []
long long __far ImplLookupIpCache(long ip)
{
    union TCachePair res;

    /* low half is returned in EAX, high half in EBX */
    res.Part[0] = CacheSel;
    res.Part[1] = LookupEntry(ip);

    if (res.Part[1])
    {
        RdosSetSuccess();
        return res.Both;
    }

    RdosSetFailure();
    return res.Both;
}

/*##########################################################################
#
#   Name       : ImplGetHostTimeout
#
#   Purpose....: Get host timeout gate
#
#   In params..: EBX        Entry offset
#   Returns....: EAX        Timeout in system tics
#
##########################################################################*/
#pragma aux ImplGetHostTimeout "*" rdosdev parm routine [ebx] value [eax] modify exact []
long __far ImplGetHostTimeout(long offset)
{
    return Entry(offset)->Rto;
}

/*##########################################################################
#
#   Name       : ImplUpdateRoundTripTime
#
#   Purpose....: Update round trip time gate
#
#   In params..: EBX        Entry offset
#                EAX        Round trip time in system tics
#   Returns....: ECX        New timeout
#
##########################################################################*/
#pragma aux ImplUpdateRoundTripTime "*" rdosdev parm routine [ebx] [eax] value [ecx] modify exact []
long __far ImplUpdateRoundTripTime(long offset, long rtt)
{
    struct THostEntry *entry = Entry(offset);
    long err;
    long rto;

    RdosEnterKernelSection(&entry->Section);

    if (entry->Rtt == 0)
    {
        entry->Rtm = rtt << 1;
        entry->Rtt = rtt << 3;
    }
    else
    {
        err = rtt - (entry->Rtt >> 3);
        entry->Rtt += err;

        if (err < 0)
            err = -err;

        err -= entry->Rtm >> 2;
        entry->Rtm += err;
    }

    rto = (entry->Rtt >> 3) + entry->Rtm;
    rto += rto >> 2;

    if ((unsigned long)rto >= MAX_RTO)
        rto = MAX_RTO;

    entry->Rto = rto;

    RdosLeaveKernelSection(&entry->Section);

    return rto;
}

/*##########################################################################
#
#   Name       : InitCache
#
#   Purpose....: Init IP cache, driver init part. Called from ip.asm
#
##########################################################################*/
#pragma aux InitCache "*" rdosdev
void __far InitCache()
{
    CacheSel = 0;
    CacheList = 0;
    HookCount = 0;
    EntrySize = sizeof(struct THostEntry);
    RdosInitKernelSection(&CacheSection);

    RdosRegisterOsGate(osgate_hook_ip_cache, (__rdos_gate_callback *)&ImplHookIpCache, "Hook IP Cache");
    RdosRegisterOsGate(osgate_allocate_ip_cache_mem, (__rdos_gate_callback *)&ImplAllocateIpCacheMem, "Allocate IP Cache Memory");
    RdosRegisterOsGate(osgate_lookup_ip_cache, (__rdos_gate_callback *)&ImplLookupIpCache, "Lookup IP Cache");
    RdosRegisterOsGate(osgate_get_host_timeout, (__rdos_gate_callback *)&ImplGetHostTimeout, "Get Host Timeout");
    RdosRegisterOsGate(osgate_update_round_trip_time, (__rdos_gate_callback *)&ImplUpdateRoundTripTime, "Update Round Trip Time");
}

/*##########################################################################
#
#   Name       : InitTaskCache
#
#   Purpose....: Init IP cache, tasking part. Called from ip.asm
#
##########################################################################*/
#pragma aux InitTaskCache "*" rdosdev
void __far InitTaskCache()
{
    static const char LocalIp[4] = {127, 0, 0, 0};
    long ip;

    CacheSel = BlkCreate(BLK_ALLOC_SIZE, BLK_HEADER_SIZE) & 0xFFFF;

    memcpy(&ip, LocalIp, 4);
    DefineHostByName(ip, "LocalHost");
}
