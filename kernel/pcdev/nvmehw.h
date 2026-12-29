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
# nvmehw.h
# NVMe controller interface
#
########################################################################*/

#ifndef _NVMEHW_H
#define _NVMEHW_H

#pragma pack( __push, 1 )

#define NVME_MAX_NS             8       /* namespaces per controller */
#define NVME_MAX_SLOTS          32      /* outstanding IO commands */
#define NVME_MAX_SIZE           0x10000 /* bytes per IO command */
#define NVME_MAX_SECTORS        128     /* the same in 512 byte sectors */
#define NVME_MAX_PRP            32      /* PRP list entries per IO command */

#define NVME_SECTOR_SIZE        512
#define NVME_PAGE_SIZE          0x1000

#define NVME_TICKS_PER_MS       1193

#define NVME_OP_FLUSH           0
#define NVME_OP_WRITE           1
#define NVME_OP_READ            2

#define NVME_STATUS_MASK        0x7FF   /* status code & status code type */

struct TNvmeCmd
{
    unsigned long Cdw0;                 /* opcode, flags, command ID */
    unsigned long Nsid;
    unsigned long Cdw2;
    unsigned long Cdw3;
    unsigned long Mptr[2];
    unsigned long Prp1[2];
    unsigned long Prp2[2];
    unsigned long Cdw10;
    unsigned long Cdw11;
    unsigned long Cdw12;
    unsigned long Cdw13;
    unsigned long Cdw14;
    unsigned long Cdw15;
};

struct TNvmeCompl
{
    unsigned long Dw0;
    unsigned long Dw1;
    unsigned long SqInfo;               /* SQ head, SQ ID */
    unsigned long Status;               /* command ID, phase, status */
};

struct TNvmeQueue
{
    volatile struct TNvmeCmd *Sq;
    volatile struct TNvmeCompl *Cq;
    long long SqPhys;
    long long CqPhys;
    volatile unsigned long *SqDoorbell;
    volatile unsigned long *CqDoorbell;
    int SqSize;
    int CqSize;
    int SqTail;
    int CqHead;
    int Phase;
};

/* IO command. It is allocated in a page of its own, and the PRP list must be first */

struct TNvmeSlot
{
    long long PrpList[NVME_MAX_PRP];
    char Bounce[NVME_SECTOR_SIZE];

    long long Phys;                     /* physical address of slot */
    long long Prp1;
    long long PrpEnd;                   /* physical end of last buffer */
    long long Lba;
    struct TNvme *Nvme;
    struct TNvmeSlot *Next;
    struct TNvmeNs *Ns;
    void *Owner;
    int Id;
    int Busy;
    int PrpCount;
    int Size;                           /* transfer size in bytes */
    int UseBounce;
    int Opcode;
    int Resets;                         /* controller resets because of this command */
    long long Time;                     /* when it was submitted */
    struct TNvmeCmd Cmd;
    int Retries;
    int Count;                          /* entries in Handle */
    long Handle[NVME_MAX_SECTORS];
};

struct TNvmeNs
{
    unsigned long Nsid;
    long long Sectors;
    int SectorSize;
    void *Owner;

    /* write cache handling */

    volatile int WritesStarted;         /* changed when submitting */
    int WritesDone;                     /* the rest is only used by completion thread */
    int WritesFlushed;
    int Flushing;
    long long WriteTime;                /* when the last write was completed */
    long long FlushTime;
};

typedef void (TNvmeDone)(struct TNvmeSlot *slot, int ok);

struct TNvme
{
    /* the interrupt handler in nvme.asm uses these */

    unsigned short Thread;              /* thread that handles completions */
    unsigned short UseIrq;              /* level triggered IRQ, not MSI */
    long RegLinear;

    int PciHandle;
    int Sel;
    int Nr;                             /* controller number, from 1 */
    volatile unsigned long *Reg;

    int DoorbellStride;                 /* in bytes */
    int MaxEntries;
    int ReadyTimeout;                   /* in ms */
    int MaxSize;                        /* bytes per command */
    int MaxSectorSize;                  /* namespaces with larger sectors are ignored */
    int FlushDelay;                     /* ms without writes before the cache is flushed */
    int WriteCache;                     /* has a volatile write cache */
    int Failed;
    int Resetting;                      /* commands are submitted after the reset */

    struct TNvmeQueue Admin;
    struct TNvmeQueue Io;
    unsigned short AdminId;

    char *Data;                         /* page for identify */
    long long DataPhys;

    char Model[41];

    int NsCount;
    struct TNvmeNs Ns[NVME_MAX_NS];

    int SlotCount;
    struct TNvmeSlot *Slot[NVME_MAX_SLOTS];
    struct TNvmeSlot *FreeList;

    TNvmeDone *Done;
    struct TKernelSection Section;      /* protects free list & IO submission queue */
};

/* finds next controller. Handle must be 0 the first time. Returns 0 if there are no more */

struct TNvme *NvmeFindController(int *handle);

/* All of these, except NvmeAllocateSlot, NvmeAddBuffer, NvmeAddPhys, NvmeSubmit,
   NvmeFreeSlot and NvmeWait must be called from the completion thread */

int NvmeStart(struct TNvme *nvme);
void NvmeStop(struct TNvme *nvme);
int NvmePoll(struct TNvme *nvme);
void NvmeFlush(struct TNvme *nvme);
void NvmeCheck(struct TNvme *nvme);
void NvmeRun(struct TNvme *nvme);

struct TNvmeSlot *NvmeAllocateSlot(struct TNvme *nvme);
void NvmeFreeSlot(struct TNvmeSlot *slot);
int NvmeAddBuffer(struct TNvmeSlot *slot, long linear, int size);
int NvmeAddPhys(struct TNvmeSlot *slot, long long phys, int size);
void NvmeSubmit(struct TNvmeSlot *slot, struct TNvmeNs *ns, int opcode);

/* waits for a signal, but at most for some milliseconds */

void NvmeWait(int ms);

/* signals a permanent disc error */

extern void Int3(void);
#pragma aux Int3 = "int 3"

/* nvme.asm */

extern void InitNvme(void);
#pragma aux InitNvme "*" modify [eax ebx ecx edx esi edi]

/* the selector is passed in eax, so the thread procedure must use "parm [eax]" */

typedef void (TNvmeThread)(int sel);
#pragma aux TNvmeThread "*" parm [eax]

extern void NvmeStartThread(TNvmeThread *proc, int sel, const char *name);
#pragma aux NvmeStartThread "*" parm [ebx] [ecx] [edx eax] modify []

/* returns 0 = failed, 1 = level triggered IRQ, 2 = MSI or MSI-X */

extern int NvmeSetupInt(int pci_handle, int nvme_sel);
#pragma aux NvmeSetupInt "*" parm [ebx] [ecx] value [eax] modify [eax]

#pragma pack( __pop )

#endif
