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
# nvmevfsd.c
# NVMe disc driver for VFS
#
# Each controller has a thread that starts it and then handles
# completions. Each namespace is a VFS disc, and VFS creates a server
# thread for it. This thread calls the procedures in nvmevfs.asm.
#
# A VFS request is a list of physical sector addresses, and can be larger
# than what a single command can transfer. It is split into several
# commands, which the drive handles in parallel. The server thread then
# waits until all of them are done.
#
# VFS only has one request at a time per disc, so all writes are done
# after every request. The flush of the write cache is therefore delayed
# until there have been no writes for a while.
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

#define MAX_SECTOR_SIZE     NVME_PAGE_SIZE

#define SLOT_INTERVAL       10          /* ms */
#define DONE_INTERVAL       100         /* ms */
#define FLUSH_DELAY         50          /* ms */

/* VFS never has more than 512 pages in a request. It checks the maximum
   after it has added a page, and allocates a buffer with this many
   entries. The extra 8 are needed since the first page of a write can be
   partial, so the maximum could otherwise be passed */

#define MAX_REQ_SIZE        0x200000
#define EXTRA_REQ_SECTORS   8

#pragma pack( __push, 1 )

struct TNvmeVfsDisc
{
    /* nvmevfs.asm uses these */

    long long Sectors;
    unsigned short SectorSize;
    unsigned short MaxReq;
    volatile unsigned short Thread;     /* VFS server thread */
    char Vendor[41];

    char Name[16];
    struct TNvme *Nvme;
    struct TNvmeNs *Ns;

    volatile int Started;               /* only changed by server thread */
    volatile int Done;                  /* only changed by controller thread */
    volatile int NeedSlot;
    volatile int Failed;
};

#pragma pack( __pop )

/* nvmevfs.asm */

extern void NvmeStartVfs(int disc_sel, const char *name);
#pragma aux NvmeStartVfs "*" parm [ebx] [edx eax] modify []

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
    struct TNvmeVfsDisc *disc = (struct TNvmeVfsDisc *)slot->Owner;
    int opcode = slot->Opcode;
    int i;

    NvmeFreeSlot(slot);

    if (opcode != NVME_OP_FLUSH)
    {
        if (!ok)
            disc->Failed = TRUE;

        disc->Done++;
        if (disc->Done == disc->Started)
            RdosSignal(disc->Thread);
    }

    /* slots are shared by all discs */

    for (i = 0; i < nvme->NsCount; i++)
    {
        disc = (struct TNvmeVfsDisc *)nvme->Ns[i].Owner;
        if (disc && disc->NeedSlot)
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
static struct TNvmeSlot *WaitForSlot(struct TNvmeVfsDisc *disc)
{
    struct TNvmeSlot *slot;

    slot = NvmeAllocateSlot(disc->Nvme);
    if (!slot)
    {
        /* must be set before trying again, or the signal can be missed */

        disc->NeedSlot = TRUE;

        while ((slot = NvmeAllocateSlot(disc->Nvme)) == 0)
            NvmeWait(SLOT_INTERVAL);

        disc->NeedSlot = FALSE;
    }

    slot->Owner = disc;
    return slot;
}

/*##########################################################################
#
#   Name       : Submit
#
#   Purpose....: Submit a command
#
##########################################################################*/
static void Submit(struct TNvmeVfsDisc *disc, struct TNvmeSlot *slot, int opcode)
{
    disc->Started++;
    NvmeSubmit(slot, disc->Ns, opcode);
}

/*##########################################################################
#
#   Name       : NvmeVfsTransfer
#
#   Purpose....: Read or write sectors, and wait until it is done. Called
#                from nvmevfs.asm in the VFS server thread
#
#   In params..: sel          Disc selector
#                count        Number of sectors
#                lba          Start sector
#                arr          Physical address of each sector
#                opcode       NVME_OP_READ or NVME_OP_WRITE
#
#   Returns....: TRUE if successful
#
##########################################################################*/
static int NvmeVfsTransfer(int sel, int count, long long lba, const long long *arr, int opcode)
{
    struct TNvmeVfsDisc *disc = (struct TNvmeVfsDisc *)RdosSelectorToPointer(sel);
    struct TNvmeSlot *slot = 0;
    int size = disc->SectorSize;
    int i;

    disc->Failed = FALSE;

    for (i = 0; i < count; i++)
    {
        if (slot && !NvmeAddPhys(slot, arr[i], size))
        {
            Submit(disc, slot, opcode);
            slot = 0;
        }

        if (!slot)
        {
            /* the first buffer always fits, since VFS has them on sector boundaries */

            slot = WaitForSlot(disc);
            slot->Lba = lba + i;
            NvmeAddPhys(slot, arr[i], size);
        }
    }

    if (slot)
        Submit(disc, slot, opcode);

    while (disc->Done != disc->Started)
        NvmeWait(DONE_INTERVAL);

    return !disc->Failed;
}

/*##########################################################################
#
#   Name       : NvmeVfsRead / NvmeVfsWrite
#
#   Purpose....: Entry points for nvmevfs.asm
#
##########################################################################*/
#pragma aux NvmeVfsRead "*" parm [ebx] [ecx] [eax] [edx] [esi] [edi] value [eax]
int NvmeVfsRead(int sel, int count, unsigned long lba_low, unsigned long lba_high, int arr_sel, long arr_offset)
{
    long long lba = ((long long)lba_high << 32) | lba_low;

    return NvmeVfsTransfer(sel, count, lba, (long long *)RdosSelectorOffsetToPointer(arr_sel, arr_offset), NVME_OP_READ);
}

#pragma aux NvmeVfsWrite "*" parm [ebx] [ecx] [eax] [edx] [esi] [edi] value [eax]
int NvmeVfsWrite(int sel, int count, unsigned long lba_low, unsigned long lba_high, int arr_sel, long arr_offset)
{
    long long lba = ((long long)lba_high << 32) | lba_low;

    return NvmeVfsTransfer(sel, count, lba, (long long *)RdosSelectorOffsetToPointer(arr_sel, arr_offset), NVME_OP_WRITE);
}

/*##########################################################################
#
#   Name       : AddHex
#
#   Purpose....: Add a two digit hex number to a string
#
##########################################################################*/
static void AddHex(char *str, int val)
{
    static const char digits[] = "0123456789ABCDEF";

    str += strlen(str);
    str[0] = digits[(val >> 4) & 0xF];
    str[1] = digits[val & 0xF];
    str[2] = 0;
}

/*##########################################################################
#
#   Name       : InstallDisc
#
#   Purpose....: Install a namespace as a VFS disc
#
##########################################################################*/
static void InstallDisc(struct TNvme *nvme, int index)
{
    struct TNvmeNs *ns = &nvme->Ns[index];
    struct TNvmeVfsDisc *disc;

    disc = (struct TNvmeVfsDisc *)RdosAllocateSmallGlobalMem(sizeof(struct TNvmeVfsDisc));
    memset(disc, 0, sizeof(struct TNvmeVfsDisc));

    disc->Nvme = nvme;
    disc->Ns = ns;
    disc->Sectors = ns->Sectors;
    disc->SectorSize = (unsigned short)ns->SectorSize;
    disc->MaxReq = (unsigned short)(MAX_REQ_SIZE / ns->SectorSize + EXTRA_REQ_SECTORS);
    strcpy(disc->Vendor, nvme->Model);

    strcpy(disc->Name, "NVMe ");
    AddHex(disc->Name, nvme->Nr);
    strcat(disc->Name, ".");
    AddHex(disc->Name, index);

    ns->Owner = disc;
    NvmeStartVfs(RdosPointerToSelector(disc), disc->Name);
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
    nvme->MaxSectorSize = MAX_SECTOR_SIZE;
    nvme->FlushDelay = FLUSH_DELAY;
    nvme->Thread = (unsigned short)RdosGetThreadHandle();

    ok = NvmeStart(nvme);

    if (ok)
        for (i = 0; i < nvme->NsCount; i++)
            InstallDisc(nvme, i);
    else
        NvmeStop(nvme);

    /* VFS waits for this before it assigns drives, so it must always be done */

    RdosEndVfsDisc();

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
        RdosBeginVfsDisc();
        NvmeStartThread(NvmeCtrlThread, nvme->Sel, "NVMe");
    }

    RdosEndVfsDisc();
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
    RdosBeginVfsDisc();
    InitNvme();
    return 0;
}
