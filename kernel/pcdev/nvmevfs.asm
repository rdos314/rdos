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
;
; nvmevfs.asm
; VFS interface of the NVMe driver. The procedures are called by the VFS
; server thread of the disc. The rest is in nvmevfsd.c (VFS discs),
; nvmehw.c (controller) and nvme.asm (init, threads and interrupts)
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

INCLUDE ..\os\system.def
INCLUDE ..\driver.def
INCLUDE ..\user.def
INCLUDE ..\os.def
INCLUDE ..\user.inc
INCLUDE ..\os.inc
INCLUDE ..\os\protseg.def

; start of TNvmeVfsDisc in nvmevfsd.c

vfs_disc_struc  STRUC

vd_sectors          DD ?,?
vd_sector_size      DW ?
vd_max_req          DW ?
vd_thread           DW ?
vd_vendor           DB 41 DUP(?)

vfs_disc_struc  ENDS

data    SEGMENT byte public 'DATA'

data    ENDS

_TEXT   SEGMENT byte public use32 'CODE'

.386p

    assume cs:_TEXT

    extrn NvmeVfsRead:near
    extrn NvmeVfsWrite:near

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           InitVfs
;
;       DESCRIPTION:    Init disc
;
;       PARAMETERS:     BX           Disc selector
;
;       RETURNS:        NC
;                         EDX:EAX    Sectors
;                         CX         Bytes per sector
;                         BX         Max sectors
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

InitVfs   Proc far
    push ds
;
    mov ds,ebx
    GetThread
    mov ds:vd_thread,ax
;
    mov eax,ds:vd_sectors
    mov edx,ds:vd_sectors+4
    mov cx,ds:vd_sector_size
    mov bx,ds:vd_max_req
    clc
;
    pop ds
    ret
InitVfs    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           ExitVfs
;
;       DESCRIPTION:    Exit VFS. Should not happen, since the disc is static
;
;       PARAMETERS:     BX           Disc selector
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ExitVfs   Proc far
    int 3
    ret
ExitVfs  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           GetVfsVendor
;
;       DESCRIPTION:    Get vendor
;
;       PARAMETERS:     BX           Disc selector
;                       ES:EDI       Vendor buffer
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetVfsVendor   Proc far
    push ds
    push eax
    push esi
    push edi
;
    mov ds,ebx
    mov esi,OFFSET vd_vendor

gvvLoop:
    lods byte ptr ds:[esi]
    stos byte ptr es:[edi]
    or al,al
    jnz gvvLoop
;
    pop edi
    pop esi
    pop eax
    pop ds
    ret
GetVfsVendor  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           GetBiosVfs
;
;       DESCRIPTION:    Get BIOS VFS parameters
;
;       PARAMETERS:     BX           Disc selector
;
;       RETURNS:        CY           No BIOS parameters
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetBiosVfs   Proc far
    stc
    ret
GetBiosVfs  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           ReadVfs
;
;       DESCRIPTION:    Read sectors
;
;       PARAMETERS:     BX          Disc selector
;                       ECX         Sector count
;                       EDX:EAX     Start sector
;                       ES:EDI      Physical entries
;
;       RETURNS:        NC          OK
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ReadVfs      Proc far
    push ds
    push es
    push fs
    push gs
    pushad
;
    movzx ebx,bx
    mov esi,SEG data
    mov ds,esi
    mov esi,es
    call NvmeVfsRead
    cmp eax,1
;
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
ReadVfs  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           WriteVfs
;
;       DESCRIPTION:    Write sectors
;
;       PARAMETERS:     BX          Disc selector
;                       ECX         Sector count
;                       EDX:EAX     Start sector
;                       ES:EDI      Physical entries
;
;       RETURNS:        NC          OK
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

WriteVfs      Proc far
    push ds
    push es
    push fs
    push gs
    pushad
;
    movzx ebx,bx
    mov esi,SEG data
    mov ds,esi
    mov esi,es
    call NvmeVfsWrite
    cmp eax,1
;
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
WriteVfs  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           IsStaticVfs
;
;       DESCRIPTION:    Check for static disc
;
;       RETURNS:        NC          Static
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

IsStaticVfs      Proc far
    clc
    ret
IsStaticVfs      Endp

; must match vfs_table_struc in vfs.inc

vfs_tab:
vfs00   DD OFFSET InitVfs,        DD SEG _TEXT
vfs01   DD OFFSET GetVfsVendor,   DD SEG _TEXT
vfs02   DD OFFSET ExitVfs,        DD SEG _TEXT
vfs03   DD OFFSET GetBiosVfs,     DD SEG _TEXT
vfs04   DD OFFSET ReadVfs,        DD SEG _TEXT
vfs05   DD OFFSET WriteVfs,       DD SEG _TEXT
vfs06   DD OFFSET IsStaticVfs,    DD SEG _TEXT

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       NAME:           NvmeStartVfs
;
;       DESCRIPTION:    Start VFS server for a disc
;
;       PARAMETERS:     EBX         Disc selector
;                       EDX:EAX     Server name
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public NvmeStartVfs

NvmeStartVfs  Proc near
    push ds
    push es
    push fs
    push gs
    pushad
;
    mov es,edx
    mov edi,eax
    mov eax,cs
    mov ds,eax
    mov esi,OFFSET vfs_tab
    StartVfs
;
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
NvmeStartVfs  Endp

_TEXT   ENDS

    END
