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

#define READ_AHEAD          0x10000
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

    long Handle[NVME_MAX_SECTORS];
};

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
#                controller thread
#
##########################################################################*/
static void CommandDone(struct TNvmeSlot *slot, int ok)
{
    struct TNvme *nvme = slot->Nvme;
    struct TNvmeDisc *disc = (struct TNvmeDisc *)slot->Owner;
    int i;

    if (slot->UseBounce && slot->Opcode == NVME_OP_READ && ok)
        memcpy(RdosLinearToPointer(GetHandle(slot->Handle[0])->Data), slot->Bounce, NVME_SECTOR_SIZE);

    for (i = 0; i < slot->Count; i++)
        Complete(disc, slot->Handle[i], ok);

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
        NvmeWait(BUSY_INTERVAL);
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
                NvmeSubmit(slot, disc->Ns, opcode);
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
        NvmeSubmit(slot, disc->Ns, opcode);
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
#   Purpose....: Handle requests for a disc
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
            NvmeWait(BUSY_INTERVAL);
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
    NvmeStartThread(NvmeDiscThread, RdosPointerToSelector(disc), "NVMe Disc");
}

/*##########################################################################
#
#   Name       : NvmeCtrlThread
#
#   Purpose....: Start controller, install discs and handle completions.
#                Returns if the controller cannot be used
#
##########################################################################*/
#pragma aux NvmeCtrlThread "*" parm [eax]
void NvmeCtrlThread(int sel)
{
    struct TNvme *nvme = (struct TNvme *)RdosSelectorToPointer(sel);
    int ok;
    int i;

    nvme->Done = CommandDone;
    nvme->MaxSectorSize = NVME_SECTOR_SIZE;
    nvme->Thread = (unsigned short)RdosGetThreadHandle();

    ok = NvmeStart(nvme);

    if (ok)
        for (i = 0; i < nvme->NsCount; i++)
            InstallDisc(nvme, &nvme->Ns[i]);
    else
        NvmeStop(nvme);

    /* the boot waits for this, so it must always be done */

    RdosEndDiscHandler();

    if (ok)
        NvmeRun(nvme);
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

    while ((nvme = NvmeFindController(&handle)) != 0)
    {
        RdosBeginDiscHandler();
        NvmeStartThread(NvmeCtrlThread, nvme->Sel, "NVMe");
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
