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
# nvmehw.c
# NVMe controller (NVM Express base specification)
#
# This module knows nothing about disc handling or file systems, and is
# used by both the legacy driver (nvmedisc.c) and the VFS driver
# (nvmevfsd.c). It has one admin queue and one IO queue pair per
# controller, and a single interrupt vector that is shared by both, so it
# also works with controllers that only have one vector.
#
# Everything is started by, and all completions are handled in, the
# completion thread of the controller. The interrupt handler only
# signals this thread. The thread also polls, so a lost interrupt only
# gives a delay. IO commands can be submitted from any thread.
#
# When a command takes too long, or the controller reports a fatal error,
# the controller is reset and all outstanding IO commands are submitted
# again. This is safe since the owner keeps the buffers unchanged until
# the command is completed. If it doesn't help, int 3 is used.
#
# The file systems cannot handle bad sectors. If a command still fails
# after the retries, this is signalled with int 3, just like in the ahci
# and ide drivers, so the disc will be replaced.
#
# If the drive has a volatile write cache, it is flushed when all writes
# of a namespace are done, and regularly if there always are more writes.
#
# The command ID of an IO command is the index of its slot. There are
# always fewer slots than queue entries, so queues cannot overflow.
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

/* registers, as dword index */

#define REG_CAP_LOW         0
#define REG_CAP_HIGH        1
#define REG_VS              2
#define REG_INTMC           4
#define REG_CC              5
#define REG_CSTS            7
#define REG_AQA             9
#define REG_ASQ             10
#define REG_ACQ             12

#define DOORBELL_BASE       0x1000

#define CC_ENABLE           1
#define CC_IOSQES           (6L << 16)  /* 64 byte entries */
#define CC_IOCQES           (4L << 20)  /* 16 byte entries */

#define CSTS_READY          1
#define CSTS_FATAL          2

/* admin commands */

#define ADM_CREATE_SQ       1
#define ADM_CREATE_CQ       5
#define ADM_IDENTIFY        6
#define ADM_SET_FEATURES    9

#define CNS_NAMESPACE       0
#define CNS_CONTROLLER      1
#define CNS_ACTIVE_LIST     2

#define FEATURE_QUEUES      7

#define PCI_CLASS_STORAGE   1
#define PCI_SUBCLASS_NVM    8
#define PCI_PROT_NVME       2
#define PCI_REG_PROT        9

#define ADMIN_QUEUE         0
#define IO_QUEUE            1

#define MAX_SQ_ENTRIES      64          /* a page */
#define MAX_CQ_ENTRIES      256         /* a page */

#define ADMIN_TIMEOUT       10000       /* ms */
#define POLL_INTERVAL       100
#define IO_TIMEOUT          10000
#define MAX_RESETS          3
#define MAX_RETRIES         3
#define RETRY_DELAY         10
#define FLUSH_INTERVAL      1000

#define PAGE_MEMORY         3
#define PAGE_REGISTERS      0x13        /* not cached */

#define LOW32(x)            ((unsigned long)(x))
#define HIGH32(x)           ((unsigned long)((x) >> 32))

#define GET32(p, ofs)       (*(unsigned long *)((p) + (ofs)))

static volatile char PageTouch;
static int ControllerCount = 0;

/*##########################################################################
#
#   Name       : PagePhys
#
#   Purpose....: Get physical address from a page entry
#
##########################################################################*/
static long long PagePhys(long long entry)
{
    unsigned long low = LOW32(entry) & 0xFFFFF000;
    unsigned long high = HIGH32(entry) & 0xFFFFF;

    return ((long long)high << 32) | low;
}

/*##########################################################################
#
#   Name       : AllocatePage
#
#   Purpose....: Allocate a zeroed page that the controller can access
#
##########################################################################*/
static void *AllocatePage(long long *phys)
{
    long linear = RdosAllocateBigGlobalLinear(NVME_PAGE_SIZE);
    void *ptr = RdosLinearToPointer(linear);

    *phys = PagePhys(RdosAllocatePhysical64());
    RdosSetPageEntry(linear, *phys | PAGE_MEMORY);
    memset(ptr, 0, NVME_PAGE_SIZE);

    return ptr;
}

/*##########################################################################
#
#   Name       : MapRegisters
#
#   Purpose....: Map device registers. Returns linear address
#
##########################################################################*/
static long MapRegisters(long long phys, long size)
{
    long linear;
    long pos;

    size = (size + NVME_PAGE_SIZE - 1) & 0xFFFFF000;
    linear = RdosAllocateBigGlobalLinear(size);

    for (pos = 0; pos < size; pos += NVME_PAGE_SIZE)
        RdosSetPageEntry(linear + pos, (phys + pos) | PAGE_REGISTERS);

    return linear;
}

/*##########################################################################
#
#   Name       : InitQueue
#
#   Purpose....: Allocate memory for a queue pair
#
##########################################################################*/
static void InitQueue(struct TNvme *nvme, struct TNvmeQueue *queue, long doorbells, int id)
{
    queue->SqSize = nvme->MaxEntries < MAX_SQ_ENTRIES ? nvme->MaxEntries : MAX_SQ_ENTRIES;
    queue->CqSize = nvme->MaxEntries < MAX_CQ_ENTRIES ? nvme->MaxEntries : MAX_CQ_ENTRIES;

    queue->Sq = (struct TNvmeCmd *)AllocatePage(&queue->SqPhys);
    queue->Cq = (struct TNvmeCompl *)AllocatePage(&queue->CqPhys);

    queue->SqDoorbell = (unsigned long *)RdosLinearToPointer(doorbells + 2 * id * nvme->DoorbellStride);
    queue->CqDoorbell = (unsigned long *)RdosLinearToPointer(doorbells + (2 * id + 1) * nvme->DoorbellStride);

    queue->SqTail = 0;
    queue->CqHead = 0;
    queue->Phase = 1;
}

/*##########################################################################
#
#   Name       : ClearQueue
#
#   Purpose....: Make a queue pair empty. The controller must be disabled
#
##########################################################################*/
static void ClearQueue(struct TNvmeQueue *queue)
{
    memset((void *)queue->Sq, 0, NVME_PAGE_SIZE);
    memset((void *)queue->Cq, 0, NVME_PAGE_SIZE);

    queue->SqTail = 0;
    queue->CqHead = 0;
    queue->Phase = 1;
}

/*##########################################################################
#
#   Name       : PutCommand
#
#   Purpose....: Put a command in the submission queue, and notify controller
#
##########################################################################*/
static void PutCommand(struct TNvmeQueue *queue, struct TNvmeCmd *cmd)
{
    queue->Sq[queue->SqTail] = *cmd;

    queue->SqTail++;
    if (queue->SqTail == queue->SqSize)
        queue->SqTail = 0;

    *queue->SqDoorbell = queue->SqTail;
}

/*##########################################################################
#
#   Name       : GetCompletion
#
#   Purpose....: Get next completion. Returns FALSE if there is none
#
##########################################################################*/
static int GetCompletion(struct TNvmeQueue *queue, struct TNvmeCompl *compl)
{
    volatile struct TNvmeCompl *entry = &queue->Cq[queue->CqHead];

    /* the phase must be read before the other fields */

    compl->Status = entry->Status;
    if (((compl->Status >> 16) & 1) != queue->Phase)
        return FALSE;

    compl->Dw0 = entry->Dw0;
    compl->Dw1 = entry->Dw1;
    compl->SqInfo = entry->SqInfo;

    queue->CqHead++;
    if (queue->CqHead == queue->CqSize)
    {
        queue->CqHead = 0;
        queue->Phase ^= 1;
    }

    *queue->CqDoorbell = queue->CqHead;
    return TRUE;
}

/*##########################################################################
#
#   Name       : EnableInt
#
#   Purpose....: Enable IRQ again after the interrupt handler masked it.
#                The mask registers must not be used with MSI-X
#
##########################################################################*/
static void EnableInt(struct TNvme *nvme)
{
    if (nvme->UseIrq)
        nvme->Reg[REG_INTMC] = 1;
}

/*##########################################################################
#
#   Name       : WaitReady
#
#   Purpose....: Wait for controller to become ready / not ready
#
##########################################################################*/
static int WaitReady(struct TNvme *nvme, unsigned long ready)
{
    unsigned long status;
    int ms;

    for (ms = 0; ms <= nvme->ReadyTimeout; ms += 10)
    {
        status = nvme->Reg[REG_CSTS];

        if (status == 0xFFFFFFFF)       /* device is gone */
            return FALSE;

        if ((status & CSTS_READY) == ready)
            return TRUE;

        if (ready && (status & CSTS_FATAL))
            return FALSE;

        RdosWaitMilli(10);
    }
    return FALSE;
}

/*##########################################################################
#
#   Name       : DisableController
#
#   Purpose....: Disable controller. It doesn't access memory after this
#
##########################################################################*/
static int DisableController(struct TNvme *nvme)
{
    nvme->Reg[REG_CC] = nvme->Reg[REG_CC] & ~CC_ENABLE;
    return WaitReady(nvme, 0);
}

/*##########################################################################
#
#   Name       : EnableController
#
#   Purpose....: Setup admin queue and enable controller
#
##########################################################################*/
static int EnableController(struct TNvme *nvme)
{
    nvme->Reg[REG_AQA] = ((unsigned long)(nvme->Admin.CqSize - 1) << 16) | (nvme->Admin.SqSize - 1);
    nvme->Reg[REG_ASQ] = LOW32(nvme->Admin.SqPhys);
    nvme->Reg[REG_ASQ + 1] = HIGH32(nvme->Admin.SqPhys);
    nvme->Reg[REG_ACQ] = LOW32(nvme->Admin.CqPhys);
    nvme->Reg[REG_ACQ + 1] = HIGH32(nvme->Admin.CqPhys);

    nvme->Reg[REG_CC] = CC_IOSQES | CC_IOCQES | CC_ENABLE;
    if (!WaitReady(nvme, CSTS_READY))
        return FALSE;

    EnableInt(nvme);
    return TRUE;
}

/*##########################################################################
#
#   Name       : NvmeWait
#
#   Purpose....: Wait for a signal, but at most for some milliseconds
#
##########################################################################*/
void NvmeWait(int ms)
{
    long long wait = RdosGetLongSysTime() + (long long)ms * NVME_TICKS_PER_MS;

    RdosWaitForSignalWithTimeout(HIGH32(wait), LOW32(wait));
}

/*##########################################################################
#
#   Name       : AdminCommand
#
#   Purpose....: Run an admin command, and wait for it to complete
#
#   Returns....: TRUE if successful
#
##########################################################################*/
static int AdminCommand(struct TNvme *nvme, struct TNvmeCmd *cmd)
{
    struct TNvmeCompl compl;
    long long now = RdosGetLongSysTime();
    long long end = now + (long long)ADMIN_TIMEOUT * NVME_TICKS_PER_MS;

    if (nvme->Failed)
        return FALSE;

    nvme->AdminId++;
    cmd->Cdw0 |= (unsigned long)nvme->AdminId << 16;
    PutCommand(&nvme->Admin, cmd);

    for (;;)
    {
        while (GetCompletion(&nvme->Admin, &compl))
            if ((compl.Status & 0xFFFF) == nvme->AdminId)
            {
                EnableInt(nvme);
                return ((compl.Status >> 17) & NVME_STATUS_MASK) == 0;
            }

        EnableInt(nvme);

        now = RdosGetLongSysTime();
        if (now >= end)
        {
            /* the controller might still use the memory of the command */

            nvme->Failed = TRUE;
            return FALSE;
        }

        NvmeWait(POLL_INTERVAL);
    }
}

/*##########################################################################
#
#   Name       : Identify
#
#   Purpose....: Run identify command, with the result in Data
#
##########################################################################*/
static int Identify(struct TNvme *nvme, int cns, unsigned long nsid)
{
    struct TNvmeCmd cmd;

    memset(&cmd, 0, sizeof(cmd));
    memset(nvme->Data, 0, NVME_PAGE_SIZE);

    cmd.Cdw0 = ADM_IDENTIFY;
    cmd.Nsid = nsid;
    cmd.Prp1[0] = LOW32(nvme->DataPhys);
    cmd.Prp1[1] = HIGH32(nvme->DataPhys);
    cmd.Cdw10 = cns;

    return AdminCommand(nvme, &cmd);
}

/*##########################################################################
#
#   Name       : IdentifyController
#
#   Purpose....: Get model and maximum transfer size. Returns number of
#                namespaces
#
##########################################################################*/
static unsigned long IdentifyController(struct TNvme *nvme)
{
    int shift;
    int i;

    if (!Identify(nvme, CNS_CONTROLLER, 0))
        return 0;

    memcpy(nvme->Model, nvme->Data + 24, 40);
    for (i = 40; i > 0 && (nvme->Model[i - 1] == ' ' || nvme->Model[i - 1] == 0); i--)
        ;
    nvme->Model[i] = 0;

    /* VWC. MDTS is a power of two in units of the minimum page size, 0 = no limit */

    nvme->WriteCache = nvme->Data[525] & 1;

    nvme->MaxSize = NVME_MAX_SIZE;
    shift = (unsigned char)nvme->Data[77];

    if (shift && shift < 8)
        if (((long)NVME_PAGE_SIZE << shift) < NVME_MAX_SIZE)
            nvme->MaxSize = (long)NVME_PAGE_SIZE << shift;

    return GET32(nvme->Data, 516);
}

/*##########################################################################
#
#   Name       : AddNamespace
#
#   Purpose....: Add namespace, if it is active and has a format we can use
#
##########################################################################*/
static void AddNamespace(struct TNvme *nvme, unsigned long nsid)
{
    struct TNvmeNs *ns;
    unsigned char *data = (unsigned char *)nvme->Data;
    long long sectors;
    unsigned long format;
    int shift;
    int index;

    if (nvme->NsCount == NVME_MAX_NS)
        return;

    if (!Identify(nvme, CNS_NAMESPACE, nsid))
        return;

    sectors = ((long long)GET32(data, 4) << 32) | GET32(data, 0);
    if (sectors <= 0)
        return;

    /* the current format. The upper bits are only used with more than 16 formats */

    index = data[26] & 0xF;
    if (data[25] >= 16)
        index |= (data[26] & 0x60) >> 1;

    /* only formats without metadata, and with sectors the driver can handle */

    format = GET32(data, 128 + 4 * index);
    shift = (format >> 16) & 0xFF;
    if ((format & 0xFFFF) != 0 || shift < 9 || shift > 12 || (1 << shift) > nvme->MaxSectorSize)
        return;

    ns = &nvme->Ns[nvme->NsCount];
    ns->Nsid = nsid;
    ns->Sectors = sectors;
    ns->SectorSize = 1 << shift;
    ns->Owner = 0;
    nvme->NsCount++;
}

/*##########################################################################
#
#   Name       : FindNamespaces
#
#   Purpose....: Find usable namespaces
#
##########################################################################*/
static void FindNamespaces(struct TNvme *nvme, unsigned long count)
{
    unsigned long list[4 * NVME_MAX_NS];
    unsigned long nsid;
    int i;

    /* the list of active namespaces was added in version 1.1 */

    if (nvme->Reg[REG_VS] >= 0x10100 && Identify(nvme, CNS_ACTIVE_LIST, 0))
    {
        memcpy(list, nvme->Data, sizeof(list));

        for (i = 0; i < 4 * NVME_MAX_NS && list[i]; i++)
            AddNamespace(nvme, list[i]);
    }
    else
    {
        if (count > 4 * NVME_MAX_NS)
            count = 4 * NVME_MAX_NS;

        for (nsid = 1; nsid <= count; nsid++)
            AddNamespace(nvme, nsid);
    }
}

/*##########################################################################
#
#   Name       : CreateIoQueue
#
#   Purpose....: Create the IO queue pair
#
##########################################################################*/
static int CreateIoQueue(struct TNvme *nvme)
{
    struct TNvmeCmd cmd;

    /* request one submission and one completion queue (0-based) */

    memset(&cmd, 0, sizeof(cmd));
    cmd.Cdw0 = ADM_SET_FEATURES;
    cmd.Cdw10 = FEATURE_QUEUES;
    cmd.Cdw11 = 0;
    if (!AdminCommand(nvme, &cmd))
        return FALSE;

    memset(&cmd, 0, sizeof(cmd));
    cmd.Cdw0 = ADM_CREATE_CQ;
    cmd.Prp1[0] = LOW32(nvme->Io.CqPhys);
    cmd.Prp1[1] = HIGH32(nvme->Io.CqPhys);
    cmd.Cdw10 = ((unsigned long)(nvme->Io.CqSize - 1) << 16) | IO_QUEUE;
    cmd.Cdw11 = 3;                      /* vector 0, interrupts enabled, contiguous */
    if (!AdminCommand(nvme, &cmd))
        return FALSE;

    memset(&cmd, 0, sizeof(cmd));
    cmd.Cdw0 = ADM_CREATE_SQ;
    cmd.Prp1[0] = LOW32(nvme->Io.SqPhys);
    cmd.Prp1[1] = HIGH32(nvme->Io.SqPhys);
    cmd.Cdw10 = ((unsigned long)(nvme->Io.SqSize - 1) << 16) | IO_QUEUE;
    cmd.Cdw11 = ((unsigned long)IO_QUEUE << 16) | 1;    /* completion queue, contiguous */
    return AdminCommand(nvme, &cmd);
}

/*##########################################################################
#
#   Name       : CreateSlots
#
#   Purpose....: Create IO command slots
#
##########################################################################*/
static void CreateSlots(struct TNvme *nvme)
{
    struct TNvmeSlot *slot;
    long long phys;
    int i;

    nvme->SlotCount = nvme->Io.SqSize - 1;
    if (nvme->SlotCount > NVME_MAX_SLOTS)
        nvme->SlotCount = NVME_MAX_SLOTS;

    for (i = nvme->SlotCount - 1; i >= 0; i--)
    {
        slot = (struct TNvmeSlot *)AllocatePage(&phys);
        slot->Phys = phys;
        slot->Nvme = nvme;
        slot->Id = i;
        slot->Next = nvme->FreeList;

        nvme->Slot[i] = slot;
        nvme->FreeList = slot;
    }
}

/*##########################################################################
#
#   Name       : NvmeFindController
#
#   Purpose....: Find next controller, lock it and create it
#
#   Returns....: 0 if there are no more
#
##########################################################################*/
struct TNvme *NvmeFindController(int *handle)
{
    struct TNvme *nvme;

    while ((*handle = RdosFindPciClass(*handle, PCI_CLASS_STORAGE, PCI_SUBCLASS_NVM)) != 0)
    {
        if (RdosReadPciConfigByte(*handle, PCI_REG_PROT) != PCI_PROT_NVME)
            continue;

        if (!RdosLockPci(*handle, "NVMe"))
            continue;

        nvme = (struct TNvme *)RdosAllocateSmallGlobalMem(sizeof(struct TNvme));
        memset(nvme, 0, sizeof(struct TNvme));
        nvme->PciHandle = *handle;
        nvme->Sel = RdosPointerToSelector(nvme);

        ControllerCount++;
        nvme->Nr = ControllerCount;
        return nvme;
    }
    return 0;
}

/*##########################################################################
#
#   Name       : NvmeStop
#
#   Purpose....: Disable controller, so it no longer accesses memory
#
##########################################################################*/
void NvmeStop(struct TNvme *nvme)
{
    nvme->Failed = TRUE;

    if (nvme->Reg)
    {
        nvme->Reg[REG_CC] = 0;
        WaitReady(nvme, 0);
    }
}

/*##########################################################################
#
#   Name       : NvmeStart
#
#   Purpose....: Start controller and find namespaces. PciHandle, Sel,
#                Thread, Done, MaxSectorSize and FlushDelay must be set,
#                and everything else zero
#
#   Returns....: TRUE if the controller can be used
#
##########################################################################*/
int NvmeStart(struct TNvme *nvme)
{
    long long phys;
    unsigned long cap_low;
    unsigned long cap_high;
    unsigned long count;
    long doorbells;
    int mode;

    RdosInitKernelSection(&nvme->Section);

    phys = PagePhys(RdosGetPciBarPhys(nvme->PciHandle, 0));
    if (phys == 0)
        return FALSE;

    /* the BIOS might not have enabled memory access and bus master */

    RdosWritePciConfigWord(nvme->PciHandle, 4, RdosReadPciConfigWord(nvme->PciHandle, 4) | 6);

    nvme->RegLinear = MapRegisters(phys, NVME_PAGE_SIZE);
    nvme->Reg = (unsigned long *)RdosLinearToPointer(nvme->RegLinear);

    cap_low = nvme->Reg[REG_CAP_LOW];
    cap_high = nvme->Reg[REG_CAP_HIGH];

    if (cap_low == 0xFFFFFFFF && cap_high == 0xFFFFFFFF)
    {
        nvme->Reg = 0;
        return FALSE;
    }

    /* the NVM command set and 4k pages must be supported */

    if ((cap_high & 0x20) == 0 || (cap_high & 0xF0000) != 0)
        return FALSE;

    nvme->MaxEntries = (cap_low & 0xFFFF) + 1;
    nvme->ReadyTimeout = ((cap_low >> 24) + 1) * 500;
    nvme->DoorbellStride = 4 << (cap_high & 0xF);

    if (nvme->MaxEntries < 2)
        return FALSE;

    if (!DisableController(nvme))
        return FALSE;

    doorbells = MapRegisters(phys + DOORBELL_BASE, 4 * nvme->DoorbellStride);
    InitQueue(nvme, &nvme->Admin, doorbells, ADMIN_QUEUE);
    InitQueue(nvme, &nvme->Io, doorbells, IO_QUEUE);
    nvme->Data = (char *)AllocatePage(&nvme->DataPhys);
    CreateSlots(nvme);

    mode = NvmeSetupInt(nvme->PciHandle, nvme->Sel);
    if (mode == 0)
        return FALSE;

    nvme->UseIrq = (mode == 1);

    if (!EnableController(nvme))
        return FALSE;

    count = IdentifyController(nvme);
    if (count == 0)
        return FALSE;

    FindNamespaces(nvme, count);
    if (nvme->NsCount == 0)
        return FALSE;

    return CreateIoQueue(nvme);
}

/*##########################################################################
#
#   Name       : SubmitSlot
#
#   Purpose....: Submit the command in the slot
#
##########################################################################*/
static void SubmitSlot(struct TNvmeSlot *slot)
{
    struct TNvme *nvme = slot->Nvme;

    RdosEnterKernelSection(&nvme->Section);

    slot->Time = RdosGetLongSysTime();
    slot->Busy = TRUE;

    if (!nvme->Resetting)
        PutCommand(&nvme->Io, &slot->Cmd);

    RdosLeaveKernelSection(&nvme->Section);
}

/*##########################################################################
#
#   Name       : CommandDone
#
#   Purpose....: Handle a completed command. A failed command is submitted
#                again
#
##########################################################################*/
static void CommandDone(struct TNvmeSlot *slot, int status)
{
    struct TNvmeNs *ns = slot->Ns;

    if (status)
    {
        if (slot->Retries < MAX_RETRIES)
        {
            slot->Retries++;
            RdosWaitMilli(RETRY_DELAY);
            SubmitSlot(slot);
            return;
        }

        /* disc error, slot->Lba & status has the details */

        Int3();
    }

    if (slot->Opcode == NVME_OP_WRITE)
    {
        ns->WritesDone++;
        ns->WriteTime = RdosGetLongSysTime();
    }

    if (slot->Opcode == NVME_OP_FLUSH)
        ns->Flushing = FALSE;

    slot->Nvme->Done(slot, status == 0);
}

/*##########################################################################
#
#   Name       : NvmePoll
#
#   Purpose....: Handle completed IO commands. Done is called for each of
#                them, and must free the slot
#
#   Returns....: Number of completed commands
#
##########################################################################*/
int NvmePoll(struct TNvme *nvme)
{
    struct TNvmeCompl compl;
    struct TNvmeSlot *slot;
    unsigned int id;
    int count = 0;

    while (GetCompletion(&nvme->Io, &compl))
    {
        id = compl.Status & 0xFFFF;
        if (id < nvme->SlotCount)
        {
            slot = nvme->Slot[id];
            if (slot->Busy)
            {
                slot->Busy = FALSE;
                CommandDone(slot, (compl.Status >> 17) & NVME_STATUS_MASK);
                count++;
            }
        }
    }

    EnableInt(nvme);
    return count;
}

/*##########################################################################
#
#   Name       : NvmeAllocateSlot
#
#   Purpose....: Allocate an IO command. Returns 0 if all are used
#
##########################################################################*/
struct TNvmeSlot *NvmeAllocateSlot(struct TNvme *nvme)
{
    struct TNvmeSlot *slot;

    RdosEnterKernelSection(&nvme->Section);

    slot = nvme->FreeList;
    if (slot)
        nvme->FreeList = slot->Next;

    RdosLeaveKernelSection(&nvme->Section);

    if (slot)
    {
        slot->Next = 0;
        slot->Ns = 0;
        slot->PrpCount = 0;
        slot->Size = 0;
        slot->UseBounce = FALSE;
        slot->Retries = 0;
        slot->Resets = 0;
        slot->Count = 0;
    }
    return slot;
}

/*##########################################################################
#
#   Name       : NvmeFreeSlot
#
#   Purpose....: Free an IO command
#
##########################################################################*/
void NvmeFreeSlot(struct TNvmeSlot *slot)
{
    struct TNvme *nvme = slot->Nvme;

    RdosEnterKernelSection(&nvme->Section);
    slot->Next = nvme->FreeList;
    nvme->FreeList = slot;
    RdosLeaveKernelSection(&nvme->Section);
}

/*##########################################################################
#
#   Name       : NvmeAddPhys
#
#   Purpose....: Add a physical buffer to an IO command.
#
#                The first PRP can start anywhere in a page (on a dword
#                boundary), but all the others must start at a page
#                boundary, and all but the last must continue to the end
#                of the page. So, a buffer can only be added if it either
#                continues where the last one ended, or if the last one
#                ended at a page boundary and this one starts at one.
#
#   In params..: phys         Physical address
#                size         Size in bytes. Must not cross a page boundary
#
#   Returns....: FALSE if the buffer must be put in another command. The
#                command is not changed then
#
##########################################################################*/
int NvmeAddPhys(struct TNvmeSlot *slot, long long phys, int size)
{
    int offset = LOW32(phys) & (NVME_PAGE_SIZE - 1);

    if (slot->Size + size > slot->Nvme->MaxSize)
        return FALSE;

    if (slot->PrpCount == 0)
    {
        if (offset & 3)
            return FALSE;

        slot->Prp1 = phys;
        slot->PrpCount = 1;
    }
    else if (LOW32(slot->PrpEnd) & (NVME_PAGE_SIZE - 1))
    {
        if (phys != slot->PrpEnd)
            return FALSE;
    }
    else
    {
        if (offset || slot->PrpCount > NVME_MAX_PRP)
            return FALSE;

        slot->PrpList[slot->PrpCount - 1] = phys;
        slot->PrpCount++;
    }

    slot->PrpEnd = phys + size;
    slot->Size += size;
    return TRUE;
}

/*##########################################################################
#
#   Name       : NvmeAddBuffer
#
#   Purpose....: Add a buffer to an IO command. See NvmeAddPhys
#
#   In params..: linear       Linear address. Can cross a page boundary
#                size         Size in bytes, up to a page
#
#   Returns....: FALSE if the buffer must be put in another command. The
#                command is not changed then
#
##########################################################################*/
int NvmeAddBuffer(struct TNvmeSlot *slot, long linear, int size)
{
    long long phys;
    int offset;
    int part;

    if (slot->Size + size > slot->Nvme->MaxSize)
        return FALSE;

    /* leave room for a buffer that crosses a page boundary */

    if (slot->PrpCount + 2 > NVME_MAX_PRP)
        return FALSE;

    while (size)
    {
        /* make sure that the page is present. The value must be stored, since
           the compiler removes the read otherwise */

        PageTouch = *(volatile char *)RdosLinearToPointer(linear);

        offset = linear & (NVME_PAGE_SIZE - 1);
        phys = PagePhys(RdosGetPageEntry(linear - offset)) + offset;

        part = NVME_PAGE_SIZE - offset;
        if (part > size)
            part = size;

        /* only the first part can fail, since a second part always starts a page */

        if (!NvmeAddPhys(slot, phys, part))
            return FALSE;

        linear += part;
        size -= part;
    }
    return TRUE;
}

/*##########################################################################
#
#   Name       : NvmeSubmit
#
#   Purpose....: Submit an IO command. Lba and the buffers must be set,
#                except for flush, which has neither
#
##########################################################################*/
void NvmeSubmit(struct TNvmeSlot *slot, struct TNvmeNs *ns, int opcode)
{
    struct TNvmeCmd *cmd = &slot->Cmd;
    long long prp2 = 0;

    slot->Ns = ns;
    slot->Opcode = opcode;

    if (slot->PrpCount == 2)
        prp2 = slot->PrpList[0];

    if (slot->PrpCount > 2)
        prp2 = slot->Phys;              /* PrpList is first in the slot */

    memset(cmd, 0, sizeof(struct TNvmeCmd));
    cmd->Cdw0 = opcode | ((unsigned long)slot->Id << 16);
    cmd->Nsid = ns->Nsid;

    if (opcode != NVME_OP_FLUSH)
    {
        cmd->Prp1[0] = LOW32(slot->Prp1);
        cmd->Prp1[1] = HIGH32(slot->Prp1);
        cmd->Prp2[0] = LOW32(prp2);
        cmd->Prp2[1] = HIGH32(prp2);
        cmd->Cdw10 = LOW32(slot->Lba);
        cmd->Cdw11 = HIGH32(slot->Lba);
        cmd->Cdw12 = slot->Size / ns->SectorSize - 1;
    }

    if (opcode == NVME_OP_WRITE)
        ns->WritesStarted++;

    SubmitSlot(slot);
}

/*##########################################################################
#
#   Name       : ResetController
#
#   Purpose....: Reset controller, and submit all outstanding IO commands
#                again. Doesn't return until it has succeeded
#
##########################################################################*/
static void ResetController(struct TNvme *nvme)
{
    struct TNvmeSlot *slot;
    int tries = 0;
    int ok = FALSE;
    int i;

    /* the section cannot be held while waiting for the controller */

    RdosEnterKernelSection(&nvme->Section);
    nvme->Resetting = TRUE;
    RdosLeaveKernelSection(&nvme->Section);

    while (!ok)
    {
        if (tries == MAX_RESETS)
        {
            /* the controller is dead */

            Int3();
            tries = 0;
        }
        tries++;

        nvme->Failed = FALSE;

        /* the queues can only be changed after the controller has stopped */

        if (DisableController(nvme))
        {
            ClearQueue(&nvme->Admin);
            ClearQueue(&nvme->Io);

            if (EnableController(nvme))
                ok = CreateIoQueue(nvme);
        }
    }

    RdosEnterKernelSection(&nvme->Section);

    for (i = 0; i < nvme->SlotCount; i++)
    {
        slot = nvme->Slot[i];
        if (slot->Busy)
        {
            slot->Time = RdosGetLongSysTime();
            PutCommand(&nvme->Io, &slot->Cmd);
        }
    }
    nvme->Resetting = FALSE;

    RdosLeaveKernelSection(&nvme->Section);
}

/*##########################################################################
#
#   Name       : NvmeCheck
#
#   Purpose....: Check for commands that don't complete and for fatal
#                controller errors, and reset the controller if needed.
#                NvmePoll should be called first
#
##########################################################################*/
void NvmeCheck(struct TNvme *nvme)
{
    struct TNvmeSlot *slot;
    long long limit;
    unsigned long status;
    int fatal;
    int reset;
    int hangs = FALSE;
    int i;

    /* all bits are set if the device is gone */

    status = nvme->Reg[REG_CSTS];
    fatal = (status & CSTS_FATAL) || !(status & CSTS_READY);
    reset = fatal;

    RdosEnterKernelSection(&nvme->Section);

    limit = RdosGetLongSysTime() - (long long)IO_TIMEOUT * NVME_TICKS_PER_MS;

    for (i = 0; i < nvme->SlotCount; i++)
    {
        slot = nvme->Slot[i];

        /* any of the commands can be the reason for a fatal error */

        if (slot->Busy && (fatal || slot->Time < limit))
        {
            reset = TRUE;

            slot->Resets++;
            if (slot->Resets > MAX_RESETS)
            {
                slot->Resets = 0;
                hangs = TRUE;
            }
        }
    }

    RdosLeaveKernelSection(&nvme->Section);

    /* resets don't help */

    if (hangs)
        Int3();

    if (reset)
        ResetController(nvme);
}

/*##########################################################################
#
#   Name       : NvmeFlush
#
#   Purpose....: Flush write cache of namespaces that need it. A flush
#                covers all writes that were completed before it was
#                submitted
#
##########################################################################*/
void NvmeFlush(struct TNvme *nvme)
{
    struct TNvmeNs *ns;
    struct TNvmeSlot *slot;
    long long now = RdosGetLongSysTime();
    int i;

    if (!nvme->WriteCache)
        return;

    for (i = 0; i < nvme->NsCount; i++)
    {
        ns = &nvme->Ns[i];

        if (ns->Flushing || ns->WritesDone == ns->WritesFlushed)
            continue;

        if (ns->WritesDone != ns->WritesStarted || now - ns->WriteTime < (long long)nvme->FlushDelay * NVME_TICKS_PER_MS)
            if (now - ns->FlushTime < (long long)FLUSH_INTERVAL * NVME_TICKS_PER_MS)
                continue;

        /* if there is no slot, it is done after the next completion */

        slot = NvmeAllocateSlot(nvme);
        if (!slot)
            return;

        slot->Owner = ns->Owner;
        ns->Flushing = TRUE;
        ns->WritesFlushed = ns->WritesDone;
        ns->FlushTime = now;
        NvmeSubmit(slot, ns, NVME_OP_FLUSH);
    }
}

/*##########################################################################
#
#   Name       : NvmeRun
#
#   Purpose....: Handle completions, flush and timeouts. Never returns
#
##########################################################################*/
void NvmeRun(struct TNvme *nvme)
{
    for (;;)
    {
        NvmePoll(nvme);
        NvmeFlush(nvme);
        NvmeCheck(nvme);
        NvmeWait(POLL_INTERVAL);
    }
}
