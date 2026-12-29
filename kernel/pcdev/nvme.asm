;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
; RDOS operating system
; Copyright (C) 1988-2026, Leif Ekblad
;
; MIT License
;
; Permission is hereby granted, free of charge, to any person obtaining a copy
; of this software and associated documentation files (the "Software"), to deal
; in the Software without restriction, including without limitation the rights
; to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
; copies of the Software, and to permit persons to whom the Software is
; furnished to do so, subject to the following conditions:
;
; The above copyright notice and this permission notice shall be included in all
; copies or substantial portions of the Software.
;
; THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
; IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
; FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
; AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
; LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
; OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
; SOFTWARE.
;
; The author of this program may be contacted at leif@rdos.net
; nvme.asm
; NVMe init, threads and interrupts. Used by both the legacy driver and the
; VFS driver. The controller is handled in nvmehw.c, and the disc interface
; is in nvmedisc.c (legacy) or nvmevfsd.c and nvmevfs.asm (VFS)
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

INCLUDE ..\os\system.def
INCLUDE ..\driver.def
INCLUDE ..\user.def
INCLUDE ..\os.def
INCLUDE ..\user.inc
INCLUDE ..\os.inc
INCLUDE ..\os\protseg.def

MSI_PRIO    = 0Ch
IRQ_PRIO    = 14h

REG_INTMS   = 0Ch

; start of TNvme in nvmehw.h

nvme_struc      STRUC

nv_thread       DW ?
nv_use_irq      DW ?
nv_reg_linear   DD ?

nvme_struc      ENDS

data    SEGMENT byte public 'DATA'

data    ENDS

_TEXT   SEGMENT byte public use32 'CODE'

.386p

    assume cs:_TEXT

    extrn NvmeInitPci:near

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           NvmeMsi
;
;       DESCRIPTION:    MSI handler
;
;       PARAMETERS:     DS      Controller (TNvme)
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

NvmeMsi  Proc far
    mov bx,ds:nv_thread
    Signal
    ret
NvmeMsi  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           NvmeIrq
;
;       DESCRIPTION:    IRQ handler. The IRQ is level triggered, so it is
;                       masked until the thread has handled the completions
;
;       PARAMETERS:     DS      Controller (TNvme)
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

NvmeIrq  Proc far
    push es
    push edi
;
    mov bx,flat_sel
    mov es,ebx
    mov edi,ds:nv_reg_linear
    mov dword ptr es:[edi+REG_INTMS],1
;
    mov bx,ds:nv_thread
    Signal
;
    pop edi
    pop es
    ret
NvmeIrq  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           NvmeSetupInt
;
;       DESCRIPTION:    Setup interrupt. A single vector is used
;
;       PARAMETERS:     EBX     PCI handle
;                       ECX     Controller sel
;
;       RETURNS:        EAX     0 = failed, 1 = IRQ, 2 = MSI or MSI-X
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public NvmeSetupInt

NvmeSetupInt  Proc near
    push ds
    push es
    push ebx
    push ecx
    push edx
    push esi
    push edi
;
    mov ds,ecx
    mov eax,cs
    mov es,eax
;
    GetPciMsiXIrqs
    jc nsiCheckMsi
;
    or al,al
    jnz nsiMsi

nsiCheckMsi:
    GetPciMsiIrqs
    jc nsiIrq
;
    or al,al
    jz nsiIrq

nsiMsi:
    push ebx
    mov ah,MSI_PRIO
    mov ecx,1
    ReqPciMsi
    pop ebx
    jc nsiIrq
;
    push ebx
    mov ah,MSI_PRIO
    xor al,al
    xor edx,edx
    mov edi,OFFSET NvmeMsi
    SetupPciMsi
    pop ebx
    mov eax,2
    jnc nsiDone
;
    xor eax,eax
    jmp nsiDone

nsiIrq:
    mov ah,IRQ_PRIO
    mov al,ah
    mov edi,OFFSET NvmeIrq
    SetupPciIrq
    mov eax,1
    jnc nsiDone
;
    xor eax,eax

nsiDone:
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop es
    pop ds
    ret
NvmeSetupInt  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           nvme_thread
;
;       DESCRIPTION:    Thread startup
;
;       PARAMETERS:     EBX     C procedure, parameter in EAX
;                       GS      Selector to pass to procedure
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

nvme_thread:
    mov eax,SEG data
    mov ds,eax
    mov eax,gs
    call ebx
    TerminateThread

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           NvmeStartThread
;
;       DESCRIPTION:    Start a thread
;
;       PARAMETERS:     EBX     C procedure, parameter in EAX
;                       ECX     Selector to pass to procedure
;                       EDX:EAX Thread name
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public NvmeStartThread

NvmeStartThread  Proc near
    push ds
    push es
    push gs
    pushad
;
    mov gs,ecx
    mov es,edx
    mov edi,eax
    mov eax,cs
    mov ds,eax
    mov esi,OFFSET nvme_thread
    mov ax,2
    mov ecx,stack0_size
    CreateThread
;
    popad
    pop gs
    pop es
    pop ds
    ret
NvmeStartThread  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           init_nvme
;
;       DESCRIPTION:    PCI init callback
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

init_nvme    Proc far
    push ds
    push es
    push fs
    push gs
    pushad
;
    mov eax,SEG data
    mov ds,eax
    call NvmeInitPci
;
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
init_nvme    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           InitNvme
;
;       DESCRIPTION:    Init, called from main
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public InitNvme

InitNvme    Proc near
    push es
;
    mov eax,cs
    mov es,eax
    mov edi,OFFSET init_nvme
    HookInitPci
;
    pop es
    ret
InitNvme    Endp

_TEXT   ENDS

    END
