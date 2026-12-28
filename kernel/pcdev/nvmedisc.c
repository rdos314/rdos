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
# nvmedisc.c
# NVMe disc driver for the legacy file system
#
# Each controller has a thread that starts it and then handles
# completions. Each namespace is a disc, and has a thread that takes
# requests from the disc cache (drive.asm) and submits them.
#
# The buffers in the disc cache are single sectors that can be anywhere
# in memory, so a request is split into several commands when the
# buffers cannot be described with PRPs.
#
# WaitForDiscRequest returns at once as long as there are requests that
# are not completed, even if all of them are submitted. The disc thread
# must then wait for a completion, or it would loop and use all CPU time.
#
# The file systems cannot handle bad sectors. If a command still fails
# after the retries, this is signalled with int 3, just like in the ahci
# and ide drivers, so the disc will be replaced.
#
# If the drive has a volatile write cache, it is flushed when all writes
# of a disc are done, and regularly if there always are more writes.
#
# Disc sequences have no special handling. Their sectors are written like
# all others.
#
########################################################################*/

#include <string.h>

#include "rdos.h"
#include "rdosdev.h"
#include "nvmehw.h"

#ifndef FALSE
#define FALSE   0
#define TRUE    1
#endif

#define PCI_CLASS_STORAGE   1
#define PCI_SUBCLASS_NVM    8
#define PCI_PROT_NVME       2
#define PCI_REG_PROT        9

#define READ_AHEAD          0x10000
#define POLL_INTERVAL       100         /* ms */
#define TICKS_PER_MS        1193

#define MAX_RETRIES         3
#define RETRY_DELAY         10          /* ms */
#define FLUSH_INTERVAL      1000        /* ms */
#define BUSY_INTERVAL       10          /* ms */

/* disc handle, must be the same as discbuf_handle in drive.inc */

#define STATE_USED          0x5A
#define STATE_BAD           0xAA
#define STATE_EMPTY         0xCF
#define STATE_DIRTY         0x9B
#define STATE_SEQ           0x7B

#pragma pack( __push, 1 )

struct TDiscHandle
{
    long Next;
    long Prev;
    unsigned long Unit;
    unsigned short Sector;
    unsigned short Wait;
    unsigned short Thread;
    unsigned char LockCount;
    unsigned char State;
    unsigned char Usage;
    unsigned char Flags;
    unsigned short BufSel;
    unsigned long Time;
    long Data;
};

#pragma pack( __pop )

struct TNvmeDisc
{
    struct TNvme *Nvme;
    struct TNvmeNs *Ns;
    int DiscSel;
    int DiscNr;
    int SectorsPerUnit;
    volatile unsigned short Thread;

    volatile int WritesStarted;         /* write commands, only changed by disc thread */
    int WritesDone;                     /* the rest is only used by controller thread */
    int WritesFlushed;
    int Flushing;
    long long FlushTime;

    long Handle[NVME_MAX_SECTORS];
};

/* nvme.asm */

extern void InitNvme(void);
#pragma aux InitNvme "*" modify [eax ebx ecx edx esi edi]

extern void NvmeStartCtrlThread(int nvme_sel);
#pragma aux NvmeStartCtrlThread "*" parm [ebx] modify []

extern void NvmeStartDiscThread(int disc_sel);
#pragma aux NvmeStartDiscThread "*" parm [ebx] modify []

/*##########################################################################
#
#   Name       : WaitPoll
#
#   Purpose....: Wait for a signal, but at most for some milliseconds
#
##########################################################################*/
static void WaitPoll(int ms)
{
    long long wait = RdosGetLongSysTime() + (long long)ms * TICKS_PER_MS;

    RdosWaitForSignalWithTimeout((long)(wait >> 32), (long)wait);
}

/*##########################################################################
#
#   Name       : GetHandle
#
#   Purpose....: Get disc handle data
#
##########################################################################*/
static struct TDiscHandle *GetHandle(long handle)
{
    return (struct TDiscHandle *)RdosLinearToPointer(handle);
}

/*##########################################################################
#
#   Name       : Complete
#
#   Purpose....: Complete a request
#
##########################################################################*/
static void Complete(struct TNvmeDisc *disc, long handle, int ok)
{
    GetHandle(handle)->State = ok ? STATE_USED : STATE_BAD;
    RdosDiscRequestCompleted(disc->DiscSel, handle);
}

/*##########################################################################
#
#   Name       : CommandDone
#
#   Purpose....: Handle a completed command. Called from NvmePoll in the
#                controller thread. A failed command is submitted again
#
##########################################################################*/
static void CommandDone(struct TNvmeSlot *slot, int status)
{
    struct TNvme *nvme = slot->Nvme;
    struct TNvmeDisc *disc = (struct TNvmeDisc *)slot->Owner;
    int i;

    if (status)
    {
        if (slot->Retries < MAX_RETRIES)
        {
            slot->Retries++;
            RdosWaitMilli(RETRY_DELAY);
            NvmeSubmit(slot, disc->Ns, slot->Opcode);
            return;
        }

        /* disc error, slot->Lba & status has the details */

        Int3();
    }

    if (slot->Opcode == NVME_OP_WRITE)
        disc->WritesDone++;

    if (slot->Opcode == NVME_OP_FLUSH)
        disc->Flushing = FALSE;

    if (slot->UseBounce && slot->Opcode == NVME_OP_READ && status == 0)
        memcpy(RdosLinearToPointer(GetHandle(slot->Handle[0])->Data), slot->Bounce, NVME_SECTOR_SIZE);

    for (i = 0; i < slot->Count; i++)
        Complete(disc, slot->Handle[i], status == 0);

    NvmeFreeSlot(slot);

    /* disc threads wait for completions, and slots are shared by all discs */

    for (i = 0; i < nvme->NsCount; i++)
    {
        disc = (struct TNvmeDisc *)nvme->Ns[i].Owner;
        if (disc && disc->Thread)
            RdosSignal(disc->Thread);
    }
}

/*##########################################################################
#
#   Name       : FlushDiscs
#
#   Purpose....: Flush write cache of discs that need it. A flush covers all
#                writes that were completed before it was submitted
#
##########################################################################*/
static void FlushDiscs(struct TNvme *nvme)
{
    struct TNvmeDisc *disc;
    struct TNvmeSlot *slot;
    long long now = RdosGetLongSysTime();
    int i;

    if (!nvme->WriteCache)
        return;

    for (i = 0; i < nvme->NsCount; i++)
    {
        disc = (struct TNvmeDisc *)nvme->Ns[i].Owner;

        if (!disc || disc->Flushing || disc->WritesDone == disc->WritesFlushed)
            continue;

        if (disc->WritesDone != disc->WritesStarted)
            if (now - disc->FlushTime < (long long)FLUSH_INTERVAL * TICKS_PER_MS)
                continue;

        /* if there is no slot, it is done after the next completion */

        slot = NvmeAllocateSlot(nvme);
        if (!slot)
            return;

        slot->Owner = disc;
        disc->Flushing = TRUE;
        disc->WritesFlushed = disc->WritesDone;
        disc->FlushTime = now;
        NvmeSubmit(slot, disc->Ns, NVME_OP_FLUSH);
    }
}

/*##########################################################################
#
#   Name       : WaitForSlot
#
#   Purpose....: Allocate a slot, and wait for one if all are used
#
##########################################################################*/
static struct TNvmeSlot *WaitForSlot(struct TNvmeDisc *disc)
{
    struct TNvmeSlot *slot;

    slot = NvmeAllocateSlot(disc->Nvme);
    while (!slot)
    {
        WaitPoll(BUSY_INTERVAL);
        slot = NvmeAllocateSlot(disc->Nvme);
    }

    slot->Owner = disc;
    return slot;
}

/*##########################################################################
#
#   Name       : GetLba
#
#   Purpose....: Get sector number of a request
#
##########################################################################*/
static long long GetLba(struct TNvmeDisc *disc, long handle)
{
    struct TDiscHandle *data = GetHandle(handle);

    return (long long)data->Unit * disc->SectorsPerUnit + data->Sector;
}

/*##########################################################################
#
#   Name       : SubmitTransfer
#
#   Purpose....: Submit a read or write command
#
##########################################################################*/
static void SubmitTransfer(struct TNvmeDisc *disc, struct TNvmeSlot *slot, int opcode)
{
    if (opcode == NVME_OP_WRITE)
        disc->WritesStarted++;

    NvmeSubmit(slot, disc->Ns, opcode);
}

/*##########################################################################
#
#   Name       : TransferSectors
#
#   Purpose....: Read or write the sectors in disc->Handle, with as few
#                commands as possible
#
##########################################################################*/
static void TransferSectors(struct TNvmeDisc *disc, int count, int opcode)
{
    struct TNvmeSlot *slot = 0;
    long handle;
    long data;
    long long lba;
    int i;

    for (i = 0; i < count; i++)
    {
        handle = disc->Handle[i];
        data = GetHandle(handle)->Data;
        lba = GetLba(disc, handle);

        if (slot)
            if (slot->UseBounce || lba != slot->Lba + slot->Count || !NvmeAddBuffer(slot, data, NVME_SECTOR_SIZE))
            {
                SubmitTransfer(disc, slot, opcode);
                slot = 0;
            }

        if (!slot)
        {
            slot = WaitForSlot(disc);
            slot->Lba = lba;

            if (!NvmeAddBuffer(slot, data, NVME_SECTOR_SIZE))
            {
                /* not on a dword boundary */

                slot->UseBounce = TRUE;
                if (opcode == NVME_OP_WRITE)
                    memcpy(slot->Bounce, RdosLinearToPointer(data), NVME_SECTOR_SIZE);

                NvmeAddBuffer(slot, RdosPointerToOffset(slot->Bounce), NVME_SECTOR_SIZE);
            }
        }

        slot->Handle[slot->Count] = handle;
        slot->Count++;
    }

    if (slot)
        SubmitTransfer(disc, slot, opcode);
}

/*##########################################################################
#
#   Name       : HandleRequests
#
#   Purpose....: Submit all queued requests. Returns FALSE if there were none
#
##########################################################################*/
static int HandleRequests(struct TNvmeDisc *disc)
{
    int found = FALSE;
    long *arr;
    int count;
    int state;
    int i;

    while ((count = RdosGetDiscRequestArray(disc->DiscSel, NVME_MAX_SECTORS, &arr)) != 0)
    {
        found = TRUE;

        /* the array belongs to the cache, and might change when requests complete */

        for (i = 0; i < count; i++)
            disc->Handle[i] = arr[i];

        /* an array only has reads or only writes */

        state = GetHandle(disc->Handle[0])->State;

        if (state == STATE_EMPTY)
            TransferSectors(disc, count, NVME_OP_READ);
        else if (state == STATE_DIRTY || state == STATE_SEQ)
            TransferSectors(disc, count, NVME_OP_WRITE);
        else
        {
            /* should not happen. Never write something in an unknown state */

            Int3();
            for (i = 0; i < count; i++)
                Complete(disc, disc->Handle[i], FALSE);
        }
    }
    return found;
}

/*##########################################################################
#
#   Name       : NvmeDiscThread
#
#   Purpose....: Handle requests for a disc. Called from nvme.asm
#
##########################################################################*/
#pragma aux NvmeDiscThread "*" parm [eax]
void NvmeDiscThread(int sel)
{
    struct TNvmeDisc *disc = (struct TNvmeDisc *)RdosSelectorToPointer(sel);

    disc->Thread = (unsigned short)RdosGetThreadHandle();

    while (RdosWaitForDiscRequest(disc->DiscSel))
    {
        /* new requests don't signal the thread here, so the time must be short */

        if (!HandleRequests(disc))
            WaitPoll(BUSY_INTERVAL);
    }
}

/*##########################################################################
#
#   Name       : InstallDisc
#
#   Purpose....: Install a namespace as a disc
#
##########################################################################*/
static void InstallDisc(struct TNvme *nvme, struct TNvmeNs *ns)
{
    struct TNvmeDisc *disc;
    char *vendor;

    disc = (struct TNvmeDisc *)RdosAllocateSmallGlobalMem(sizeof(struct TNvmeDisc));
    memset(disc, 0, sizeof(struct TNvmeDisc));

    disc->Nvme = nvme;
    disc->Ns = ns;
    disc->DiscSel = RdosInstallStaticDisc(0, READ_AHEAD, &disc->DiscNr);
    if (!disc->DiscSel)
        return;

    disc->SectorsPerUnit = RdosSetDiscLbaParam(disc->DiscSel, NVME_SECTOR_SIZE, ns->Sectors);

    vendor = RdosGetDiscVendorInfoBuf(disc->DiscSel);
    strcpy(vendor, "NVMe:");
    strcat(vendor, nvme->Model);

    ns->Owner = disc;
    NvmeStartDiscThread(RdosPointerToSelector(disc));
}

/*##########################################################################
#
#   Name       : ServiceController
#
#   Purpose....: Handle completions, flush and timeouts
#
##########################################################################*/
static void ServiceController(struct TNvme *nvme)
{
    NvmePoll(nvme);
    FlushDiscs(nvme);
    NvmeCheck(nvme);
}

/*##########################################################################
#
#   Name       : NvmeCtrlThread
#
#   Purpose....: Start controller, install discs and handle completions.
#                Called from nvme.asm. Returns if the controller cannot
#                be used
#
##########################################################################*/
#pragma aux NvmeCtrlThread "*" parm [eax]
void NvmeCtrlThread(int sel)
{
    struct TNvme *nvme = (struct TNvme *)RdosSelectorToPointer(sel);
    int ok;
    int i;

    nvme->Done = CommandDone;
    nvme->Thread = (unsigned short)RdosGetThreadHandle();

    ok = NvmeStart(nvme);

    if (ok)
        for (i = 0; i < nvme->NsCount; i++)
            InstallDisc(nvme, &nvme->Ns[i]);
    else
        NvmeStop(nvme);

    /* the boot waits for this, so it must always be done */

    RdosEndDiscHandler();

    while (ok)
    {
        ServiceController(nvme);
        WaitPoll(POLL_INTERVAL);
    }
}

/*##########################################################################
#
#   Name       : NvmeInitPci
#
#   Purpose....: Find controllers. Called from nvme.asm
#
##########################################################################*/
#pragma aux NvmeInitPci "*"
void NvmeInitPci(void)
{
    struct TNvme *nvme;
    int handle = 0;

    while ((handle = RdosFindPciClass(handle, PCI_CLASS_STORAGE, PCI_SUBCLASS_NVM)) != 0)
    {
        if (RdosReadPciConfigByte(handle, PCI_REG_PROT) != PCI_PROT_NVME)
            continue;

        if (!RdosLockPci(handle, "NVMe"))
            continue;

        nvme = (struct TNvme *)RdosAllocateSmallGlobalMem(sizeof(struct TNvme));
        memset(nvme, 0, sizeof(struct TNvme));
        nvme->PciHandle = handle;
        nvme->Sel = RdosPointerToSelector(nvme);

        RdosBeginDiscHandler();
        NvmeStartCtrlThread(nvme->Sel);
    }

    RdosEndDiscHandler();
}

/*##########################################################################
#
#   Name       : main
#
#   Purpose....: Initialization
#
##########################################################################*/
int main()
{
    RdosBeginDiscHandler();
    InitNvme();
    return 0;
}
