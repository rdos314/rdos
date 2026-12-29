;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
; RDOS operating system
; Copyright (C) 1988-2025, Leif Ekblad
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
; FILEMAP.ASM
; File mapping in user space
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

INCLUDE ..\user.def
INCLUDE ..\os.def
INCLUDE ..\user.inc
INCLUDE ..\os.inc
INCLUDE ..\driver.def
INCLUDE ..\os\system.def
INCLUDE ..\os\blk.inc
INCLUDE ..\hint.inc
include ..\handle.inc
INCLUDE ..\filemap.inc
INCLUDE ..\os\exec.def
include vfs.inc
include vfsmsg.inc
include vfsfile.inc

SYS_BITMAP_COUNT      = SYS_HANDLE_COUNT SHR 5

PROC_HANDLE_COUNT     = 64
PROC_BITMAP_COUNT     = PROC_HANDLE_COUNT SHR 5

  REQ_READ = 1
  REQ_FREE = 2
  REQ_CLOSE = 3
  REQ_COMPLETED = 4
  REQ_MAP = 5
  REQ_SIZE = 6
  REQ_GROW = 7
  REQ_UPDATE = 8
  REQ_DELETE = 9

    .386p

file_handle_seg     STRUC

fh_base       handle_header <>

fh_sel        DW ?
fh_handle     DW ?

file_handle_seg     ENDS

KRE_DONE = 0
KRE_DISABLED = 1

kernel_req_entry  STRUC

kre_pos           DD ?,?
kre_size          DD ?
kre_phys_arr      DD ?
kre_block_arr     DD ?
kre_req_size      DD ?
kre_pages         DW ?
kre_usage         DW ?
kre_flags         DW ?

kernel_req_entry  ENDS

kernel_wait_entry  STRUC

kwe_next          DD ?
kwe_pos           DD ?,?
kwe_thread        DW ?

kernel_wait_entry  ENDS

;
; must be 4 bytes!
;

proc_entry  STRUC

pe_proc_sel       DW ?
pe_map_sel        DW ?

proc_entry  ENDS

kernel_file       STRUC

kf_blk                   blk_header <>

kf_entry_section         section_typ <>

kf_ref_count             DW ?
kf_kernel_sel            DW ?
kf_proc_bitmap           DD PROC_BITMAP_COUNT DUP(?)
kf_proc_arr              DD PROC_HANDLE_COUNT DUP(?)
kf_sel_arr               DW PROC_HANDLE_COUNT DUP(?)

kf_info_phys      DD ?,?
kf_info_linear    DD ?
kf_sector_size    DW ?
kf_section        section_typ <>
kf_update_section section_typ <>
kf_part_sel       DW ?
kf_req_sync       DW ?
kf_wait_thread    DW ?
kf_wr_ptr         DW ?
kf_serv_handle    DD ?
kf_wait_list      DD ?

kf_wr_base        DD ?,?
kf_wr_size        DD ?

kf_req_count      DD ?
kf_wait_count     DD ?
kf_block_count    DD ?
kf_phys_count     DD ?

kf_sorted_arr     DB 256 DUP(?)
kf_handle_arr     DD 256 DUP(?)

kernel_file       ENDS

process_file   STRUC

pf_ref_count     DW ?
pf_index         DD ?

pf_flat_base     DD ?
pf_map_linear    DD ?
pf_map_sel       DW ?
pf_prog_sel      DW ?
pf_file_sel      DW ?
pf_handle        DW ?
pf_ref_count     DW ?
pf_section       section_typ <>
pf_free_count    DB ?
pf_unlink_count  DB ?
pf_check         DW ?
pf_src_arr       DD 240 DUP(?)
pf_ref_arr       DB 240 DUP(?)
pf_disabled_arr  DB 240 DUP(?)
pf_free_arr      DB 240 DUP(?)
pf_unlink_arr    DB 240 DUP(?)

process_file   ENDS


handle_file   STRUC

hf_base          handle_user_interface <>
hf_user_handle   DD ?
hf_proc_index    DD ?
hf_proc_sel      DW ?
hf_file_sel      DW ?
hf_temp_pos      DD ?,?

handle_file   ENDS


kernel_file_map  STRUC

kfm_map           file_map <>

kfm_usage         DW ?
kfm_free_count    DB ?
kfm_unlink_count  DB ?
kfm_src_arr       DD 240 DUP(?)
kfm_ref_arr       DB 240 DUP(?)
kfm_disabled_arr  DB 240 DUP(?)
kfm_free_arr      DB 240 DUP(?)
kfm_unlink_arr    DB 240 DUP(?)

kernel_file_map  ENDS

handle_kernel_file  STRUC

hkf_base         handle_kernel_interface <>

hkf_map_linear   DD ?
hkf_map_sel      DW ?

handle_kernel_file  ENDS

data    SEGMENT byte public 'DATA'

sys_section       section_typ <>
sys_handle_arr    DW SYS_HANDLE_COUNT DUP(?)

data    ENDS

code    SEGMENT byte public 'CODE'

    assume cs:code

    extern AllocateMsg:near
    extern RunMsg:near
    extern PostMsg:near
    extern IsBlockCached:near
    extern BlockToBuf:near
    extern DisableBuf:near
    extern GetDrivePart:near
    extern GetPathDrive:near
    extern GetRelDir:near
    extern FileHandleToPartFs:near
    extern VfsRead:near
    extern VfsWrite:near
    extern KernelRead:near
    extern KernelWrite:near
    extern UpdateWrBitmap:near

    extern InitKernelObj:near
    extern InitHandleObj:near
    extern VfsFileToHandle:near

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CheckServ
;
;       DESCRIPTION:    Check server block consistency
;
;       PARAMETERS:     BX             Kernel file sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CheckServ   Proc near
    push ds
    pushad
;
    xor eax,eax
    xor edx,edx
;
    mov ds,bx
    mov ecx,ds:kf_req_count
    or ecx,ecx
    jz csdDone
;
    mov esi,OFFSET kf_sorted_arr

csdLoop:
    movzx ebx,ds:[esi]
    cmp bl,-1
    jne csdCheck
;
    int 3
    jmp csdDone

csdCheck:
    mov ebx,ds:[4*ebx].kf_handle_arr
    mov edi,ds:[ebx].kre_pos
    mov ebp,ds:[ebx].kre_pos+4
    sub edi,eax
    mov ebp,edx
    jnc csdNext
;
    int 3
    jmp csdDone

csdNext:
    mov eax,ds:[ebx].kre_pos
    mov edx,ds:[ebx].kre_pos+4
    add eax,ds:[ebx].kre_size
    adc edx,0
;
    inc esi
    loop csdLoop

csdDone:
    popad
    pop ds
    ret
CheckServ   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           BlockToPhys
;
;       DESCRIPTION:    Convert block to phys
;
;       PARAMETERS:     ES                 Serv flat sel
;                       EDX:EAX            Sector
;
;       RETURNS:        EDX:EAX            Physical address
;                       ESI                Block ptr
;                       
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

BlockToPhys  Proc near
    call BlockToBuf
    jc btpDone
;
    test es:[esi].vfsp_flags,VFS_PHYS_VALID
    stc
    jz btpDone
;
    and eax,7
    shl eax,9
    mov edx,es:[esi]
    and dx,0F000h
    or eax,edx
    movzx edx,word ptr es:[esi+4]
    clc

btpDone:
    ret
BlockToPhys  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GetFileDebugInfo
;
;       DESCRIPTION:    Get file info
;
;       PARAMETERS:     DS             File sel
;
;       RETURNS:        EAX            Req count
;                       EBX            Wait count
;                       ECX            Block count
;                       EDX            Phys count
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public GetFileDebugInfo

GetFileDebugInfo    Proc near
    mov eax,ds:kf_req_count
    mov ebx,ds:kf_wait_count
    mov ecx,ds:kf_block_count
    mov edx,ds:kf_phys_count
    ret
GetFileDebugInfo   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CreateFileSel
;
;       DESCRIPTION:    Create file selector
;
;       PARAMETERS:     EBX            Serv handle
;                       EDX            File info linear
;                       DI             Sector size
;
;       RETURNS:        NC
;                         AX           File sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public CreateFileSel

CreateFileSel   Proc near
    push ds
    push es
    push ebx
    push ecx
    push edx
    push esi
    push edi
;
    mov esi,SIZE kernel_file
    mov ax,8
    CreateBlk
;
    push es
    push edi
;
    mov eax,ds
    mov es,eax
;
    mov edi,OFFSET kf_proc_arr
    xor eax,eax
    mov ecx,PROC_HANDLE_COUNT
    rep stosd
;
    mov edi,OFFSET kf_sel_arr
    xor eax,eax
    mov ecx,PROC_HANDLE_COUNT
    rep stosw
;
    mov edi,OFFSET kf_proc_bitmap
    xor eax,eax
    mov ecx,SYS_BITMAP_COUNT
    rep stosd
;
    pop edi
    pop es
;
    mov ds:kf_kernel_sel,0
    mov ds:kf_ref_count,0
    InitSection ds:kf_entry_section
    InitSection ds:kf_section
    InitSection ds:kf_update_section
    mov ds:kf_sector_size,di
    mov ds:kf_part_sel,fs
    mov ds:kf_serv_handle,ebx
    mov ds:kf_wait_list,0
    mov ds:kf_req_sync,0
    mov ds:kf_wr_size,0

    mov ds:kf_req_count,0
    mov ds:kf_wait_count,0
    mov ds:kf_block_count,0
    mov ds:kf_phys_count,0
    mov ds:kf_wr_ptr,0
;
    mov ecx,256
    mov edi,OFFSET kf_handle_arr
    mov eax,-1

cfHandleInit:
    mov ds:[edi],eax
    add edi,4
    loop cfHandleInit
;
    mov ecx,256
    mov edi,OFFSET kf_sorted_arr
    mov eax,-1

cfSortedInit:
    mov ds:[edi],al
    inc edi
    loop cfSortedInit
;
    GetPageEntry
    or ax,800h
    SetPageEntry
;
    push eax
    mov eax,1000h
    AllocateBigLinear
    pop eax
;
    and ax,NOT 800h
    SetPageEntry
;
    and ax,0F000h
    mov ds:kf_info_phys,eax
    mov ds:kf_info_phys+4,ebx
    mov ds:kf_info_linear,edx
;
    mov ax,ds
;
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop es
    pop ds
    ret
CreateFileSel   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GetFileSel
;
;       DESCRIPTION:    Get file selector
;
;       PARAMETERS:     EBX            File handle
;
;       RETURNS:        NC
;                         AX           File sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetFileSel      Proc near
    push fs
;
    call FileHandleToPartFs
    jc gfsDone
;
    cmp bx,MAX_VFS_FILE_COUNT    
    cmc
    jc gfsDone
;
    movzx eax,bx
    dec eax
    shl eax,2
    mov ax,fs:[eax].vfsp_file_arr.ff_sel
    or ax,ax
    stc
    je gfsDone
;
    clc

gfsDone:
    pop fs
    ret
GetFileSel     Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CloseFileObj
;
;       DESCRIPTION:    Close file obj
;
;       PARAMETERS:     DS              File sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CloseFileObj   Proc near
    push ds
    push es
    push fs
    pushad
;
    mov eax,ds
    call RemoveSysArr
;
    mov ebx,REQ_CLOSE
    call AddReq
;
    mov ebx,ds:kf_serv_handle
    mov fs,ds:kf_part_sel
    mov ds,fs:vfsp_disc_sel
    call AllocateMsg
    jc cfoDone
;
    mov eax,VFS_CLOSE_FILE
    call RunMsg

cfoDone:
    popad
    pop fs
    pop es
    pop ds
    ret
CloseFileObj   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UpdateFileSel
;
;       DESCRIPTION:    Update file selector
;
;       PARAMETERS:     FS             Part sel
                        AX             Sys interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public UpdateFileSel

UpdateFileSel   Proc near
    push ds
    push es
    pushad
;
    mov ds,eax
    EnterSection ds:kf_entry_section
;
    mov eax,flat_sel
    mov es,eax
;
    mov ecx,PROC_BITMAP_COUNT  
    mov esi,OFFSET kf_proc_bitmap
    mov edi,OFFSET kf_proc_arr

ufsLoop:
    mov eax,ds:[esi]
    or eax,eax
    jz ufsNext
;
    push ecx
    mov ecx,32

ufseLoop:
    mov edx,ds:[edi]
    or edx,edx
    jz ufseNext
;
    mov es:[edx].pf_check,1
;
    mov edx,es:[edx].pf_map_linear
    mov es:[edx].fm_update,1

ufseNext:
    add edi,4
    loop ufseLoop
;
    pop ecx
    jmp ufsCont

ufsNext:
    add edi,4*32

ufsCont:
    add esi,4
    loop ufsLoop

ufsKernel:
    mov bx,ds:kf_kernel_sel
    or bx,bx
    jz ufsDone
;
    mov es,ebx
    mov es,es:hkf_map_sel
    mov es,ebx
    mov es:fm_update,1

ufsDone:
    LeaveSection ds:kf_entry_section
;
    popad
    pop es
    pop ds
    ret
UpdateFileSel   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CloseFileSel
;
;       DESCRIPTION:    Close file selector
;
;       PARAMETERS:     FS             Part sel
;                       AX             Sys interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public CloseFileSel

CloseFileSel   Proc near
    push ds
    push ecx
    push edx
;
    mov ds,ax
    mov edx,ds:kf_info_linear
    mov ecx,1000h
    FreeLinear
;
    DeleteBlk
;
    pop edx
    pop ecx
    pop ds
    ret
CloseFileSel   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;       NAME:           IsFileOpen
;
;       DESCRIPTION:    Check if file is open
;
;       PARAMETERS:     DS             File sel
;       
;       RETURNS:        CY             Open
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public IsFileOpen

IsFileOpen   Proc near
    EnterSection ds:kf_entry_section
    cmp ds:kf_ref_count,1
    cmc
    LeaveSection ds:kf_entry_section
    ret
IsFileOpen   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           AddFileReq
;
;       DESCRIPTION:    Serv add VFS file req
;
;       PARAMETERS:     FS             Part sel
;                       EBX            File handle
;                       ESI            Req index
;                       EDX:EAX        File pos
;                       ECX            Sector count
;
;       RETURNS:        ECX            Mapped sector count
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public AddFileReq

AddFileReq   Proc near
    push ds
    push es
    push eax
    push ebx
    push edx
    push esi
    push edi
    push ebp
;
    mov di,flat_sel
    mov es,edi
;
    movzx edi,bx
    dec edi
    shl edi,2
    mov di,fs:[edi].vfsp_file_arr.ff_sel
    or di,di
    stc
    je afrDone
;
    or esi,esi
    stc
    jz afrDone
;
    mov ds,edi
    EnterSection ds:kf_section
;
    push eax
    push edx
;
    mov edi,ds:kf_info_linear
    mov eax,es:[edi].fi_bytes_per_sector       
    mul ecx
    mov ecx,eax
;
    pop edx
    pop eax
;
    push eax
    push ebx
    push edx
    push esi
;
    mov ebx,eax
    mov esi,edx
    mov eax,es:[edi].fi_fs_size
    mov edx,es:[edi].fi_fs_size+4
    sub eax,ebx
    sbb edx,esi
    jnc afrLower
;
    int 3
    xor ecx,ecx
    jmp afrRecalc

afrLower:
    or edx,edx
    jnz afrRecalc
;
    cmp eax,ecx
    jae afrRecalc
;
    mov ecx,eax

afrRecalc:
    mov eax,ecx
    xor edx,edx
    div es:[edi].fi_bytes_per_sector
    mov ecx,eax
;
    pop esi
    pop edx
    pop ebx
    pop eax
;
    push ecx
;
    or ecx,ecx
    stc
    jz afrLeave
;
    dec esi
;
    push ecx
    push edx
;
    inc ds:kf_req_count
    mov cx,SIZE kernel_req_entry
    AllocateBlk
    mov ds:[4*esi].kf_handle_arr,edx
    mov edi,edx
;
    pop edx
    pop ecx
;
    mov ds:[edi].kre_pos,eax
    mov ds:[edi].kre_pos+4,edx
    mov ds:[edi].kre_pages,0
    mov ds:[edi].kre_phys_arr,0
    mov ds:[edi].kre_block_arr,0
    mov ds:[edi].kre_usage,0
;
    push ds
    mov ds,fs:vfsp_disc_sel
    movzx eax,ds:vfs_bytes_per_sector
    pop ds
    mul ecx
    mov ds:[edi].kre_size,eax
    mov ds:[edi].kre_flags,0
;
    mov ebx,OFFSET kf_sorted_arr
    mov ebp,ds:kf_req_count
    sub ebp,1
    jbe afrInsert
 
afrFind:
    movzx ecx,byte ptr ds:[ebx]
    mov ecx,ds:[4*ecx].kf_handle_arr
    mov eax,ds:[edi].kre_pos
    mov edx,ds:[edi].kre_pos+4
    sub eax,ds:[ecx].kre_pos
    sbb edx,ds:[ecx].kre_pos+4
    jb afrInsert
;
    inc ebx
    sub ebp,1
    jnz afrFind

afrInsert:
    sub ebx,OFFSET kf_sorted_arr
    mov eax,ebx
    mov ecx,ds:kf_req_count
    dec ecx
    sub ecx,eax
;
    mov ebx,esi
    lea esi,[eax+ecx].kf_sorted_arr
    mov edi,esi
    dec esi
    or ecx,ecx
    jz afrSave

afrMove:
    mov al,ds:[esi]
    mov ds:[edi],al
    dec esi
    dec edi
    loop afrMove

afrSave:
    mov ds:[edi],bl
    clc

afrLeave:
    pop ecx
    LeaveSection ds:kf_section

afrDone:
    pop ebp
    pop edi
    pop esi
    pop edx
    pop ebx
    pop eax
    pop es
    pop ds
    ret
AddFileReq   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           FindReq
;
;       DESCRIPTION:    Find a req. Section must be taken!
;
;       PARAMETERS:     DS             Sys interface
;                       EDX:EAX        Position
;
;       RETURNS:        EBX            Req id
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

FindReq     Proc near
    push ecx
    push esi
    push edi
    push ebp
;
;    mov bx,ds
;    call CheckServ
;
    mov ebp,ds:kf_req_count
    or ebp,ebp
    stc
    jz frDone
;
    mov ebx,OFFSET kf_sorted_arr
 
frLoop:
    movzx ecx,byte ptr ds:[ebx]
    mov esi,eax
    mov edi,edx
    mov ecx,ds:[4*ecx].kf_handle_arr
    sub esi,ds:[ecx].kre_pos
    sbb edi,ds:[ecx].kre_pos+4
    jb frDone
    jnz frNext
;
    cmp esi,ds:[ecx].kre_size
    jae frNext
;
    movzx ebx,byte ptr ds:[ebx]
    clc
    jmp frDone

frNext:
    inc ebx
    sub ebp,1
    jnz frLoop
;
    stc

frDone:
    pop ebp
    pop edi
    pop esi
    pop ecx
    ret
FindReq  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           AddWaitReq
;
;       DESCRIPTION:    Add wait req. Section must be taken!
;
;       PARAMETERS:     DS             Sys interface
;                       EDX:EAX        Position
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

AddWaitReq      Proc near
    push ecx
    push esi
;
    push eax
    push edx
;
    inc ds:kf_wait_count
    ClearSignal
    mov cx,SIZE kernel_wait_entry
    AllocateBlk
    mov esi,edx
;
    GetThread
    mov ds:[esi].kwe_thread,ax
;
    pop edx
    pop eax
;
    mov ds:[esi].kwe_pos,eax
    mov ds:[esi].kwe_pos+4,edx
;
    mov ecx,ds:kf_wait_list
    mov ds:[esi].kwe_next,ecx
    mov ds:kf_wait_list,esi
;
    pop esi
    pop ecx
    ret
AddWaitReq  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           AddReq
;
;       DESCRIPTION:    Add req
;
;       PARAMETERS:     DS             Sys interface
;                       EBX            OP
;                       EDX:EAX        Par64
;                       ECX            Par32
;
;       RETURNS:        CY             No server
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

AddReq     Proc near
    push ds
    push es
    push ebx
    push esi
    push edi
;
    mov edi,ds:kf_serv_handle
    mov ds,ds:kf_part_sel

arRetry:
    EnterSection ds:vfsp_io_section
;
    push eax
    mov ax,ds:vfsp_io_sel
    or ax,ax
    jz arNoServer
;
    mov es,eax
    movzx esi,ds:vfsp_io_wr_ptr
    mov ax,es:[esi].fqe_op
    or ax,ax
    pop eax
    jz arRoom
;
    LeaveSection ds:vfsp_io_section
;
    push eax
    mov ax,25
    WaitMilliSec
    pop eax
    jmp arRetry

arNoServer:
    pop eax
    LeaveSection ds:vfsp_io_section
    stc
    jmp arExit
 
arRoom:
    mov es:[esi].fqe_p64,eax
    mov es:[esi].fqe_p64+4,edx
    mov es:[esi].fqe_p32,ecx
    mov es:[esi].fqe_handle,di
    mov es:[esi].fqe_op,bx
    add si,10h
    and si,0FFFh
    mov ds:vfsp_io_wr_ptr,si
;
    mov bx,ds:vfsp_io_thread
    or bx,bx
    jz arDone
;
    Signal

arDone:
    LeaveSection ds:vfsp_io_section
    clc

arExit:
    pop edi
    pop esi
    pop ebx
    pop es
    pop ds
    ret
AddReq     Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SendDerefReq
;
;       DESCRIPTION:    Send deref req
;
;       PARAMETERS:     DS             Sys interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SendDerefReq     Proc near
    push ds
    push es
    push fs
    pushad
;
    mov ebx,ds:kf_serv_handle
    mov fs,ds:kf_part_sel
    mov ds,fs:vfsp_disc_sel
    call AllocateMsg
    jc sdrDone
;
    mov eax,VFS_DEREF_FILE
    call RunMsg

sdrDone:
    popad
    pop fs
    pop es
    pop ds
    ret
SendDerefReq     Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CalcPageCount
;
;       DESCRIPTION:    Calculate page count
;
;       PARAMETERS:     FS                 Part sel
;                       ECX                Buffered blocks
;                       GS:ESI             Block array
;
;       RETURNS:        AX                 Page count
;                       ECX                Used blocks
;                       
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CalcPageCount  Proc near
    push ebx
    push esi
;
    push ecx
;
    xor ebx,ebx
    or ecx,ecx
    clc
    jz cpcDone
;
    inc ebx

cpcLoop:
    sub ecx,1
    jz cpcDone
;
    add esi,8
    mov eax,gs:[esi]
    test al,7
    jnz cpcLoop
;
    inc ebx
    cmp ebx,1FFFh
    jne cpcLoop

cpcDone:
    mov eax,ecx
    pop ecx
    sub ecx,eax
    mov eax,ebx
;
    pop esi
    pop ebx
    ret
CalcPageCount  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SetupReadReq
;
;       DESCRIPTION:    Setup read req
;
;       PARAMETERS:     DS                 Sys interface
;                       EBX                Req id
;                       AX                 Pages
;                       ECX                Blocks
;                       
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SetupReadReq   Proc near
    push eax
    push ebx
    push ecx
    push edx
;
    shl ecx,9
    mov ebx,ds:[4*ebx].kf_handle_arr
    mov ds:[ebx].kre_req_size,ecx
    mov ds:[ebx].kre_pages,ax
    mov cx,ax
;
    inc ds:kf_phys_count
    shl cx,3
    AllocateBlk
    mov ds:[ebx].kre_phys_arr,edx
;
    inc ds:kf_block_count
    movzx eax,cx
    AllocateBigServ
    mov ds:[ebx].kre_block_arr,edx
;
    pop edx
    pop ecx
    pop ebx
    pop eax
    ret
SetupReadReq  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           ProcessReadReq
;
;       DESCRIPTION:    Process read req
;
;       PARAMETERS:     DS                 Sys interface
;                       FS                 Part sel
;                       AX                 Pages needed
;                       EBX                Req id
;                       ECX                Buffered blocks
;                       GS:ESI             Sector array
;                       
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ProcessReadReq  Proc near
    push ds
    push es
    push fs
    pushad
;
    push ds
    mov ds,fs:vfsp_disc_sel
    mov ax,serv_flat_sel
    mov es,eax
    pop fs
;
    mov ebx,fs:[4*ebx].kf_handle_arr
    mov edi,fs:[ebx].kre_phys_arr
    mov ebp,fs:[ebx].kre_block_arr
    mov ebx,esi
;
    mov eax,gs:[ebx]
    mov edx,gs:[ebx+4]
    call BlockToPhys
    jnc prrSave
    jmp prrDone

prrLoop:
    sub ecx,1
    jz prrDone
;
    add ebx,8
    mov eax,gs:[ebx]
    test al,7
    jnz prrLoop
;
    mov edx,gs:[ebx+4]
    call BlockToPhys
    jc prrDone

prrSave:
    mov fs:[edi],eax
    mov fs:[edi+4],edx
    add edi,8
;
    mov eax,gs:[ebx]
    mov edx,gs:[ebx+4]
    mov es:[ebp],eax
    mov es:[ebp+4],edx
    add ebp,8
    jmp prrLoop

prrDone:
    popad
    pop fs
    pop es
    pop ds
    ret
ProcessReadReq  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SignalReadReq
;
;       DESCRIPTION:    Signal read req done
;
;       PARAMETERS:     DS                 Sys interface
;                       EDX:EAX            Position
;                       ECX                Size
;                       
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SignalReadReq  Proc near
    push ebx
    push ecx
    push esi
    push edi
    push ebp
;
    xor esi,esi
    xchg esi,ds:kf_wait_list
    
srrLoop:
    or esi,esi
    jz srrDone
;
    mov edi,ds:[esi].kwe_pos
    mov ebp,ds:[esi].kwe_pos+4
    sub edi,eax
    sbb ebp,edx
    jc srrSkip
;
    or ebp,ebp
    jnz srrSkip
;
    cmp edi,ecx
    jae srrSkip
;
    mov bx,ds:[esi].kwe_thread
    Signal
;
    push ecx
    push edx
;
    mov edx,esi
    dec ds:kf_wait_count
    mov cx,SIZE kernel_wait_entry
    FreeBlk
;
    pop edx
    pop ecx
    jmp srrNext

srrSkip:
    mov ebp,ds:[esi].kwe_next
    mov edi,ds:kf_wait_list
    mov ds:[esi].kwe_next,edi
    mov ds:kf_wait_list,esi
    mov esi,ebp
    jmp srrLoop

srrNext:
    mov esi,ds:[esi].kwe_next
    jmp srrLoop

srrDone:
    pop ebp
    pop edi
    pop esi
    pop ecx
    pop ebx
    ret
SignalReadReq  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           WaitForReq
;
;       DESCRIPTION:    Wait for req
;
;       PARAMETERS:     FS             Proc interface
;                       GS             Sys interface
;                       EDX:EAX        Req position
;
;       RETURNS:        EBX            Req id
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

WaitForReq      Proc near
    push ds
    push esi
    push edi
;
    mov esi,gs
    mov ds,esi
;
    EnterSection ds:kf_section
    call FindReq
    jnc wfrCheck
;
    call AddWaitReq
    LeaveSection ds:kf_section
;
    mov ebx,REQ_READ
    call AddReq
    call UpdateMap

wfrWait:
    call IsFileStopped
    jc wfrDone
;
    WaitForSignal
;
    EnterSection ds:kf_section
    call FindReq
    jnc wfrCheck
;
    LeaveSection ds:kf_section
;
    push eax
    mov ax,20
    WaitMilliSec
    pop eax
    stc
    jmp wfrDone

wfrCheck:
    mov esi,ds:[4*ebx].kf_handle_arr
    mov esi,ds:[esi].kre_phys_arr
    or esi,esi
    jnz wfrLock
;
    call AddWaitReq
    LeaveSection ds:kf_section
    jmp wfrWait

wfrLock:
    mov esi,ds:[4*ebx].kf_handle_arr
;
    mov di,ds:[esi].kre_usage
    inc di
    mov ds:[esi].kre_usage,di
    sub di,1
    LeaveSection ds:kf_section
    clc
    jnz wfrDone
;
    push ebx
    mov cx,bx
    mov bx,REQ_MAP
    call AddReq
    pop ebx
    clc
    jmp wfrDone

wfrLeave:
    LeaveSection ds:kf_section

wfrDone:
    pop edi
    pop esi
    pop ds
    ret
WaitForReq    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           WaitForGrow
;
;       DESCRIPTION:    Wait for grow
;
;       PARAMETERS:     FS             Proc interface
;                       GS             Sys interface
;                       EDX:EAX        Req position
;                       ECX            Increase
;
;       RETURNS:        EBX            Req id
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

WaitForGrow      Proc near
    push ds
    push esi
    push edi
;
    mov esi,gs
    mov ds,esi
;
    push eax
    push edx
;
    add eax,ecx
    adc edx,0
;
    mov ebx,REQ_GROW
    call AddReq
;
    pop edx
    pop eax
;
    EnterSection ds:kf_section
    call FindReq
    jnc wfgCheck
;
    call AddWaitReq
    LeaveSection ds:kf_section
;
    call UpdateMap

wfgWait:
    call IsFileStopped
    jc wfgDone
;
    WaitForSignal
;
    EnterSection ds:kf_section
    call FindReq
    jnc wfgCheck
;
    LeaveSection ds:kf_section
;
    push eax
    mov ax,20
    WaitMilliSec
    pop eax
    stc
    jmp wfgDone

wfgCheck:
    mov esi,ds:[4*ebx].kf_handle_arr
    mov esi,ds:[esi].kre_phys_arr
    or esi,esi
    jnz wfgLock
;
    call AddWaitReq
    LeaveSection ds:kf_section
    jmp wfgWait

wfgLock:
    mov esi,ds:[4*ebx].kf_handle_arr
;
    mov di,ds:[esi].kre_usage
    inc di
    mov ds:[esi].kre_usage,di
    sub di,1
    LeaveSection ds:kf_section
    clc
    jnz wfgDone
;
    push ebx
    mov cx,bx
    mov bx,REQ_MAP
    call AddReq
    pop ebx
    clc
    jmp wfgDone

wfgLeave:
    LeaveSection ds:kf_section

wfgDone:
    pop edi
    pop esi
    pop ds
    ret
WaitForGrow    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           FreeReq
;
;       DESCRIPTION:    Free req
;
;       PARAMETERS:     DS             Sys interface
;                       EBX            Req id
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

FreeReq      Proc near
    push eax
    push ebx
    push ecx
    push edx
    push esi
;
    EnterSection ds:kf_section
;
    mov esi,ds:[4*ebx].kf_handle_arr
    sub ds:[esi].kre_usage,1
    jnz frLeave
;
    mov al,bl
    mov esi,OFFSET kf_sorted_arr
    mov ecx,ds:kf_req_count

frFind:
    cmp al,ds:[esi]
    je frMove
;
    inc esi
    loop frFind
;
    jmp frLeave

frMove:
    mov al,ds:[esi+1]
    mov ds:[esi],al
    inc esi
    loop frMove
;
    dec ds:kf_req_count
    LeaveSection ds:kf_section
;
    EnterSection ds:kf_update_section
    xor ecx,ecx
    xchg ecx,ds:kf_wr_size
    or ecx,ecx
    jz frWrDone
;
    push ebx
    mov eax,ds:kf_wr_base
    mov edx,ds:kf_wr_base+4
    mov ebx,REQ_UPDATE
    call AddReq
    pop ebx

frWrDone:
    LeaveSection ds:kf_update_section
;
    push ebx
    mov cx,bx
    mov ebx,REQ_FREE
    call AddReq
    pop ebx
    jmp frEnd

frLeave:
    LeaveSection ds:kf_section

frEnd:
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop eax
    ret
FreeReq      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UpdateFile
;
;       DESCRIPTION:    Update file
;
;       PARAMETERS:     DS             Sys interface
;                       EDX:EAX        Position
;                       ECX            Size
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

UpdateFile      Proc near
    push ebx
    push esi
;
    EnterSection ds:kf_update_section
;
    mov ebx,ds:kf_wr_size
    or ebx,ebx
    jz ufNew

ufAdd:
    push eax
    push edx
;
    sub eax,ebx
    sbb edx,0
    cmp eax,ds:kf_wr_base
    jne ufSend
;
    cmp edx,ds:kf_wr_base+4
    jne ufSend
;
    pop edx
    pop eax
    add ds:kf_wr_size,ecx    
    jmp ufLeave

ufSend:
    push ecx
    mov eax,ds:kf_wr_base
    mov edx,ds:kf_wr_base+4
    mov ecx,ds:kf_wr_size
    mov ebx,REQ_UPDATE
    call AddReq
    pop ecx
;
    pop edx
    pop eax

ufNew:
    mov ds:kf_wr_base,eax
    mov ds:kf_wr_base+4,edx
    mov ds:kf_wr_size,ecx

ufLeave:
    LeaveSection ds:kf_update_section
;
    pop esi
    pop ebx
    ret
UpdateFile      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SendUpdate
;
;       DESCRIPTION:    Send update
;
;       PARAMETERS:     DS             Sys interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SendUpdate  Proc near
    push ecx
;
    EnterSection ds:kf_update_section
;
    xor ecx,ecx
    xchg ecx,ds:kf_wr_size
    or ecx,ecx
    jz suLeave
;
    push eax
    push ebx
    push edx
;
    mov eax,ds:kf_wr_base
    mov edx,ds:kf_wr_base+4
    mov ebx,REQ_UPDATE
    call AddReq
;
    pop edx
    pop ebx
    pop eax
    
suLeave:
    LeaveSection ds:kf_update_section
;
    pop ecx
    ret
SendUpdate  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           LockMap
;
;       DESCRIPTION:    Lock map
;
;       PARAMETERS:     DS             Proc interface
;                       ES             Proc map sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

LockMap     Proc near
    push es
    push eax
    push ebx
;
    mov ebx,es:fm_handle_ptr
    add ebx,OFFSET fh_futex
    mov ax,flat_data_sel
    mov es,eax
;    
    str ax
    cmp ax,es:[ebx].fs_owner
    jne lmLock
;
    inc es:[ebx].fs_counter
    jmp lmDone

lmLock:
    lock add es:[ebx].fs_val,1
    jc lmTake
;
    mov eax,1
    xchg ax,es:[ebx].fs_val
    cmp ax,-1
    jne lmBlock

lmTake:
    str ax
    mov es:[ebx].fs_owner,ax
    mov es:[ebx].fs_counter,1
    jmp lmDone

lmBlock:
    push edi
    mov edi,es:[ebx].fs_sect_name
    AcquireNamedFutex
    pop edi

lmDone:
    pop ebx
    pop eax
    pop es
    ret
LockMap     Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UnlockMap
;
;       DESCRIPTION:    Unlock map
;
;       PARAMETERS:     DS             Proc interface
;                       ES             Proc map sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

UnlockMap     Proc near
    push es
    push eax
    push ebx
;
    mov ebx,es:fm_handle_ptr
    add ebx,OFFSET fh_futex
    mov ax,flat_data_sel
    mov es,eax
;
    str ax
    cmp ax,es:[ebx].fs_owner
    jne umDone
;
    sub es:[ebx].fs_counter,1
    jnz umDone
;
    mov es:[ebx].fs_owner,0
    lock sub es:[ebx].fs_val,1
    jc umDone
;
    mov es:[ebx].fs_val,-1
    ReleaseFutex

umDone:
    pop ebx
    pop eax
    pop es
    ret
UnlockMap     Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           FindReadMap
;
;       DESCRIPTION:    Find a read map
;
;       PARAMETERS:     ES             Proc map sel
;                       EDX:EAX        Position
;
;       RETURNS:        EBX            Req offset
;                       ECX            Sort index
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

FindReadMap     Proc near
    push esi
    push edi
    push ebp
;
    mov ebp,es:fm_count
    or ebp,ebp
    stc
    jz frmDone
;
    mov ebx,OFFSET fm_sorted_arr
 
frmLoop:
    movzx ecx,byte ptr es:[ebx]
    shl ecx,4
    mov esi,eax
    mov edi,edx
    sub esi,es:[ecx].fm_entry_arr.fmb_pos
    sbb edi,es:[ecx].fm_entry_arr.fmb_pos+4
    jb frmDone
    jnz frmNext
;
    cmp esi,es:[ecx].fm_entry_arr.fmb_size
    jae frmNext
;
    xchg ebx,ecx
    clc
    jmp frmDone

frmNext:
    inc ebx
    sub ebp,1
    jnz frmLoop
;
    stc

frmDone:
    pop ebp
    pop edi
    pop esi
    ret
FindReadMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           AllocateMapEntry
;
;       DESCRIPTION:    Add read map entry
;
;       PARAMETERS:     DS             Proc interface
;                       ES             Proc map sel
;                       EDI            Req id            
;
;       RETURNS:        BX             Entry offset
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

AllocateMapEntry      Proc near
    movzx ebx,ds:pf_free_count
    or bx,bx
    stc
    je ameDone
;
    inc es:fm_count
    dec bx
    mov ds:pf_free_count,bl
    mov bl,ds:[bx].pf_free_arr
    mov ds:[ebx].pf_ref_arr,1
    mov ds:[4*ebx].pf_src_arr,edi
    shl bx,4
    add bx,OFFSET fm_entry_arr
    clc

ameDone:
    ret
AllocateMapEntry      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           MapEntry
;
;       DESCRIPTION:    Map entry
;
;       PARAMETERS:     DS             Proc interface
;                       ES             Proc map sel
;                       GS:ESI         Physical address buffer
;                       BX             Entry offset
;                       ECX            Pages
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

MapEntry      Proc near
    push eax
    push ecx
    push edx
    push edi
;
    mov eax,ecx
    shl eax,12
    AllocateLocalLinear
;
    push ebx
    push edx
    push esi
;
    mov eax,gs:[esi]
    test eax,0FFFh
    jz meUser

meKernel:
    mov di,803h
    jmp meLoop

meUser:
    mov di,807h

meLoop:
    mov eax,gs:[esi]
    mov ebx,gs:[esi+4]
    and ax,0F000h
    or ax,di
    SetPageEntry
;
    add edx,1000h
    add esi,8
    loop meLoop
;
    pop esi
    pop edx
    pop ebx
;
    sub edx,ds:pf_flat_base
    mov eax,gs:[esi]
    and ax,0FFFh
    or dx,ax
    mov es:[ebx].fmb_base,edx
;
    pop edi
    pop edx
    pop ecx
    pop eax
    ret
MapEntry      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           AddReadMap
;
;       DESCRIPTION:    Add read map
;
;       PARAMETERS:     DS             Proc interface
;                       ES             Proc map sel
;                       BX             Entry offset
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

AddReadMap      Proc near
    pushad
;
    movzx esi,bx
    mov ebx,OFFSET fm_sorted_arr
    mov ebp,es:fm_count
    sub ebp,1
    jbe armInsert
 
armFind:
    movzx ecx,byte ptr es:[ebx]
    shl ecx,4
    mov eax,es:[esi].fmb_pos
    mov edx,es:[esi].fmb_pos+4
    sub eax,es:[ecx].fm_entry_arr.fmb_pos
    sbb edx,es:[ecx].fm_entry_arr.fmb_pos+4
    jb armInsert
    jnz armNext
;
    cmp eax,ds:[ecx].fm_entry_arr.fmb_size
    jb armInsert

armNext:
    inc ebx
    sub ebp,1
    jnz armFind

armInsert:
    sub ebx,OFFSET fm_sorted_arr
    mov eax,ebx
    mov ecx,es:fm_count
    dec ecx
    sub ecx,eax
;
    mov ebx,esi
    sub ebx,OFFSET fm_entry_arr
    shr ebx,4
    lea esi,[eax+ecx].fm_sorted_arr
    mov edi,esi
    dec esi
    or ecx,ecx
    jz armSave

armMove:
    mov al,es:[esi]
    mov es:[edi],al
    dec esi
    dec edi
    loop armMove

armSave:
    mov es:[edi],bl
    clc

armDone:
    popad
    ret
AddReadMap      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           FreeMap
;
;       DESCRIPTION:    Free map
;
;       PARAMETERS:     DS             Proc interface
;                       ES             Proc map sel
;                       BX             Sorted index
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

FreeMap  Proc near
    push eax
    push ebx
    push ecx
    push edx
    push esi
;
    movzx ebx,bx
    mov ecx,es:fm_count
    sub ecx,ebx
    inc ecx
    mov al,es:[ebx]

fmLoop:
    mov ah,es:[ebx+1]
    mov es:[ebx],ah
    inc ebx
    loop fmLoop
;
    dec es:fm_count
    movzx bx,ds:pf_unlink_count
    mov ds:[bx].pf_unlink_arr,al
    inc bl
    mov ds:pf_unlink_count,bl
;
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop eax
    ret
FreeMap Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           AddDirtyMap
;
;       DESCRIPTION:    Signal written page
;
;       PARAMETERS:     DS             Proc interface
;                       ES:EDI         Req entry
;                       BX             Sorted index
;                       EDX            Linea address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

AddDirtyMap  Proc near
    push ds
    push eax
    push ebx
    push ecx
    push edx
;
;
; the first and last pages can be partial, so only use the part that belongs to the entry
;
    sub edx,ds:pf_flat_base
    sub edx,es:[edi].fmb_base
    mov ecx,1000h
    or edx,edx
    jns admStartOk
;
    add ecx,edx
    xor edx,edx

admStartOk:
    mov ebx,es:[edi].fmb_size
    sub ebx,edx
    jbe admDone
;
    cmp ecx,ebx
    jbe admSizeOk
;
    mov ecx,ebx

admSizeOk:
    mov eax,es:[edi].fmb_pos
    add eax,edx
    mov edx,es:[edi].fmb_pos+4
    adc edx,0
;
    call SyncFileSize
;
    push ds
    mov ds,ds:pf_file_sel
    call UpdateFile
    pop ds

admDone:
    pop edx
    pop ecx
    pop ebx
    pop eax
    pop ds
    ret
AddDirtyMap   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CheckDirtyMap
;
;       DESCRIPTION:    Check map for written pages
;
;       PARAMETERS:     DS             Proc interface
;                       ES:EDI         Req entry
;                       BX             Sorted index
;
;       RETURNS:        AX             Page bits
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CheckDirtyMap  Proc near
    push ebx
    push ecx
    push edx
    push ebp
;
    xor bp,bp
    mov ecx,es:[edi].fmb_size
    mov edx,es:[edi].fmb_base
    add ecx,edx
    and dx,0F000h
    sub ecx,edx
    dec ecx
    shr ecx,12
    inc ecx
    add edx,ds:pf_flat_base

cdmLoop:
    GetPageEntry
    test ax,60h
    jz cdmNext
;
    test al,40h
    jz cdmClear
;
    call AddDirtyMap

cdmClear:
    or bp,ax
    and al,NOT 60h
    SetPageEntry

cdmNext:
    add edx,1000h
    loop cdmLoop
;
    mov ax,bp
    and al,60h
;
    pop ebp
    pop edx
    pop ecx
    pop ebx
    ret
CheckDirtyMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CheckMap
;
;       DESCRIPTION:    Check map
;
;       PARAMETERS:     DS             Proc interface
;                       ES:EDI         Req entry
;                       BX             Sorted index
;                       ESI            Index
;
;       RETRURNS:       CY             Entry freed
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    add esi,OFFSET pf_ref_arr


CheckMap  Proc near
    push eax
;
    xor al,al
    xchg al,ds:[esi].pf_disabled_arr
    or al,al
    jnz cmFree
;
    call CheckDirtyMap
;
    test al,20h
    jz cmNone
;
    add byte ptr ds:[esi].pf_ref_arr,1
    jnc cmOk
;
    dec byte ptr ds:[esi].pf_ref_arr
    jmp cmOk

cmNone:
    mov al,ds:[esi].pf_ref_arr
    or al,al
    jz cmFree
;
    sub byte ptr ds:[esi].pf_ref_arr,1
    jnz cmOk

cmFree:
    mov ds:[esi].pf_ref_arr,0
    call FreeMap
    stc
    jmp cmDone

cmOk:
    clc

cmDone:
    pop eax
    ret
CheckMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UnlinkLinear
;
;       DESCRIPTION:    Unlink linear address
;
;       PARAMETERS:     DS             Proc interface
;                       ES             Proc map sel
;                       AL             Entry #
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

UnlinkLinear  Proc near
    push ecx
    push edx
    push esi
;
    movzx esi,al
    shl esi,4
    add esi,OFFSET fm_entry_arr
    xor edx,edx
    xchg edx,es:[esi].fmb_base
    or edx,edx
    jz ulDone
;
    add edx,ds:pf_flat_base
    mov ecx,edx
    add ecx,es:[esi].fmb_size
    dec ecx
    shr ecx,12
    inc ecx
    shl ecx,12
    shr edx,12
    shl edx,12
    sub ecx,edx
    FreeLinear

ulDone:
    pop esi
    pop edx
    pop ecx
    ret
UnlinkLinear   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UnlinkedMap
;
;       DESCRIPTION:    Unlink entries
;
;       PARAMETERS:     DS             Proc interface
;                       ES             Proc map sel
;                       FS             User flat sel
;                       GS             Sys interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

UnlinkMap  Proc near
    push ebx
    push ecx
    push edx
;
    movzx ecx,ds:pf_unlink_count
    mov ebx,OFFSET pf_unlink_arr

urmLoop:
    mov al,ds:[ebx]
    call UnlinkLinear
;
    push ds
    push eax
    push ebx
;
    movzx ebx,al
    mov ebx,ds:[4*ebx].pf_src_arr
    mov eax,gs
    mov ds,eax
    call FreeReq
;
    pop ebx
    pop eax
    pop ds
;
    movzx edx,ds:pf_free_count
    mov ds:[edx].pf_free_arr,al
    inc dl
    mov ds:pf_free_count,dl

    inc ebx
    loop urmLoop
;
    mov ds:pf_unlink_count,0
;
    pop edx
    pop ecx
    pop ebx
    ret
UnlinkMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UpdateUnlinked
;
;       DESCRIPTION:    Update unlinked entries
;
;       PARAMETERS:     DS             Proc interface
;                       ES             Proc map sel
;                       GS             Sys interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

UpdateUnlinked  Proc near
    push eax
;
    movzx eax,ds:pf_unlink_count
    or eax,eax
    jz uuDone
;
    push fs
    push ebx
;
    mov ax,flat_data_sel
    mov fs,eax
    mov ebx,es:fm_handle_ptr
    mov ax,fs:[ebx].fh_futex.fs_owner
    or ax,ax
    jnz uuPop
;
    call UnlinkMap

uuPop:
    pop ebx
    pop fs
    
uuDone:
    pop eax
    ret
UpdateUnlinked Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SyncFileSize
;
;       DESCRIPTION:    Sync file size from userspace
;
;       PARAMETERS:     DS              Proc interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SyncFileSize      Proc near
    push ds
    push es
    push eax
    push ebx
    push ecx
    push edx
    push esi
;
    mov bx,flat_data_sel
    mov es,ebx
    mov edx,ds:pf_map_linear
    mov edx,es:[edx].fm_handle_ptr
    mov eax,es:[edx].fh_req_size    
    mov edx,es:[edx].fh_req_size+4
;
    mov bx,flat_sel
    mov es,ebx
    mov ds,ds:pf_file_sel
    mov esi,ds:kf_info_linear
    mov ebx,es:[esi].fi_size
    sub ebx,eax
    mov ebx,es:[esi].fi_size+4
    sbb ebx,edx
    jnc sfsDone
;
    mov es:[esi].fi_size,eax
    mov es:[esi].fi_size+4,edx

sfsDone:
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop eax
    pop es
    pop ds
    ret
SyncFileSize      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UpdateMap
;
;       DESCRIPTION:    Update map requests
;
;       PARAMETERS:     FS             Proc interface
;                       GS             Sys interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

UpdateMap  Proc near
    push ds
    push es
    pushad
;
    mov eax,fs
    mov ds,eax
    mov es,ds:pf_map_sel
    mov es:fm_update,0
    mov ebx,OFFSET fm_sorted_arr
    mov ecx,es:fm_count
    EnterSection ds:pf_section
    or ecx,ecx
    jz umLeave

umLoop:
    mov al,es:[ebx]
    cmp al,-1
    je umLeave
;
    movzx esi,al
    movzx edi,al
    shl edi,4
    add edi,OFFSET fm_entry_arr
    call CheckMap
    jc umSkip

umNext:
    inc ebx

umSkip:
    loop umLoop

umLeave:
    call UpdateUnlinked
;
    LeaveSection ds:pf_section
;
    call SyncFileSize
;
    push ds
    mov ds,ds:pf_file_sel
    call SendUpdate
    pop ds
;
    popad
    pop es
    pop ds
    ret
UpdateMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SyncMap
;
;       DESCRIPTION:    Sync map from file sel
;
;       PARAMETERS:     DS             Proc interface
;                       ES             Proc map sel
;                       GS             Sys interface
;                       EBX            Req id
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SyncMap  Proc near
    pushad
;
    mov edi,ebx
    mov ebx,gs:[4*ebx].kf_handle_arr
    mov eax,gs:[ebx].kre_pos
    mov edx,gs:[ebx].kre_pos+4
    mov ecx,gs:[ebx].kre_size
;
    mov esi,gs:[ebx].kre_phys_arr
    movzx ebp,gs:[ebx].kre_pages
;
    EnterSection ds:pf_section
;
    push ecx
    call FindReadMap
    pop ecx
    jc smAdd
;
    mov edi,gs:[4*edi].kf_handle_arr
    dec gs:[edi].kre_usage
    stc
    jmp smLeave

smAdd:
    call AllocateMapEntry
    mov es:[bx].fmb_pos,eax
    mov es:[bx].fmb_pos+4,edx
    mov es:[bx].fmb_size,ecx
;
    mov ecx,ebp
    call MapEntry
    call AddReadMap
    clc

smLeave:
    LeaveSection ds:pf_section
;
    popad
    ret
SyncMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           DeleteMap
;
;       DESCRIPTION:    Delete all mapped requests
;
;       PARAMETERS:     DS             Proc interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

DeleteMap  Proc near
    push es
    push gs
    pushad
;
    mov es,ds:pf_map_sel
    mov gs,ds:pf_file_sel
    mov ebx,OFFSET fm_sorted_arr
    mov ecx,240
    EnterSection ds:pf_section

dmLoop:
    mov al,es:[ebx]
    cmp al,-1
    je dmLeave
;
    movzx esi,al
    add esi,OFFSET pf_ref_arr
    movzx edi,al
    shl edi,4
    add edi,OFFSET fm_entry_arr    
    call CheckDirtyMap
    call FreeMap
    jmp dmLoop

dmNext:
    inc ebx
    loop dmLoop

dmLeave:
    call UpdateUnlinked
;
    LeaveSection ds:pf_section
;
    popad
    pop gs
    pop es
    ret
DeleteMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;       NAME:           IsFileStopped
;
;       DESCRIPTION:    Check if the disc of the file is stopped
;
;       PARAMETERS:     DS                 Sys interface
;
;       RETURNS:        CY                 Stopped
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

IsFileStopped  Proc near
    push fs
;
    mov fs,ds:kf_part_sel
    test fs:vfsp_flag,VFSP_FLAG_STOPPED
    clc
    jz ifsDone
;
    stc

ifsDone:
    pop fs
    ret
IsFileStopped  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;       NAME:           StopPartFiles
;
;       DESCRIPTION:    Wake up all threads that wait for file data
;
;       PARAMETERS:     FS                 Part sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public StopPartFiles

StopPartFiles  Proc near
    push ds
    push es
    pushad
;
    mov eax,fs
    mov es,eax
    EnterSection es:vfsp_req_section
;
    mov ebp,MAX_VFS_FILE_COUNT
    mov edi,OFFSET vfsp_file_arr

spfLoop:
    mov ax,fs:[edi].ff_sel
    or ax,ax
    jz spfNext
;
    mov ds,ax
    EnterSection ds:kf_section
;
    xor esi,esi
    xchg esi,ds:kf_wait_list

spfWaitLoop:
    or esi,esi
    jz spfLeave
;
    mov bx,ds:[esi].kwe_thread
    Signal
;
    mov edx,esi
    mov esi,ds:[esi].kwe_next
    dec ds:kf_wait_count
    mov cx,SIZE kernel_wait_entry
    FreeBlk
    jmp spfWaitLoop

spfLeave:
    LeaveSection ds:kf_section

spfNext:
    add edi,SIZE file_part_struc
    sub ebp,1
    jnz spfLoop
;
    LeaveSection es:vfsp_req_section
;
    popad
    pop es
    pop ds
    ret
StopPartFiles  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           NotifyFileData
;
;       DESCRIPTION:    Notify file data
;
;       PARAMETERS:     GS                 File req
;                       
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public NotifyFileData

NotifyFileData  Proc near
    push ds
    push fs
    push gs
    pushad
;
    mov ebx,gs:vfs_rd_file_handle
    call FileHandleToPartFs
    jc nfdDone
;
    cmp bx,MAX_VFS_FILE_COUNT    
    cmc
    jc nfdDone
;
    movzx ebx,bx
    dec ebx
    shl ebx,2
    mov bx,fs:[ebx].vfsp_file_arr.ff_sel
    or bx,bx
    stc
    je nfdDone
;
    mov ecx,gs:vfs_rd_sectors
    or ecx,ecx
    stc
    jz nfdDone
;
    mov ds,ebx
    mov ebx,gs:vfs_rd_index
    or ebx,ebx
    stc
    je nfdDone
;
    EnterSection ds:kf_section
;
    dec ebx
    mov esi,ds:[4*ebx].kf_handle_arr
    lock bts ds:[esi].kre_flags, KRE_DONE
    jc nfdLeave
;
    mov esi,gs:vfs_rd_chain_ptr
    call CalcPageCount
    call SetupReadReq
    call ProcessReadReq
;
    push ebx
    mov cx,bx
    mov bx,REQ_COMPLETED
    call AddReq
    pop ebx

nfdSignal:
    mov esi,ds:[4*ebx].kf_handle_arr
    mov eax,ds:[esi].kre_pos
    mov edx,ds:[esi].kre_pos+4
    mov ecx,ds:[esi].kre_size
    call SignalReadReq

nfdLeave:
    LeaveSection ds:kf_section
    clc

nfdDone:
    popad
    pop gs
    pop fs
    pop ds
    ret
NotifyFileData  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           NotifyFileSignal
;
;       DESCRIPTION:    Notify file signal
;
;       PARAMETERS:     FS             Partition
;                       EBX            File handle
;                       EDX:EAX        Position
;                       ECX            Size
;                       
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public NotifyFileSignal

NotifyFileSignal  Proc near
    push ds
    push ebx
;
    movzx ebx,bx
    dec ebx
    shl ebx,2
    mov bx,fs:[ebx].vfsp_file_arr.ff_sel
    or bx,bx
    stc
    je nfdDone
;
    mov ds,ebx
    EnterSection ds:kf_section
    call SignalReadReq
    LeaveSection ds:kf_section

nfsDone:
    pop ebx
    pop ds
    ret
NotifyFileSignal  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UpdateFileReq
;
;       DESCRIPTION:    Update file req
;
;       PARAMETERS:     FS                 Part sel                       
;                       GS                 Sys interface
;                       EDX                Req id
;                       ESI                Offset
;                       ECX                Count
;                       
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public UpdateFileReq

WriteMaskTab:
wm00 DB 001h, 1
wm01 DB 003h, 2
wm02 DB 00Fh, 4
wm03 DB 0FFh, 8

UpdateFileReq  Proc near
    push ds
    push es
    push gs
    pushad
;
    mov ds,fs:vfsp_disc_sel
    EnterSection ds:vfs_section
;    
    mov ebx,gs:[4*edx].kf_handle_arr
    mov ebp,gs:[ebx].kre_req_size
    push ebp
;    
    mov ax,serv_flat_sel
    mov es,eax
;
    or ebp,ebp
    jz ufrDone
;
    mov ebp,gs:[ebx].kre_block_arr
    mov edx,gs:[ebx].kre_phys_arr
    mov edx,gs:[edx]
    and edx,0FFFh
;
    or esi,esi
    jz ufrOffsetDone
;
    movzx eax,ds:vfs_bytes_per_sector

ufrOffsetLoop:
    add dx,ax
    test dx,0FFFh
    jnz ufrOffsetNext
;
    add ebp,8
    xor edx,edx    

ufrOffsetNext:
    sub [esp],eax
    jz ufrDone
;
    sub esi,1
    jnz ufrOffsetLoop

ufrOffsetDone:
    xor bh,bh
    and dx,0FFFh
    jz ufrPosOk

ufrPosLoop:
    inc bh
    sub dx,ds:vfs_bytes_per_sector
    jnz ufrPosLoop

ufrPosOk:
    push ecx
    movzx eax,ds:vfs_sector_shift
    mov dx,cs:[2*eax].WriteMaskTab
    mov al,dh
    mul bh
    mov cl,al
    mov bh,dl
    shl bh,cl
    mov cl,dh
    pop edx
;
    or edx,edx
    jz ufrDone
;
    xor bl,bl
    movzx eax,ds:vfs_bytes_per_sector

ufrSectorLoop:
    or bl,bh
    rol bh,cl
    sub [esp],eax
    jz ufrWrLast
;
    test bh,1
    jz ufrSectorNext
;
    push edx
    mov eax,es:[ebp]
    mov edx,es:[ebp+4]
    call UpdateWrBitmap
    pop edx
;
    movzx eax,ds:vfs_bytes_per_sector
    xor bl,bl
    add ebp,8

ufrSectorNext:
    sub edx,1
    jnz ufrSectorLoop

ufrWrLast:
    or bl,bl
    jz ufrDone
;
    mov eax,es:[ebp]
    mov edx,es:[ebp+4]
    call UpdateWrBitmap

ufrDone:
    pop ebp
    LeaveSection ds:vfs_section
;
    mov bx,ds:vfs_server
    Signal
;
    popad
    pop gs
    pop es
    pop ds
    ret
UpdateFileReq  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           DisableFileReq
;
;       DESCRIPTION:    Disable file req
;
;       PARAMETERS:     DS                 Sys interface
;                       FS                 Part sel                       
;                       EDX                Req id
;                       
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public DisableFileReq

DisableFileReq  Proc near
    push es
    push gs
    pushad
;
    EnterSection ds:kf_entry_section
    mov ebx,ds:[4*edx].kf_handle_arr
    lock bts ds:[ebx].kre_flags,KRE_DISABLED
;
    mov ecx,PROC_BITMAP_COUNT  
    mov esi,OFFSET kf_proc_bitmap
    mov edi,OFFSET kf_proc_arr

dfrLoop:
    mov eax,ds:[esi]
    or eax,eax
    jz dfrNext
;
    push ecx
    mov ecx,32

dfreLoop:
    mov esi,ds:[edi]
    or esi,esi
    jz dfreNext
;
    push ds
    push ebx
    push ecx
;
    mov eax,flat_sel
    mov ds,eax
    EnterSection ds:[esi].pf_section
;
    mov ecx,240
    xor ebx,ebx

dfrmLoop:
    mov al,ds:[esi+ebx].pf_ref_arr
    or al,al
    jz dfrmNext
;
    cmp edx,ds:[esi+4*ebx].pf_src_arr
    jne dfrmNext
;
    mov ds:[esi+ebx].pf_disabled_arr,1
    jmp dfrmLeave

dfrmNext:
    inc ebx
    loop dfrmLoop

dfrmLeave:
    LeaveSection ds:[esi].pf_section
; 
    pop ecx
    pop ebx
    pop ds

dfreNext:
    add edi,4
    loop dfreLoop
;
    pop ecx
    jmp dfrCont

dfrNext:
    add edi,4*32

dfrCont:
    add esi,4
    sub ecx,1
    jnz dfrLoop

dfrKernel:
    LeaveSection ds:kf_entry_section
;
    EnterSection ds:kf_entry_section
    mov ax,ds:kf_kernel_sel
    or ax,ax
    jz dfrkLeave
;
    mov es,eax
    mov es,es:hkf_map_sel
    mov ecx,240
    xor ebx,ebx

dfrkLoop:
    mov al,es:[ebx].kfm_ref_arr
    or al,al
    jz dfrkNext
;
    cmp edx,es:[4*ebx].kfm_src_arr
    jne dfrkNext
;
    mov es:[ebx].kfm_disabled_arr,1
    jmp dfrkLeave

dfrkNext:
    inc ebx
    loop dfrkLoop

dfrkLeave:
    LeaveSection ds:kf_entry_section

dfrCache:
    mov ebx,ds:[4*edx].kf_handle_arr
    mov ecx,ds:[ebx].kre_req_size
;
    mov eax,ds
    mov gs,eax
;    
    mov ax,serv_flat_sel
    mov es,eax
;
    mov ebp,ebx
    or ecx,ecx
    jz dfrcDone
;
    mov edi,ds:[ebx].kre_block_arr
    mov edx,ds:[ebx].kre_phys_arr
    mov edx,ds:[edx]
    and edx,0FFFh
    jnz dfrcDone
;
    mov ds,fs:vfsp_disc_sel
    EnterSection ds:vfs_section

dfrcLoop:
    mov eax,1000h
    cmp ecx,eax
    jae dfrcAll
;
    mov eax,ecx

dfrcAll:
    sub ecx,eax
    shr eax,9
;    
    push eax
    mov eax,es:[edi]
    mov edx,es:[edi+4]
    call IsBlockCached
    pop eax
    jc dfrcNext
;
    call DisableBuf

dfrcNext:
    or ecx,ecx
    jz dfrcEntry
;
    add edi,8
    jmp dfrcLoop

dfrcEntry:
    LeaveSection ds:vfs_section

dfrcDone:
    popad
    pop gs
    pop es
    ret
DisableFileReq  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           FreeFileReq
;
;       DESCRIPTION:    Free file req
;
;       PARAMETERS:     DS                 File sel
;                       FS                 Part sel                       
;                       EDX                Req id
;                       
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public FreeFileReq

FreeFileReq  Proc near
    push es
    push gs
    pushad
;    
    mov ebx,ds:[4*edx].kf_handle_arr
    mov ecx,ds:[ebx].kre_req_size
;
    mov eax,ds
    mov gs,eax
;    
    mov ax,serv_flat_sel
    mov es,eax
;
    mov ebp,ebx
    or ecx,ecx
    jz ffrReq
;
    xor edi,edi
    mov edx,ds:[ebx].kre_phys_arr
    mov edx,ds:[edx]
    and edx,0FFFh
    shr edx,9
    mov eax,8
    sub eax,edx
    mov ds,fs:vfsp_disc_sel
    EnterSection ds:vfs_section

ffrFreeLoop:
    shl eax,9
    cmp ecx,eax
    jae ffrFreeAll
;
    mov eax,ecx

ffrFreeAll:
    sub ecx,eax
    shr eax,9
;    
    push eax
    push edx
;
    mov edx,gs:[ebx].kre_block_arr
    mov eax,es:[edx+edi]
    mov edx,es:[edx+edi+4]
    call IsBlockCached
;
    pop edx
    pop eax
    jc ffrFreePhys
;
    test es:[esi].vfsp_flags,VFS_PHYS_VALID
    jz ffrFreeNext
;
    sub es:[esi].vfsp_ref_bitmap,ax
    jnc ffrOk
;
    int 3

ffrOk:
    jnz ffrFreeNext
;
    dec ds:vfs_locked_pages
    jmp ffrFreeNext

ffrFreePhys:
    push eax
    push ebx
;
    mov ebx,gs:[ebx].kre_phys_arr
    mov eax,gs:[ebx+edi]
    mov ebx,gs:[ebx+edi+4]
    FreePhysical
;
    pop ebx
    pop eax

ffrFreeNext:
    or ecx,ecx
    jz ffrFreeEntry
;
    add edi,8
    mov eax,8
    jmp ffrFreeLoop

ffrFreeEntry:
    LeaveSection ds:vfs_section
;
    mov eax,gs
    mov ds,eax
    mov ebx,ebp
    mov cx,ds:[ebx].kre_pages
    dec ds:kf_phys_count
    shl cx,3
    mov edx,ds:[ebx].kre_phys_arr
    FreeBlk
;
    dec ds:kf_block_count
    mov edx,ds:[ebx].kre_block_arr
    movzx ecx,cx
    FreeBigServ

ffrReq:
    mov edx,ebp
    mov cx,SIZE kernel_req_entry
    FreeBlk

ffrDone:
    popad
    pop gs
    pop es
    ret
FreeFileReq  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           LockMap
;
;       DESCRIPTION:    Lock map
;
;       PARAMETERS:     FS:ESI          Proc map ptr
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public LockMap_

LockMap_      Proc near
    push es
    push eax
    push ebx
;
    mov ebx,fs:[esi].fm_handle_ptr
    add ebx,OFFSET fh_futex
    mov ax,flat_data_sel
    mov es,eax
;    
    str ax
    cmp ax,es:[ebx].fs_owner
    jne lmmLock
;
    inc es:[ebx].fs_counter
    jmp lmmDone

lmmLock:
    lock add es:[ebx].fs_val,1
    jc lmmTake
;
    mov eax,1
    xchg ax,es:[ebx].fs_val
    cmp ax,-1
    jne lmmBlock

lmmTake:
    str ax
    mov es:[ebx].fs_owner,ax
    mov es:[ebx].fs_counter,1
    jmp lmmDone

lmmBlock:
    push edi
    mov edi,es:[ebx].fs_sect_name
    AcquireNamedFutex
    pop edi

lmmDone:
    pop ebx
    pop eax
    pop es
    ret
LockMap_   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UnlockMap
;
;       DESCRIPTION:    Unlock map
;
;       PARAMETERS:     FS:ESI          Proc map ptr
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public UnlockMap_

UnlockMap_      Proc near
    push es
    push eax
    push ebx
;
    mov ebx,fs:[esi].fm_handle_ptr
    add ebx,OFFSET fh_futex
    mov ax,flat_data_sel
    mov es,eax
;
    str ax
    cmp ax,es:[ebx].fs_owner
    jne ummDone
;
    sub es:[ebx].fs_counter,1
    jnz ummDone
;
    mov es:[ebx].fs_owner,0
    lock sub es:[ebx].fs_val,1
    jc ummDone
;
    mov es:[ebx].fs_val,-1
    ReleaseFutex

ummDone:
    pop ebx
    pop eax
    pop es
    ret
UnlockMap_   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           MapVfsFile
;
;       DESCRIPTION:    Map VFS file
;
;       PARAMETERS:     ESI            Handle (high) + Proc interface (low)
;                       EDX:EAX        Position
;                       ECX            Size
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public MapVfsFile_

MapVfsFile_      Proc near
    push ds
    push es
    push fs
    push gs
    pushad
;
    mov ds,esi
    mov fs,esi
    shr esi,16
    mov bx,si
;
    mov es,ds:pf_map_sel
    mov gs,ds:pf_file_sel
;
    call WaitForReq
    jc mcvfDone
;
    call LockMap
    call SyncMap
    pushf
    call UnlockMap
    popf

mcvfDone:
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
MapVfsFile_   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GrowVfsFile
;
;       DESCRIPTION:    Grow VFS file
;
;       PARAMETERS:     ESI            Handle (high) + Proc interface (low)
;                       EDX:EAX        Current size
;                       ECX            Increase
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public GrowVfsFile_

GrowVfsFile_      Proc near
    push ds
    push es
    push fs
    push gs
    pushad
;
    mov ds,esi
    mov fs,esi
    shr esi,16
    mov bx,si
;
    mov es,ds:pf_map_sel
    mov gs,ds:pf_file_sel
;
    call WaitForGrow
    jc gvfsDone
;
    call LockMap
    call SyncMap
    pushf
    call UnlockMap
    popf

gvfsDone:
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
GrowVfsFile_      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UpdateVfsFile
;
;       DESCRIPTION:    Update VFS file
;
;       PARAMETERS:     ESI            Handle (high) + Proc interface (low)
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public UpdateVfsFile_

UpdateVfsFile_      Proc near
    push ds
    push es
    push fs
    push gs
    pushad
;
    mov ds,esi
    mov fs,esi
    shr esi,16
    mov bx,si
;
    mov es,ds:pf_map_sel
    mov gs,ds:pf_file_sel
    call UpdateMap
;
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
UpdateVfsFile_      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           AddKernelDirtyMap
;
;       DESCRIPTION:    Signal written page
;
;       PARAMETERS:     DS             Sys interface
;                       ES:EDI         Req entry
;                       BX             Sorted index
;                       EDX            Linear address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

AddKernelDirtyMap  Proc near
    push ds
    push eax
    push ebx
    push ecx
    push edx
;
;
; the first and last pages can be partial, so only use the part that belongs to the entry
;
    sub edx,es:[edi].fmb_base
    mov ecx,1000h
    or edx,edx
    jns akdmStartOk
;
    add ecx,edx
    xor edx,edx

akdmStartOk:
    mov ebx,es:[edi].fmb_size
    sub ebx,edx
    jbe akdmDone
;
    cmp ecx,ebx
    jbe akdmSizeOk
;
    mov ecx,ebx

akdmSizeOk:
    mov eax,es:[edi].fmb_pos
    add eax,edx
    mov edx,es:[edi].fmb_pos+4
    adc edx,0
    call UpdateFile

akdmDone:
    pop edx
    pop ecx
    pop ebx
    pop eax
    pop ds
    ret
AddKernelDirtyMap   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CheckKernelDirtyMap
;
;       DESCRIPTION:    Check kernel map for written pages
;
;       PARAMETERS:     DS             Sys interface
;                       ES:EDI         Req entry
;                       BX             Sorted index
;
;       RETURNS:        AX             Page bits
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CheckKernelDirtyMap  Proc near
    push ebx
    push ecx
    push edx
    push ebp
;
    xor bp,bp
    mov ecx,es:[edi].fmb_size
    mov edx,es:[edi].fmb_base
    add ecx,edx
    and dx,0F000h
    sub ecx,edx
    dec ecx
    shr ecx,12
    inc ecx

ckdmLoop:
    GetPageEntry
    test ax,60h
    jz ckdmNext
;
    test al,40h
    jz ckdmClear
;
    call AddKernelDirtyMap

ckdmClear:
    or bp,ax
    and al,NOT 60h
    SetPageEntry

ckdmNext:
    add edx,1000h
    loop ckdmLoop
;
    mov ax,bp
    and al,60h
;
    pop ebp
    pop edx
    pop ecx
    pop ebx
    ret
CheckKernelDirtyMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           FreeKernelMap
;
;       DESCRIPTION:    Free kernel map
;
;       PARAMETERS:     DS             Sys interface
;                       ES             Kernel map sel
;                       BX             Sorted index
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

FreeKernelMap  Proc near
    push eax
    push ebx
    push ecx
    push edx
    push esi
;
    movzx ebx,bx
    mov ecx,es:fm_count
    sub ecx,ebx
    inc ecx
    mov al,es:[ebx]

fkmLoop:
    mov ah,es:[ebx+1]
    mov es:[ebx],ah
    inc ebx
    loop fkmLoop
;
    dec es:fm_count
    movzx bx,es:kfm_unlink_count
    mov es:[bx].kfm_unlink_arr,al
    inc bl
    mov es:kfm_unlink_count,bl
;
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop eax
    ret
FreeKernelMap Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CheckKernelMap
;
;       DESCRIPTION:    Check kernel map
;
;       PARAMETERS:     DS             Sys interface
;                       ES:EDI         Req entry
;                       BX             Sorted index
;                       ESI            Index
;
;       RETRURNS:       CY             Entry freed
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CheckKernelMap  Proc near
    push eax
;
    xor al,al
    xchg al,es:[esi].kfm_disabled_arr
    or al,al
    jnz ckmFree
;
    call CheckKernelDirtyMap
;
    test al,20h
    jz ckmNone
;
    add byte ptr es:[esi].kfm_ref_arr,1
    jnc ckmOk
;
    dec byte ptr es:[esi].kfm_ref_arr
    jmp ckmOk

ckmNone:
    mov al,es:[esi].kfm_ref_arr
    or al,al
    jz ckmFree
;
    sub byte ptr es:[esi].kfm_ref_arr,1
    jnz ckmOk

ckmFree:
    mov es:[esi].kfm_ref_arr,0
    call FreeKernelMap
    stc
    jmp ckmDone

ckmOk:
    clc

ckmDone:
    pop eax
    ret
CheckKernelMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UnlinkKernelLinear
;
;       DESCRIPTION:    Unlink kernel linear address
;
;       PARAMETERS:     ES             Kernel map sel
;                       AL             Entry #
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

UnlinkKernelLinear  Proc near
    push ecx
    push edx
    push esi
;
    movzx esi,al
    shl esi,4
    add esi,OFFSET fm_entry_arr
    xor edx,edx
    xchg edx,es:[esi].fmb_base
    or edx,edx
    jz uklDone
;
    mov ecx,edx
    add ecx,es:[esi].fmb_size
    dec ecx
    shr ecx,12
    inc ecx
    shl ecx,12
    shr edx,12
    shl edx,12
    sub ecx,edx
    FreeLinear

uklDone:
    pop esi
    pop edx
    pop ecx
    ret
UnlinkKernelLinear   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UpdateKernelUnlinked
;
;       DESCRIPTION:    Update kernel unlinked entries
;
;       PARAMETERS:     DS             Sys interface
;                       ES             Kernel map sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

UpdateKernelUnlinked  Proc near
    push eax
    push ebx
    push ecx
    push edx
;
    movzx ecx,es:kfm_unlink_count
    or ecx,ecx
    jz ukuDone
;
    mov ebx,OFFSET kfm_unlink_arr

ukuLoop:
    mov al,es:[ebx]
    call UnlinkKernelLinear
;
    push ebx
    movzx ebx,al
    mov ebx,es:[4*ebx].kfm_src_arr
    call FreeReq
    pop ebx
;
    movzx edx,es:kfm_free_count
    mov es:[edx].kfm_free_arr,al
    inc dl
    mov es:kfm_free_count,dl

    inc ebx
    loop ukuLoop
;
    mov es:kfm_unlink_count,0

ukuDone:
    pop edx
    pop ecx
    pop ebx
    pop eax
    ret
UpdateKernelUnlinked Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UpdateKernelMap
;
;       DESCRIPTION:    Update kernel map requests
;
;       PARAMETERS:     DS             Sys interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

UpdateKernelMap  Proc near
    push ds
    push es
    pushad
;
    EnterSection ds:kf_entry_section
;
    mov es,ds:kf_kernel_sel
    mov es,es:hkf_map_sel
    mov es:fm_update,0
    mov ebx,OFFSET fm_sorted_arr
    mov ecx,es:fm_count
    or ecx,ecx
    jz ukmLeave

ukmLoop:
    mov al,es:[ebx]
    cmp al,-1
    je ukmLeave
;
    movzx esi,al
    movzx edi,al
    shl edi,4
    add edi,OFFSET fm_entry_arr
    call CheckKernelMap
    jc ukmSkip

ukmNext:
    inc ebx

ukmSkip:
    loop ukmLoop

ukmLeave:
    call UpdateKernelUnlinked
;
    LeaveSection ds:kf_entry_section
;
    call SendUpdate
;
    popad
    pop es
    pop ds
    ret
UpdateKernelMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           AllocateKernelMapEntry
;
;       DESCRIPTION:    Allocate map entry
;
;       PARAMETERS:     DS             Sys interface
;                       ES             Kernel map sel
;                       EDI            Req id            
;
;       RETURNS:        BX             Entry offset
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

AllocateKernelMapEntry      Proc near
    movzx ebx,es:kfm_free_count
    or bx,bx
    stc
    je akmeDone
;
    inc es:fm_count
    dec bx
    mov es:kfm_free_count,bl
    mov bl,es:[bx].kfm_free_arr
    mov es:[ebx].kfm_ref_arr,1
    mov es:[4*ebx].kfm_src_arr,edi
    shl bx,4
    add bx,OFFSET fm_entry_arr
    clc

akmeDone:
    ret
AllocateKernelMapEntry      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           MapKernelEntry
;
;       DESCRIPTION:    Map kernel entry
;
;       PARAMETERS:     DS             Sys interface
;                       ES             Kernel map sel
;                       DS:ESI         Physical address buffer
;                       BX             Entry offset
;                       ECX            Pages
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

MapKernelEntry      Proc near
    push eax
    push ecx
    push edx
;
    mov eax,ecx
    shl eax,12
    AllocateBigLinear
;
    push ebx
    push edx
    push esi

mkeLoop:
    mov eax,ds:[esi]
    mov ebx,ds:[esi+4]
    and ax,0F000h
    or ax,803h
    SetPageEntry
;
    add edx,1000h
    add esi,8
    loop mkeLoop
;
    pop esi
    pop edx
    pop ebx
;
    mov eax,ds:[esi]
    and ax,0FFFh
    or dx,ax
    mov es:[ebx].fmb_base,edx
;
    pop edx
    pop ecx
    pop eax
    ret
MapKernelEntry      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           AddKernelMap
;
;       DESCRIPTION:    Add kernel map
;
;       PARAMETERS:     DS             Sys interface
;                       ES             Kernel map sel
;                       BX             Entry offset
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

AddKernelMap      Proc near
    pushad
;
    movzx esi,bx
    mov ebx,OFFSET fm_sorted_arr
    mov ebp,es:fm_count
    sub ebp,1
    jbe akmInsert
 
akmFind:
    movzx ecx,byte ptr es:[ebx]
    shl ecx,4
    mov eax,es:[esi].fmb_pos
    mov edx,es:[esi].fmb_pos+4
    sub eax,es:[ecx].fm_entry_arr.fmb_pos
    sbb edx,es:[ecx].fm_entry_arr.fmb_pos+4
    jb akmInsert
    jnz akmNext
;
    cmp eax,ds:[ecx].fm_entry_arr.fmb_size
    jb akmInsert

akmNext:
    inc ebx
    sub ebp,1
    jnz akmFind

akmInsert:
    sub ebx,OFFSET fm_sorted_arr
    mov eax,ebx
    mov ecx,es:fm_count
    dec ecx
    sub ecx,eax
;
    mov ebx,esi
    sub ebx,OFFSET fm_entry_arr
    shr ebx,4
    lea esi,[eax+ecx].fm_sorted_arr
    mov edi,esi
    dec esi
    or ecx,ecx
    jz akmSave

akmMove:
    mov al,es:[esi]
    mov es:[edi],al
    dec esi
    dec edi
    loop akmMove

akmSave:
    mov es:[edi],bl
    clc

akmDone:
    popad
    ret
AddKernelMap      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SyncKernelMap
;
;       DESCRIPTION:    Sync kernel map from file sel
;
;       PARAMETERS:     DS             Sys interface
;                       ES             Kernel mapping sel
;                       EBX            Req id
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SyncKernelMap  Proc near
    pushad
;
    mov edi,ebx
    mov ebx,ds:[4*ebx].kf_handle_arr
    mov eax,ds:[ebx].kre_pos
    mov edx,ds:[ebx].kre_pos+4
    mov ecx,ds:[ebx].kre_size
;
    mov esi,ds:[ebx].kre_phys_arr
    movzx ebp,ds:[ebx].kre_pages
;
    push ecx
    call FindReadMap
    pop ecx
    jc skmAdd
;
    mov edi,ds:[4*edi].kf_handle_arr
    dec ds:[edi].kre_usage
    stc
    jmp skmDone

skmAdd:
    call AllocateKernelMapEntry
    mov es:[bx].fmb_pos,eax
    mov es:[bx].fmb_pos+4,edx
    mov es:[bx].fmb_size,ecx
;
    mov ecx,ebp
    call MapKernelEntry
    call AddKernelMap
    clc

skmDone:
    popad
    ret
SyncKernelMap  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UpdateKernelFile
;
;       DESCRIPTION:    Update kernel file
;
;       PARAMETERS:     SI              Sys interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public UpdateKernelFile_

UpdateKernelFile_      Proc near
    push ds
    pushad
;
    mov ds,esi
    call UpdateKernelMap
;
    popad
    pop ds
    ret
UpdateKernelFile_      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           WaitForKernelReq
;
;       DESCRIPTION:    Wait for kernel req
;
;       PARAMETERS:     DS             Sys interface
;                       EDX:EAX        Req position
;
;       RETURNS:        EBX            Req id
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

WaitForKernelReq   Proc near
    push ecx
    push esi
    push edi
;
    EnterSection ds:kf_section
    call FindReq
    jnc wfkrCheck
;
    call AddWaitReq
    LeaveSection ds:kf_section
;
    mov ebx,REQ_READ
    call AddReq
    call UpdateKernelMap

wfkrWait:
    call IsFileStopped
    jc wfkrDone
;
    WaitForSignal
;
    EnterSection ds:kf_section
    call FindReq
    jnc wfkrCheck
;
    LeaveSection ds:kf_section
;
    push eax
    mov ax,20
    WaitMilliSec
    pop eax
    stc
    jmp wfkrDone

wfkrCheck:
    mov esi,ds:[4*ebx].kf_handle_arr
    mov esi,ds:[esi].kre_phys_arr
    or esi,esi
    jnz wfkrLock
;
    call AddWaitReq
    LeaveSection ds:kf_section
    jmp wfkrWait

wfkrLock:
    mov esi,ds:[4*ebx].kf_handle_arr
;
    mov di,ds:[esi].kre_usage
    inc di
    mov ds:[esi].kre_usage,di
    sub di,1
    LeaveSection ds:kf_section
    clc
    jnz wfkrDone
;
    push ebx
    mov cx,bx
    mov bx,REQ_MAP
    call AddReq
    pop ebx
    clc
    jmp wfkrDone

wfkrLeave:
    LeaveSection ds:kf_section

wfkrDone:
    pop edi
    pop esi
    pop ecx
    ret
WaitForKernelReq   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           WaitForKernelGrow
;
;       DESCRIPTION:    Wait for kernel grow
;
;       PARAMETERS:     DS             Sys interface
;                       EDX:EAX        Req position
;                       ECX            Increase
;
;       RETURNS:        EBX            Req id
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

WaitForKernelGrow      Proc near
    push ecx
    push esi
    push edi
;
    push eax
    push edx
;
    add eax,ecx
    adc edx,0
;
    mov ebx,REQ_GROW
    call AddReq
;
    pop edx
    pop eax
;
    EnterSection ds:kf_section
    call FindReq
    jnc wfkgCheck
;
    call AddWaitReq
    LeaveSection ds:kf_section
;
    call UpdateKernelMap

wfkgWait:
    call IsFileStopped
    jc wfkgDone
;
    WaitForSignal
;
    EnterSection ds:kf_section
    call FindReq
    jnc wfkgCheck
;
    LeaveSection ds:kf_section
;
    push eax
    mov ax,20
    WaitMilliSec
    pop eax
    stc
    jmp wfkgDone

wfkgCheck:
    mov esi,ds:[4*ebx].kf_handle_arr
    mov esi,ds:[esi].kre_phys_arr
    or esi,esi
    jnz wfkgLock
;
    call AddWaitReq
    LeaveSection ds:kf_section
    jmp wfkgWait

wfkgLock:
    mov esi,ds:[4*ebx].kf_handle_arr
;
    mov di,ds:[esi].kre_usage
    inc di
    mov ds:[esi].kre_usage,di
    sub di,1
    LeaveSection ds:kf_section
    clc
    jnz wfkgDone
;
    push ebx
    mov cx,bx
    mov bx,REQ_MAP
    call AddReq
    pop ebx
    clc
    jmp wfkgDone

wfkgLeave:
    LeaveSection ds:kf_section

wfkgDone:
    pop edi
    pop esi
    pop ecx
    ret
WaitForKernelGrow    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           MapKernelFile
;
;       DESCRIPTION:    Map kernel file
;
;       PARAMETERS:     SI             Sys interface
;                       EDX:EAX        Position
;                       ECX            Size
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public MapKernelFile_

MapKernelFile_      Proc near
    push ds
    push es
    pushad
;
    mov ds,esi
    call WaitForKernelReq
    jc mkfDone
;
    mov es,ds:kf_kernel_sel
    mov es,es:hkf_map_sel
    call SyncKernelMap

mkfDone:
    popad
    pop es
    pop ds
    ret
MapKernelFile_   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GrowKernelFile
;
;       DESCRIPTION:    Grow kernel file
;
;       PARAMETERS:     SI             Sys interface
;                       EDX:EAX        Current size
;                       ECX            Grow amount
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public GrowKernelFile_

GrowKernelFile_      Proc near
    push ds
    push es
    pushad
;
    mov ds,esi
    call WaitForKernelGrow
    jc gkfDone
;
    mov es,ds:kf_kernel_sel
    mov es,es:hkf_map_sel
    call SyncKernelMap

gkfDone:
    popad
    pop es
    pop ds
    ret
GrowKernelFile_      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           DeleteFile
;
;       DESCRIPTION:    Delete file
;
;       PARAMETERS:     ES:(E)DI       Pathname
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

delete_file_name       DB 'Delete VFS File',0

org_delete DD ?,?

delete_vfs_file    Proc near
    push ds
    push ebx
    push ecx
;
    xor ecx,ecx    
    call OpenUserVfsFile
    jc dvfFail
;
    call IsReadOnlyVfsFile
    jnc dvfDelete
;
    call fword ptr ds:hui_free_proc
    jmp dvfFail

dvfDelete:
    call VfsFileToHandle
    jc dvfFail
;
    push ebx
    DeleteHandle
    pop ebx
;
    CloseHandle
    clc
    jmp dvfDone

dvfFail:
    stc

dvfDone:
    pop ecx
    pop ebx
    pop ds
    ret
delete_vfs_file    Endp

delete_file16  Proc far
    push ecx
    push edi
    movzx edi,di
    call delete_vfs_file
    jnc dvf16Done
;
    call fword ptr cs:org_delete

dvf16Done:
    pop edi
    pop ecx
    ret
delete_file16  Endp

delete_file32  Proc far
    call delete_vfs_file
    jnc dvf32Done
;
    call fword ptr cs:org_delete

dvf32Done:
    ret
delete_file32  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           create_vfs_dir
;
;       DESCRIPTION:    Create VFS dir
;
;       PARAMETERS:     ES:(E)DI       Pathname
;
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

create_vfs_dir    Proc near
    push ds
    push es
    push fs
    push gs
    pushad
;
    mov eax,es
    mov gs,eax
;
    call GetPathDrive
    jc cvdFail
;
    call GetDrivePart
    or bx,bx
    jz cvdFail
;
    mov ah,es:[edi]
    cmp ah,'/'
    je cvdRoot
;
    cmp ah,'\'
    je cvdRoot

cvdRel:
    call GetRelDir
    jmp cvdHasStart

cvdRoot:
    inc edi
    xor ax,ax

cvdHasStart:
    mov esi,edi
    mov fs,bx
    mov ds,fs:vfsp_disc_sel
;
    movzx eax,ax
    call AllocateMsg
    jc cvdFail

cvdCopyPath:
    lods byte ptr gs:[esi]
    stosb
    or al,al
    jnz cvdCopyPath
;
    mov eax,VFS_CREATE_DIR
    call RunMsg
    jmp cvdDone

cvdFail:
    stc

cvdDone:
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
create_vfs_dir    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           MakeDir
;
;       DESCRIPTION:    Create directory
;
;       PARAMETERS:     ES:(E)DI       Pathname
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

make_dir_name       DB 'Create VFS Dir',0

org_make_dir DD ?,?

make_dir16  Proc far
    push edi
    movzx edi,di
    call create_vfs_dir
    jnc mdvf16Done
;
    call fword ptr cs:org_make_dir

mdvf16Done:
    pop edi
    ret
make_dir16  Endp

make_dir32  Proc far
    call create_vfs_dir
    jnc mdf32Done
;
    call fword ptr cs:org_make_dir

mdf32Done:
    ret
make_dir32  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           DeleteHandleObj
;
;       DESCRIPTION:    Delete file
;
;       PARAMETERS:     DS              Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

DeleteHandleObj  Proc far
    push ds
    push eax
    push ebx
    push ecx
;
    GetThreadHandle
    movzx ecx,ax
;
    mov ds,ds:hf_proc_sel
    mov ds,ds:pf_file_sel
    mov ebx,REQ_DELETE
    call AddReq
    jc dhoDone
;
    WaitForSignal

dhoDone:
    pop ecx
    pop ebx
    pop eax
    pop ds
    ret
DeleteHandleObj  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GetMapSel
;
;       DESCRIPTION:    Read handle
;
;       PARAMETERS:     DS              Handle interface
;
;       RETURNS:        EAX               Map index
;                       EDI               Map linear address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetMapSel    Proc far
    push ds
;
; programs write directly to mapped files, so they must use read for files that cannot be changed
;
    call IsReadOnlyVfsFile
    jc gmapDone
;
    mov eax,ds:hf_user_handle
;
    mov ds,ds:hf_proc_sel
    mov edi,ds:pf_map_linear
    clc

gmapDone:
    pop ds
    ret
GetMapSel    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           MapSel
;
;       DESCRIPTION:    Map file
;
;       PARAMETERS:     DS             Handle interface
;                       EDX:EAX        Position
;                       ECX            Size
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

MapSel      Proc far
    push ds
    push es
    push fs
    push gs
    pushad
;
    mov si,ds:hf_proc_sel
    mov ds,esi
    mov fs,esi
    mov es,ds:pf_map_sel
    mov gs,ds:pf_file_sel
;
    call WaitForReq
    jc msDone
;
    call LockMap
    call SyncMap
    pushf
    call UnlockMap
    popf

msDone:
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
MapSel   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           UpdateMapSel
;
;       DESCRIPTION:    Update map file
;
;       PARAMETERS:     DS             Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

UpdateMapSel      Proc far
    push ds
    push es
    push fs
    push gs
    pushad
;
    mov si,ds:hf_proc_sel
    mov ds,esi
    mov fs,esi
    mov es,ds:pf_map_sel
    mov gs,ds:pf_file_sel
    call UpdateMap
;
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
UpdateMapSel   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GrowMapSel
;
;       DESCRIPTION:    Grow map file
;
;       PARAMETERS:     DS             Handle interface
;                       EDX:EAX        Position
;                       ECX            Size
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GrowMapSel      Proc far
    push ds
    push es
    push fs
    push gs
    pushad
;
    mov si,ds:hf_proc_sel
    mov ds,esi
    mov fs,esi
    mov es,ds:pf_map_sel
    mov gs,ds:pf_file_sel
;
    call WaitForGrow
    jc gmsDone
;
    call LockMap
    call SyncMap
    pushf
    call UnlockMap
    popf

gmsDone:
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
GrowMapSel   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           ReadHandleSel
;
;       DESCRIPTION:    Read handle
;
;       PARAMETERS:     DS              Handle interface
;                       ES:EDI          Buffer
;                       ECX             Size
;
;       RETURNS:        ECX             Count
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ReadHandleSel    Proc far
    push ds
    push fs
    push ebx
    push edx
    push esi
    push ebp
;
    mov ebp,ds:hf_user_handle
    mov ds,ds:hf_proc_sel
    mov bx,flat_data_sel
    mov fs,ebx
;
    dec ebp
    shl ebp,3
;
    mov esi,ds:pf_map_linear
    mov eax,fs:[esi].fm_handle_ptr
    add eax,OFFSET fh_pos_arr
    add ebp,eax
    mov eax,fs:[ebp]
    mov edx,fs:[ebp+4]
;
    push eax
    push edx
    push ebp
;
    mov ebx,ds
    xor ebp,ebp
    call VfsRead
;
    pop ebp
    pop edx
    pop eax
;
    add eax,ecx
    adc edx,0
;
    mov fs:[ebp],eax
    mov fs:[ebp+4],edx
;
    pop ebp
    pop esi
    pop edx
    pop ebx
    pop fs
    pop ds
    ret
ReadHandleSel    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           WriteHandleSel
;
;       DESCRIPTION:    Write handle
;
;       PARAMETERS:     DS              Handle interface
;                       ES:EDI          Buffer
;                       ECX             Size
;
;       RETURNS:        ECX             Count
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

WriteHandleSel    Proc far
    push ds
    push fs
    push ebx
    push edx
    push esi
    push ebp
;
    mov ebp,ds:hf_user_handle
    mov ds,ds:hf_proc_sel
    mov bx,flat_data_sel
    mov fs,ebx
;
    dec ebp
    shl ebp,3
;
    mov esi,ds:pf_map_linear
    mov eax,fs:[esi].fm_handle_ptr
    add eax,OFFSET fh_pos_arr
    add ebp,eax
    mov eax,fs:[ebp]
    mov edx,fs:[ebp+4]
;
    push eax
    push edx
    push ebp
;
    mov ebx,ds
    xor ebp,ebp
    call VfsWrite
;
    pop ebp
    pop edx
    pop eax
;
    add eax,ecx
    adc edx,0
;
    mov fs:[ebp],eax
    mov fs:[ebp+4],edx
;
    pop ebp
    pop esi
    pop edx
    pop ebx
    pop fs
    pop ds
    ret
WriteHandleSel    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           PollHandleSel
;
;       DESCRIPTION:    Poll handle
;
;       PARAMETERS:     DS              Handle interface
;                       ES:EDI          Buffer
;                       ECX             Size
;
;       RETURNS:        ECX             Count
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

PollHandleSel    Proc far
    push ds
    push fs
    push ebx
    push edx
    push esi
    push ebp
;
    mov ebp,ds:hf_user_handle
    mov ds,ds:hf_proc_sel
    mov bx,flat_data_sel
    mov fs,ebx
;
    dec ebp
    shl ebp,3
;
    mov esi,ds:pf_map_linear
    mov eax,fs:[esi].fm_handle_ptr
    add eax,OFFSET fh_pos_arr
    add ebp,eax
    mov eax,fs:[ebp]
    mov edx,fs:[ebp+4]
;
    push eax
    push edx
    push ebp
;
    mov ebx,ds
    xor ebp,ebp
    call VfsRead
;
    pop ebp
    pop edx
    pop eax
;
    pop ebp
    pop esi
    pop edx
    pop ebx
    pop fs
    pop ds
    ret
PollHandleSel    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GetPosSel
;
;       DESCRIPTION:    Get handle pos
;
;       PARAMETERS:     DS              Handle interface
;
;       RETURNS:        EDX:EAX         Position
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetPosSel    Proc far
    push ds
    push esi
;
    mov eax,ds:hf_user_handle
    dec eax
    shl eax,3
;
    mov ds,ds:hf_proc_sel
    mov esi,ds:pf_map_linear
    mov edx,flat_data_sel
    mov ds,edx
;
    mov edx,ds:[esi].fm_handle_ptr
    add edx,OFFSET fh_pos_arr
    add edx,eax
    mov eax,ds:[edx]
    mov edx,ds:[edx+4]
;
    pop esi
    pop ds
    ret
GetPosSel    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SetPosSel
;
;       DESCRIPTION:    Set handle pos
;
;       PARAMETERS:     DS              Handle interface
;                       EDX:EAX         Position
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SetPosSel    Proc far
    push ds
    push ebx
    push ecx
    push esi
;
    mov ebx,ds:hf_user_handle
    dec ebx
    shl ebx,3
;
    mov ds,ds:hf_proc_sel
    mov esi,ds:pf_map_linear
    mov ecx,flat_data_sel
    mov ds,ecx
;
    mov ecx,ds:[esi].fm_handle_ptr
    add ecx,OFFSET fh_pos_arr
    add ebx,ecx
    mov ds:[ebx],eax
    mov ds:[ebx+4],edx
;
    pop esi
    pop ecx
    pop ebx
    pop ds
    ret
SetPosSel    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GetSizeSel
;
;       DESCRIPTION:    Get handle size
;
;       PARAMETERS:     DS              Handle interface
;
;       RETURNS:        EDX:EAX         Position
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetSizeSel    Proc far
    push ds
    push edi
;
    mov ds,ds:hf_file_sel
    mov edi,ds:kf_info_linear
    mov ax,flat_sel
    mov ds,eax
    mov eax,ds:[edi].fi_size
    mov edx,ds:[edi].fi_size+4       
;
    pop edi
    pop ds
    ret
GetSizeSel  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SetSizeSel
;
;       DESCRIPTION:    Set file size
;
;       PARAMETERS:     DS              Handle interface
;                       EDX:EAX         Size
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SetSizeSel    Proc far
    push ds
    push ebx
    push ecx
;
    mov ds,ds:hf_file_sel
    push eax
    GetThreadHandle
    movzx ecx,ax
    pop eax
;
    mov ebx,REQ_SIZE
    call AddReq
    jc sssDone
;
    WaitForSignal

sssDone:
    pop ecx
    pop ebx
    pop ds
    ret
SetSizeSel    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           IsEofSel
;
;       DESCRIPTION:    Is eof?
;
;       PARAMETERS:     DS              Handle interface
;
;       RETURNS:        EAX             0 = false, 1 = true
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

IsEofSel    Proc far
    push ds
    push es
    push esi
;
    mov ax,flat_sel
    mov es,eax
;
    mov eax,ds:hf_user_handle
    dec eax
    shl eax,3
;
    push ds
    mov ds,ds:hf_proc_sel
    mov esi,ds:pf_map_linear
    pop ds
;
    mov edx,es:[esi].fm_handle_ptr
    add edx,OFFSET fh_pos_arr
    add edx,eax
    mov eax,es:[edx]
    mov edx,es:[edx+4]
;
    mov ds,ds:hf_file_sel
    mov esi,ds:kf_info_linear
    sub eax,ds:[esi].fi_size
    sbb edx,ds:[esi].fi_size+4       
    jc ieNo

ieYes:
    mov eax,1
    jmp ieDone

ieNo:
    xor eax,eax

ieDone:
    clc
;
    pop esi
    pop es
    pop ds
    ret
IsEofSel  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GetCreateSel
;
;       DESCRIPTION:    Get handle create time
;
;       PARAMETERS:     DS              Handle interface
;
;       RETURNS:        EDX:EAX         Tics
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetCreateSel    Proc far
    push ds
    push edi
;
    mov ds,ds:hf_file_sel
    mov edi,ds:kf_info_linear
    mov ax,flat_sel
    mov ds,eax
    mov eax,ds:[edi].fi_create
    mov edx,ds:[edi].fi_create+4       
;
    pop edi
    pop ds
    ret
GetCreateSel  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GetModifySel
;
;       DESCRIPTION:    Get handle modidy time
;
;       PARAMETERS:     DS              Handle interface
;
;       RETURNS:        EDX:EAX         Tics
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetModifySel    Proc far
    push ds
    push edi
;
    mov ds,ds:hf_file_sel
    mov edi,ds:kf_info_linear
    mov ax,flat_sel
    mov ds,eax
    mov eax,ds:[edi].fi_modify
    mov edx,ds:[edi].fi_modify+4       
;
    pop edi
    pop ds
    ret
GetModifySel  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GetAccessSel
;
;       DESCRIPTION:    Get handle access time
;
;       PARAMETERS:     DS              Handle interface
;
;       RETURNS:        EDX:EAX         Tics
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetAccessSel    Proc far
    push ds
    push edi
;
    mov ds,ds:hf_file_sel
    mov edi,ds:kf_info_linear
    mov ax,flat_sel
    mov ds,eax
    mov eax,ds:[edi].fi_access
    mov edx,ds:[edi].fi_access+4       
;
    pop edi
    pop ds
    ret
GetAccessSel  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CloseHandleSel
;
;       DESCRIPTION:    Close handle sel
;
;       PARAMETERS:     DS              Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CloseHandleSel      Proc near
    push ds
    push eax
    push ebx
    push edx
;
    mov ebx,ds:hf_user_handle
    or ebx,ebx
    jz choDone
;
    mov ds,ds:hf_proc_sel
    call SyncFileSize
;
    mov edx,ds:pf_map_linear
    mov eax,flat_data_sel
    mov ds,eax
    mov edx,ds:[edx].fm_handle_ptr
    add edx,OFFSET fh_bitmap
;
    dec ebx
    lock btr ds:[edx],ebx
    jc choDone
;
    int 3

choDone:
    pop edx
    pop ebx
    pop eax
    pop ds
    ret
CloseHandleSel      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           FreeHandleSel
;
;       DESCRIPTION:    Free handle sel
;
;       PARAMETERS:     DS              Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

FreeHandleSel      Proc far
    push es
    push eax
    push ebx
    push edx
;
    call CloseHandleSel
;
    mov ebx,ds:hf_proc_index
    cmp ebx,PROC_HANDLE_COUNT
    jbe fhProcHighOk
;
    int 3

fhProcHighOk:
    sub ebx,1
    jae fhProcLowOk
;
    int 3

fhProcLowOk:
    mov eax,ds
    mov es,eax
    mov ds,ds:hf_proc_sel
    FreeMem
;
    mov edx,ds
    mov es,edx
    mov ds,ds:pf_file_sel
    EnterSection ds:kf_entry_section
;
    sub es:pf_ref_count,1
    jnz fhLeave
;
    xor ax,ax
    xchg ax,ds:[2*ebx].kf_sel_arr
    cmp ax,dx
    je fhSelOk
;
    int 3

fhSelOk:
    xor eax,eax
    xchg eax,ds:[4*ebx].kf_proc_arr
;
    btr ds:kf_proc_bitmap,ebx
    jc fhBitOk
;
    int 3

fhBitOk:
    mov ds,edx
    call DeleteProcSel
;
    mov ds,ds:pf_file_sel
    FreeMem
;
    sub ds:kf_ref_count,1
    jnz fhLeave
;
    LeaveSection ds:kf_entry_section
;
    call CloseFileObj
    jmp fhOk

fhLeave:
    LeaveSection ds:kf_entry_section
    jmp fhOk

fhFail:
    stc

fhOk:
    clc

fhDone:
    pop edx
    pop ebx
    pop eax
    pop es
    ret
FreeHandleSel    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           InitHandleSel
;
;       DESCRIPTION:    Init handle sel
;
;       PARAMETERS:     ES              Handle interface
;                       EBX             Map index
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

InitHandleSel   Proc near
    inc ebx
    mov es:hf_user_handle,ebx
;
    mov es:hui_dup_proc, OFFSET DupSel
    mov es:hui_dup_proc+4,cs
;
    mov es:hui_clone1_proc, OFFSET CloneSel1
    mov es:hui_clone1_proc+4,cs
;
    mov es:hui_clone2_proc, OFFSET CloneSel2
    mov es:hui_clone2_proc+4,cs
;
    mov es:hui_exec1_proc, OFFSET ExecSel1
    mov es:hui_exec1_proc+4,cs
;
    mov es:hui_exec2_proc, OFFSET ExecSel2
    mov es:hui_exec2_proc+4,cs
;
    mov es:hui_delete_proc, OFFSET DeleteHandleObj
    mov es:hui_delete_proc+4,cs
;
    mov es:hui_get_map_proc, OFFSET GetMapSel
    mov es:hui_get_map_proc+4,cs
;
    mov es:hui_map_proc, OFFSET MapSel
    mov es:hui_map_proc+4,cs
;
    mov es:hui_update_map_proc, OFFSET UpdateMapSel
    mov es:hui_update_map_proc+4,cs
;
    mov es:hui_grow_map_proc, OFFSET GrowMapSel
    mov es:hui_grow_map_proc+4,cs
;
    mov es:hui_read_proc, OFFSET ReadHandleSel
    mov es:hui_read_proc+4,cs
;
    mov es:hui_write_proc, OFFSET WriteHandleSel
    mov es:hui_write_proc+4,cs
;
    mov es:hui_poll_proc, OFFSET PollHandleSel
    mov es:hui_poll_proc+4,cs
;
    mov es:hui_get_pos_proc, OFFSET GetPosSel
    mov es:hui_get_pos_proc+4,cs
;
    mov es:hui_set_pos_proc, OFFSET SetPosSel
    mov es:hui_set_pos_proc+4,cs
;
    mov es:hui_get_size_proc, OFFSET GetSizeSel
    mov es:hui_get_size_proc+4,cs
;
    mov es:hui_set_size_proc, OFFSET SetSizeSel
    mov es:hui_set_size_proc+4,cs
;
    mov es:hui_get_create_time_proc, OFFSET GetCreateSel
    mov es:hui_get_create_time_proc+4,cs
;
    mov es:hui_get_modify_time_proc, OFFSET GetModifySel
    mov es:hui_get_modify_time_proc+4,cs
;
    mov es:hui_get_access_time_proc, OFFSET GetAccessSel
    mov es:hui_get_access_time_proc+4,cs
;
    mov es:hui_is_eof_proc, OFFSET IsEofSel
    mov es:hui_is_eof_proc+4,cs
;
    mov es:hui_free_proc, OFFSET FreeHandleSel
    mov es:hui_free_proc+4,cs
;
    ret
InitHandleSel   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           CreateHandleObj
;
;           DESCRIPTION:    Create proc object
;
;           PARAMETERS:     DS         Proc interface
;                           EAX        Size of oebject
;                           EDX        Linear address of object
;
;           RETURNS:        AX         Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CreateHandleObj    Proc near
    push ds
    push es
    push ebx
    push ecx
;
    push ds
    AllocateLdt
    pop ds
;
    or bx,4
    mov ecx,eax
    CreateDataSelector32
    mov es,ebx
    call InitHandleObj
;
    mov es:hf_proc_sel,ds
;
    mov eax,ds:pf_index
    mov es:hf_proc_index,eax
;
    mov ds,ds:pf_file_sel
    mov es:hf_file_sel,ds
;
    mov eax,es
;
    pop ecx
    pop ebx
    pop es
    pop ds
    ret
CreateHandleObj   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SavePos
;
;       DESCRIPTION:    Save position
;
;       PARAMETERS:     DS              Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SavePos   Proc near
    push ds
    push es
    push eax
    push edx
;
    mov es,ds:hf_proc_sel
    mov edx,es:pf_map_linear
;
    mov ax,flat_data_sel
    mov es,eax
;
    mov eax,ds:hf_user_handle
    dec eax
    shl eax,3
;
    mov edx,es:[edx].fm_handle_ptr
    add edx,OFFSET fh_pos_arr
    add edx,eax
;
    mov eax,es:[edx]
    mov ds:hf_temp_pos,eax
;
    mov eax,es:[edx+4]
    mov ds:hf_temp_pos+4,eax
;
    pop edx
    pop eax
    pop es
    pop ds
    ret
SavePos  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           RestorePos
;
;       DESCRIPTION:    Restore position
;
;       PARAMETERS:     DS              Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

RestorePos   Proc near
    push ds
    push es
    push eax
    push edx
;
    mov es,ds:hf_proc_sel
    mov edx,es:pf_map_linear
;
    mov ax,flat_data_sel
    mov es,eax
;
    mov eax,ds:hf_user_handle
    dec eax
    shl eax,3
;
    mov edx,es:[edx].fm_handle_ptr
    add edx,OFFSET fh_pos_arr
    add edx,eax
;
    mov eax,ds:hf_temp_pos
    mov es:[edx].fh_pos_arr,eax
;
    mov eax,ds:hf_temp_pos+4
    mov es:[edx].fh_pos_arr+4,eax
;
    pop edx
    pop eax
    pop es
    pop ds
    ret
RestorePos  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           DupSel
;
;       DESCRIPTION:    Dup handle sel
;
;       PARAMETERS:     DS              Handle interface
;
;       RETURNS:        NC
;                         AX            Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

DupSel      Proc far
    push ds
    push es
    push ebx
    push ecx
    push edx
    push esi
    push edi
;
    mov bx,flat_data_sel
    mov es,ebx
;
    mov ax,ds:hui_io_mode
    push eax
;
    mov eax,ds:hf_user_handle
    dec eax
    shl eax,3
;
    mov ds,ds:hf_proc_sel
    mov esi,ds:pf_map_linear
;
    mov edx,es:[esi].fm_handle_ptr
    add edx,OFFSET fh_pos_arr
    add edx,eax
    mov eax,es:[edx]
    mov edx,es:[edx+4]
;
    push edx
    push eax
;
    mov edx,es:[esi].fm_handle_ptr
    add edx,OFFSET fh_bitmap
    mov ecx,15
    xor esi,esi

dusLoop:
    mov eax,es:[edx]
    cmp eax,-1
    je dusNext
;
    not eax
    bsf ebx,eax
;
    lock bts es:[edx],ebx
    jc dusLoop
;
    inc ds:pf_ref_count
;
    add ebx,esi
    mov esi,ebx
    mov edx,ds:pf_map_linear
    mov edx,es:[edx].fm_handle_ptr
    shl esi,3
    add edx,esi
    add edx,OFFSET fh_pos_arr
;
    pop eax
    mov es:[edx],eax
    add edx,4
;
    pop eax
    mov es:[edx],eax
;
    mov eax,SIZE handle_file
    AllocateSmallLinear
;
    call CreateHandleObj
    mov es,eax
;
    call InitHandleSel
;
    pop eax
    mov es:hui_io_mode,ax
    mov eax,es
    clc
    jmp dusDone

dusNext:
    add esi,32
    add edx,4
    sub ecx,1
    jnz dusLoop
;
    add esp,12
    stc

dusDone:
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop es
    pop ds
    ret
DupSel      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CloneSel1
;
;       DESCRIPTION:    Clone handle sel, step 1
;
;       PARAMETERS:     DS              Handle interface
;                       EDX             Process handle sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CloneSel1      Proc far
    call SavePos
    ret
CloneSel1      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CloneSel2
;
;       DESCRIPTION:    Clone handle sel, step 2
;
;       PARAMETERS:     DS              Handle interface
;                       EDX             Process handle sel
;
;       RETURNS:        NC
;                         AX            Cloned handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CloneSel2      Proc far
    push ds
    push es
    push fs
    push ebx
    push ecx
    push edx
    push esi
    push edi
;
    mov eax,ds
    mov fs,eax
    mov es,ds:hf_proc_sel
    mov ds,ds:hf_file_sel
;
    EnterSection ds:kf_entry_section
;
    call FindProcSel
    jnc csCopy
;
    mov bx,es:pf_map_sel
    FreeLdt
;
    mov ebx,es
    mov eax,flat_data_sel
    mov es,eax
    FreeLdt
;
    inc ds:kf_ref_count
;
    call CreateProcSel
    call AllocateProcHandle

csCopy:
    LeaveSection ds:kf_entry_section
;
    mov bx,flat_data_sel
    mov es,ebx
;
    mov ds,eax
    mov esi,ds:pf_map_linear
;
    mov edx,es:[esi].fm_handle_ptr
    add edx,OFFSET fh_bitmap
    mov ecx,15
    xor esi,esi

csLoop:
    mov eax,es:[edx]
    cmp eax,-1
    je csNext
;
    not eax
    bsf ebx,eax
;
    lock bts es:[edx],ebx
    jc csLoop
;
    inc ds:pf_ref_count
;
    add ebx,esi
    mov esi,ebx
    mov edx,ds:pf_map_linear
    mov edx,es:[edx].fm_handle_ptr
    shl esi,3
    add edx,esi
;
    mov eax,fs:hf_temp_pos
    mov es:[edx].fh_pos_arr,eax
;
    mov eax,fs:hf_temp_pos+4
    mov es:[edx].fh_pos_arr+4,eax
;
    mov ax,flat_sel
    mov es,eax
;
    mov eax,SIZE handle_file
    AllocateSmallLinear
;
    mov ecx,SIZE handle_file
    xor esi,esi
    mov edi,edx
    rep movs es:[edi],fs:[esi]
;
    mov ebx,fs
    mov ecx,SIZE handle_file
    CreateDataSelector32
    mov fs,ebx
;
    mov fs:hui_ref_count,0
    mov fs:hf_proc_sel,ds
;
    mov eax,ds:pf_index
    mov fs:hf_proc_index,eax
;
    mov eax,ebx
    clc
    jmp csDone

csNext:
    add esi,32
    add edx,4
    sub ecx,1
    jnz csLoop
;
    stc

csDone:
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop fs
    pop es
    pop ds
    ret
CloneSel2      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           ExecSel1
;
;       DESCRIPTION:    Exec handle sel, step 1
;
;       PARAMETERS:     DS              Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ExecSel1      Proc far
    push es
    push eax
;
    call SavePos
;
    xor ax,ax
    xchg ax,ds:hf_proc_sel
    or ax,ax
    jz esDone1
;
    push ds
    mov ds,eax
    call DeleteProcSel
    mov es,eax
    pop ds
    FreeMem

esDone1:
    clc
;
    pop eax
    pop es
    ret
ExecSel1      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           ExecSel2
;
;       DESCRIPTION:    Exec handle sel, step 2
;
;       PARAMETERS:     DS              Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ExecSel2      Proc far
    push ds
    push eax
    push ebx
    push edx
;
    mov ax,ds:hf_proc_sel
    or ax,ax
    jnz esDone2
;
    mov ebx,ds:hf_proc_index
    cmp ebx,PROC_HANDLE_COUNT
    jbe esProcHighOk
;
    int 3

esProcHighOk:
    sub ebx,1
    jae esProcLowOk
;
    int 3

esProcLowOk:
    push ds
    mov ds,ds:hf_file_sel
    call CreateProcSel
    mov ds:[2*ebx].kf_sel_arr,ax
    mov ds,eax
    mov ds:pf_index,ebx
    pop ds
    mov ds:hf_proc_sel,ax

esDone2:
    call RestorePos
;
    mov ebx,ds:hf_user_handle
    dec ebx
;
    mov ds,eax
    inc ds:pf_ref_count
    mov edx,ds:pf_map_linear
;
    mov ax,flat_sel
    mov ds,eax
    mov edx,ds:[edx].fm_handle_ptr
    bts ds:[edx].fh_bitmap,ebx
    clc
;
    pop edx
    pop ebx
    pop eax
    pop ds
    ret
ExecSel2      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CreateHandleSel
;
;       DESCRIPTION:    Create handle sel
;
;       PARAMETERS:     DS              Handle proc interface
;                       CX              Access
;
;       RETURNS:        NC
;                         AX            Handle interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CreateHandleSel      Proc near
    push es
    push ebx
    push ecx
    push edx
    push esi
    push edi
;
    mov edi,ecx
    mov bx,flat_data_sel
    mov es,ebx
    mov edx,ds:pf_map_linear
    mov edx,es:[edx].fm_handle_ptr
    add edx,OFFSET fh_bitmap
    mov ecx,15
    xor esi,esi

chsLoop:
    mov eax,es:[edx]
    cmp eax,-1
    je chsNext
;
    not eax
    bsf ebx,eax
;
    lock bts es:[edx],ebx
    jc chsLoop
;
    add ebx,esi
;
    mov esi,ebx
    mov edx,ds:pf_map_linear
    mov edx,es:[edx].fm_handle_ptr
    shl esi,3

    add edx,esi
    add edx,OFFSET fh_pos_arr
    xor eax,eax
    mov es:[edx],eax
    add edx,4
    mov es:[edx],eax
;
    mov eax,SIZE handle_file
    AllocateSmallLinear
;
    call CreateHandleObj
    mov es,eax
;
    call InitHandleSel
    clc
    jmp chsDone

chsNext:
    add esi,32
    add edx,4
    sub ecx,1
    jnz chsLoop
;
    stc

chsDone:
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop es
    ret
CreateHandleSel      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           InsertSysArr
;
;           DESCRIPTION:    Insert new file into sys array
;
;           PARAMETERS:     AX          Sys interface
;                           
;           RETURNS:        NC          Added to list
;                           CY          Already in list
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

InsertSysArr    Proc near
    push ds
    push eax
    push ebx
    push ecx
    push edx
;
    mov ebx,SEG data
    mov ds,ebx
    EnterSection ds:sys_section
;
    mov ecx,SYS_HANDLE_COUNT
    mov ebx,OFFSET sys_handle_arr
    mov dx,ds:[ebx+2*SYS_HANDLE_COUNT-2]
    or dx,dx
    jz isaLoop
;
    int 3

isaLoop:
    mov dx,ds:[ebx+ecx]
    or dx,dx
    jz isaNext
;
    cmp dx,ax
    je isaFound
    ja isaNext
;
    add ebx,ecx

isaNext:
    shr ecx,1
    test cl,1
    jz isaLoop
;
    mov dx,ds:[ebx]
    or dx,dx
    jz isaInsert
;
    cmp dx,ax
    je isaFound
    ja isaInsert
;
    add ebx,2

isaInsert:
    xchg ax,ds:[ebx]
    add ebx,2
    or ax,ax
    jnz isaInsert
;
    clc
    jmp isaLeave

isaFound:
    stc

isaLeave:
    LeaveSection ds:sys_section
;
    pop edx
    pop ecx
    pop ebx
    pop eax
    pop ds
    ret
InsertSysArr    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           RemoveSysArr
;
;           DESCRIPTION:    Remove file from sys array
;
;           PARAMETERS:     AX          Sys interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

RemoveSysArr    Proc near
    push ds
    push eax
    push ebx
    push ecx
    push edx
;
    mov ebx,SEG data
    mov ds,ebx
    EnterSection ds:sys_section
;
    mov ecx,SYS_HANDLE_COUNT
    mov ebx,OFFSET sys_handle_arr

rsaLoop:
    mov dx,ds:[ebx+ecx]
    or dx,dx
    jz rsaNext
;
    cmp dx,ax
    je rsaFound
    ja rsaNext
;
    add ebx,ecx

rsaNext:
    shr ecx,1
    test cl,1
    jz rsaLoop
;
    mov dx,ds:[ebx]
    cmp dx,ax
    je rsaRemove
;
    int 3

rsaFound:
    add ebx,ecx

rsaRemove:
    mov ax,ds:[ebx+2]
    mov ds:[ebx],ax
    add ebx,2
    or ax,ax
    jnz rsaRemove
;
    LeaveSection ds:sys_section
;
    pop edx
    pop ecx
    pop ebx
    pop eax
    pop ds
    ret
RemoveSysArr    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           FindProcSel
;
;       DESCRIPTION:    Find proc sel
;
;       PARAMETERS:     DS              File sel
;                       EDX             Handle linear
;
;       RETURNS:        NC
;                         AX            Proc sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

FindProcSel      Proc near
    push ecx
    push esi
    push edi
;
    mov ecx,PROC_BITMAP_COUNT  
    mov esi,OFFSET kf_proc_bitmap
    mov edi,OFFSET kf_proc_arr

fpLoop:
    mov eax,ds:[esi]
    or eax,eax
    jz fpNext
;
    push ecx
    mov ecx,32

fpeLoop:
    cmp edx,ds:[edi]
    jne fpeNext
;
    pop ecx
    sub edi,OFFSET kf_proc_arr
    shr edi,2
    mov ax,ds:[2*edi].kf_sel_arr
    clc
    jmp fpDone

fpeNext:
    add edi,4
    loop fpeLoop
;
    pop ecx
    jmp fpCont

fpNext:
    add edi,4*32

fpCont:
    add esi,4
    loop fpLoop
;
    stc

fpDone:
    pop edi
    pop esi
    pop ecx
    ret
FindProcSel    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CreateProcSel
;
;       DESCRIPTION:    Create proc sel
;
;       PARAMETERS:     DS              File sel
;
;       RETURNS:        AX            Proc sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CreateProcSel   Proc near
    push es
    push ebx
    push ecx
    push edx
    push esi
    push edi
    push ebp
;
    mov ax,system_data_sel
    mov es,ax
    mov ebx,es:flat_base
;
    mov ax,flat_data_sel
    mov es,eax
;
    mov eax,1000h
    AllocateBigLinear
    mov ebp,edx
;
    mov eax,3000h
    AllocateLocalLinear
;
    sub edx,ebx
    mov edi,edx
;
    mov eax,-1
    mov ecx,3Dh
    rep stosd
;
    xor eax,eax
    mov ecx,7C3h
    rep stosd
;
    mov eax,edx
    add eax,1000h
    mov es:[edx].fm_handle_ptr,eax
    add eax,1000h
    mov es:[edx].fm_info_ptr,eax
    mov es:[edx].fm_update,0
;
    mov ax,flat_data_sel
    mov es,eax
    mov eax,edx
    add eax,1000h
    mov ecx,eax
    add eax,OFFSET fh_futex
    mov es:[eax].fs_handle,0
    mov es:[eax].fs_val,-1
    mov es:[eax].fs_counter,0
    mov es:[eax].fs_owner,0
    add ecx,1000h
    add ecx,OFFSET fi_name
    mov es:[eax].fs_sect_name,ecx
;
    push ebx
    push edx
;
    add edx,ebx
    add edx,2000h
    mov eax,ds:kf_info_phys
    mov ebx,ds:kf_info_phys+4
    or ax,865h
    SetPageEntry
;
    sub edx,2000h
    GetPageEntry
    and ax,0F000h
    or ax,865h
    SetPageEntry
;
    mov edx,ebp
    and ax,0F000h
    or ax,63h
    SetPageEntry
;
    mov eax,SIZE process_file
    AllocateBigLinear
;
    push ds
    AllocateLdt
    pop ds
;
    or bx,4
    mov ecx,eax
    CreateDataSelector32
    mov es,ebx
;
    mov es:pf_index,0
    mov es:pf_ref_count,0
;
    pop edx
    pop ebx
;
    xor eax,eax
    xor edi,edi
    mov ecx,SIZE process_file
    push ecx
    shr ecx,2
    rep stosd
    pop ecx
    and ecx,3
    rep stosb
;
    mov ecx,240
    mov es:pf_free_count,cl
;
    mov edi,OFFSET pf_free_arr
    mov al,cl
    dec al

cvmsLoop:
    stosb
    dec al
    loop cvmsLoop
;
    mov es:pf_flat_base,ebx
    mov es:pf_map_linear,edx
    mov es:pf_prog_sel,si
    mov es:pf_file_sel,ds
    mov es:pf_handle,0
    mov es:pf_ref_count,0
;
    push ds
    AllocateLdt
    pop ds
    or bx,4
    mov ecx,1000h
    mov edx,ebp
    CreateDataSelector32
    mov es:pf_map_sel,bx
    mov eax,es
;
    pop ebp
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop es
    ret
CreateProcSel      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           DeleteProcSel
;
;       DESCRIPTION:    Delete proc sel
;
;       PARAMETERS:     DS              Proc interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

DeleteProcSel   Proc near
    push es
    push eax
    push ebx
    push ecx
    push edx
;
    call DeleteMap
;
    push ds
    mov ds,ds:pf_map_sel
    mov ax,flat_data_sel
    mov es,eax
    mov ebx,ds:fm_handle_ptr
    add ebx,OFFSET fh_futex
    mov eax,es:[ebx].fs_handle
    or eax,eax
    jz dpsPop
;
    CleanupFutex

dpsPop:
    pop ds
;
    mov es,ds:pf_map_sel
    FreeMem
;
    mov edx,ds:pf_map_linear
    add edx,ds:pf_flat_base
    mov ecx,3000h
    FreeLinear
;
    pop edx
    pop ecx
    pop ebx
    pop eax
    pop es
    ret
DeleteProcSel      Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           ReadKernelObj
;
;       DESCRIPTION:    Read kernel file
;
;       PARAMETERS:     DS              Kernel interface
;                       EDX:EAX         Position
;                       ES:EDI          Buffer
;                       ECX             Size
;
;       RETURNS:        ECX             Count
;                       EDX:EAX         New position
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ReadKernelObj    Proc far
    push ds
    push es
    push fs
    push ebx
    push esi
    push ebp
;
    push eax
    push edx
;
    movzx ebx,ds:hki_file_sel
    mov fs,ds:hkf_map_sel
    xor esi,esi
    xor ebp,ebp
    call KernelRead
;
    pop edx
    pop eax
;
    add eax,ecx
    adc edx,0
    clc
;
    pop ebp
    pop esi
    pop ebx
    pop fs
    pop es
    pop ds
    ret
ReadKernelObj    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           WriteKernelObj
;
;       DESCRIPTION:    Write kernel file
;
;       PARAMETERS:     DS              Kernel interface
;                       EDX:EAX         Position
;                       ES:EDI          Buffer
;                       ECX             Size
;
;       RETURNS:        ECX             Count
;                       EDX:EAX         New position
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

WriteKernelObj    Proc far
    push ds
    push es
    push fs
    push ebx
    push esi
    push ebp
;
    mov fs,ds:hki_file_sel
    mov ebx,fs:kf_info_linear
    mov si,flat_sel
    mov fs,esi
    test fs:[ebx].fi_flags,FI_FLAG_READ_ONLY
    jz wkoWrite
;
    xor ecx,ecx
    stc
    jmp wkoDone

wkoWrite:
    push eax
    push edx
;
    movzx ebx,ds:hki_file_sel
    mov fs,ds:hkf_map_sel
    xor esi,esi
    xor ebp,ebp
    call KernelWrite
;
    pop edx
    pop eax
;
    add eax,ecx
    adc edx,0
    clc

wkoDone:
    pop ebp
    pop esi
    pop ebx
    pop fs
    pop es
    pop ds
    ret
WriteKernelObj    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           DupKernelObj
;
;           DESCRIPTION:    Dup kernel to user handle obj
;
;           PARAMETERS:     DS              Kernel interface
;                   
;           RETURNS:        AX              New handle interface
;                           
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

DupKernelObj Proc far
    push ds
    push edx
;
    mov ds,ds:hki_file_sel
;
    EnterSection ds:kf_entry_section
;
    push ds
    mov edx,proc_handle_sel
    mov ds,edx
    mov edx,ds:ph_linear
    pop ds
;
    call FindProcSel
    jnc dkoProcOk
;
    inc ds:kf_ref_count
;
    call CreateProcSel
    call AllocateProcHandle

dkoProcOk:
    mov es,eax
    add es:pf_ref_count,1
;
    LeaveSection ds:kf_entry_section
;
    mov ds,eax
    call CreateHandleSel

dkoDone:
    pop edx
    pop ds
    ret
DupKernelObj Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GetKernelSizeObj
;
;       DESCRIPTION:    Get kernel handle size
;
;       PARAMETERS:     DS              Kernel interface
;
;       RETURNS:        EDX:EAX         Position
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetKernelSizeObj    Proc far
    push ds
    push edi
;
    mov ds,ds:hki_file_sel
    mov edi,ds:kf_info_linear
    mov ax,flat_sel
    mov ds,eax
    mov eax,ds:[edi].fi_size
    mov edx,ds:[edi].fi_size+4       
;
    pop edi
    pop ds
    ret
GetKernelSizeObj  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           SetKernelSizeObj
;
;       DESCRIPTION:    Set kernel file size
;
;       PARAMETERS:     DS              Kernel interface
;                       EDX:EAX         Size
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

SetKernelSizeObj    Proc far
    push ds
    push ebx
    push ecx
;
    mov ds,ds:hki_file_sel
    push eax
    GetThreadHandle
    movzx ecx,ax
    pop eax
;
    mov ebx,REQ_SIZE
    call AddReq
    jc sksDone
;
    WaitForSignal

sksDone:
    pop ecx
    pop ebx
    pop ds
    ret
SetKernelSizeObj    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           GetKernelTimeObj
;
;       DESCRIPTION:    Get kernel handle time
;
;       PARAMETERS:     DS              Kernel interface
;
;       RETURNS:        EDX:EAX         Tics
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

GetKernelTimeObj    Proc far
    push ds
    push edi
;
    mov ds,ds:hki_file_sel
    mov edi,ds:kf_info_linear
    mov ax,flat_sel
    mov ds,eax
    mov eax,ds:[edi].fi_modify
    mov edx,ds:[edi].fi_modify+4       
;
    pop edi
    pop ds
    ret
GetKernelTimeObj  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CloseKernelSel
;
;       DESCRIPTION:    Close kernel sel
;
;       PARAMETERS:     DS              Kernel interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CloseKernelSel  Proc near
    push ds
    push es
    pushad
;
    mov es,ds:hkf_map_sel
    mov ds,ds:hki_file_sel
;
    mov ebx,OFFSET fm_sorted_arr
    mov ecx,240

ckmLoop:
    mov al,es:[ebx]
    cmp al,-1
    je ckmUnlink
;
    movzx esi,al
    add esi,OFFSET kfm_ref_arr
    movzx edi,al
    shl edi,4
    add edi,OFFSET fm_entry_arr    
    call CheckKernelDirtyMap
    call FreeKernelMap
    jmp ckmLoop

ckmNext:
    inc ebx
    loop ckmLoop

ckmUnlink:
    call UpdateKernelUnlinked
;
    FreeMem
;
    popad
    pop es
    pop ds
    ret
CloseKernelSel  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CloseKernelObj
;
;       DESCRIPTION:    Close kernel file
;
;       PARAMETERS:     DS              Kernel interface
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CloseKernelObj  Proc far
    push es
    push eax
    push ebx
    push edx
;
    call CloseKernelSel
;
    sub ds:hki_ref_count,1
    jnz fksDone
;
    mov ebx,ds
    mov dx,ds:hki_file_sel
    mov ds,edx
;
    EnterSection ds:kf_entry_section
;
    xor ax,ax
    xchg ax,ds:kf_kernel_sel
    cmp ax,bx
    je fksDel
;
    int 3

fksDel:
    mov es,eax
    mov ds,edx
    FreeMem
;
    sub ds:kf_ref_count,1
    jnz fksLeaveOk
;
    LeaveSection ds:kf_entry_section
;
    call CloseFileObj
    clc
    jmp fksDone

fksFail:
    stc
    jmp fksDone

fksLeaveOk:
    LeaveSection ds:kf_entry_section
    clc

fksDone:
    pop edx
    pop ebx
    pop eax
    pop es
    ret
CloseKernelObj   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;       
;
;       NAME:           CreateKernelObj
;
;       DESCRIPTION:    Create kernel obj
;
;       PARAMETERS:     DS              File sel
;
;       RETURNS:        NC
;                         AX            Kernel handle sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CreateKernelObj   Proc near
    push es
    push ebx
    push ecx
    push edx
    push esi
    push edi
;
    mov ax,flat_sel
    mov es,eax
;
    mov eax,SIZE kernel_file_map
    AllocateBigLinear
    mov edi,edx
;
    mov eax,-1
    mov ecx,3Dh
    rep stosd
;
    xor eax,eax
    mov ecx,3C3h
    rep stosd
;
    mov ecx,SIZE kernel_file_map - 1000h
    rep stosb
;
    mov eax,ds:kf_info_linear
    mov es:[edx].fm_handle_ptr,eax
    mov es:[edx].fm_info_ptr,20h
    mov es:[edx].fm_update,0
;
    AllocateGdt
    mov ecx,SIZE kernel_file_map
    CreateDataSelector32
    mov es,bx
;
    mov ecx,240
    mov es:kfm_free_count,cl
;
    mov edi,OFFSET kfm_free_arr
    mov al,cl
    dec al

ckmiLoop:
    stosb
    dec al
    loop ckmiLoop
;
    mov eax,SIZE handle_kernel_file
    AllocateSmallGlobalMem
    call InitKernelObj
;
    mov es:hki_file_sel,ds
;
    mov es:hki_read_proc,OFFSET ReadKernelObj
    mov es:hki_read_proc+4,cs
;
    mov es:hki_write_proc,OFFSET WriteKernelObj
    mov es:hki_write_proc+4,cs
;
    mov es:hki_dup_proc,OFFSET DupKernelObj
    mov es:hki_dup_proc+4,cs
;
    mov es:hki_get_size_proc, OFFSET GetKernelSizeObj
    mov es:hki_get_size_proc+4,cs
;
    mov es:hki_set_size_proc, OFFSET SetKernelSizeObj
    mov es:hki_set_size_proc+4,cs
;
    mov es:hki_get_time_proc, OFFSET GetKernelTimeObj
    mov es:hki_get_time_proc+4,cs
;
    mov es:hki_free_proc,OFFSET CloseKernelObj
    mov es:hki_free_proc+4,cs
;
    mov es:hkf_map_linear,edx
    mov es:hkf_map_sel,bx
;
    mov eax,es
;
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop es
    ret
CreateKernelObj   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           AllocateProcHandle
;
;           DESCRIPTION:    Allocate proc handle
;
;           PARAMETERS:     DS          File sel
;                           AX          Proc sel
;                           EDX         Proc handle linear
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

AllocateProcHandle     Proc near
    push es
    pushad
;
    mov ebp,eax
    mov esi,edx
;
    mov ecx,PROC_BITMAP_COUNT  
    xor edi,edi
    mov bx,OFFSET kf_proc_bitmap

alphLoop:
    mov eax,ds:[bx]
    not eax
    bsf edx,eax
    jnz alphOk
;
    add bx,4
    add edi,32
;
    loop alphLoop
;
    stc
    jmp alphDone

alphOk:
    add edx,edi
    lock bts ds:kf_proc_bitmap,edx
    jc alphLoop
;
    mov ebx,edx
    mov ds:[4*ebx].kf_proc_arr,esi
    mov ds:[2*ebx].kf_sel_arr,bp
;
    mov es,ebp
    inc ebx
    mov es:pf_index,ebx
    clc

alphDone:
    popad
    pop es
    ret
AllocateProcHandle  Endp   

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           OpenVfsFile
;
;           DESCRIPTION:    Open VFS file
;
;           PARAMETERS:     ES:EDI      Filename
;                           CX          Mode
;                           
;           RETURNS:        DS          Sys handle obj
;                           NC          Success
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

OpenVfsFile    Proc near
    push es
    push fs
    push gs
    push eax
    push ecx
    push edx
    push esi
    push edi
    push ebp
;
    mov eax,es
    mov gs,eax
;
    call GetPathDrive
    jc ovfFail
;
    call GetDrivePart
    or bx,bx
    jz ovfFail
;
    mov ah,es:[edi]
    cmp ah,'/'
    je ovfRoot
;
    cmp ah,'\'
    je ovfRoot

ovfRel:
    call GetRelDir
    jmp ovfHasStart

ovfRoot:
    inc edi
    xor ax,ax

ovfHasStart:
    mov esi,edi
    mov fs,bx
    mov ds,fs:vfsp_disc_sel
;
    push ecx
    xor ecx,ecx
    movzx eax,ax
    call AllocateMsg
    pop ecx
    jc ovfFail

ovfCopyPath:
    lods byte ptr gs:[esi]
    stosb
    or al,al
    jnz ovfCopyPath
;
    test cx,O_CREAT
    jz ovfOpen

ovfCreate:
    push ecx
    mov eax,VFS_CREATE_FILE
    call RunMsg
    pop ecx
    jnc ovfFound
    jmp ovfFail

ovfOpen:
    push ecx
    mov eax,VFS_OPEN_FILE
    call RunMsg
    pop ecx
    jc ovfFail

ovfFound:
    call GetFileSel
    jc ovfFail
;
    mov ds,eax
    EnterSection ds:kf_entry_section
    call InsertSysArr
    jnc ovfHandleOk
;
    call SendDerefReq

ovfHandleOk:
    LeaveSection ds:kf_entry_section
;
    clc
    jmp ovfDone

ovfFail:
    xor eax,eax
    mov ds,eax
    stc

ovfDone:
    pop ebp
    pop edi
    pop esi
    pop edx
    pop ecx
    pop eax
    pop gs
    pop fs
    pop es
    ret
OpenVfsFile   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           OpenUserVfsFile
;
;           DESCRIPTION:    Open user file
;
;           PARAMETERS:     ES:EDI      Filename
;                           CX          Mode
;                           
;           RETURNS:        DS          Handle obj
;                           NC          Success
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public OpenUserVfsFile

OpenUserVfsFile    Proc near
    push es
    push eax
    push edx
;
    call OpenVfsFile
    jc ouvfDone
;
    EnterSection ds:kf_entry_section
;
    push ds
    mov edx,proc_handle_sel
    mov ds,edx
    mov edx,ds:ph_linear
    pop ds
;
    call FindProcSel
    jnc ouvfProcOk
;
    inc ds:kf_ref_count
;
    call CreateProcSel
    call AllocateProcHandle

ouvfProcOk:
    mov es,eax
    add es:pf_ref_count,1
;
    LeaveSection ds:kf_entry_section
;
    mov ds,eax
    call CreateHandleSel
    jc ouvfFail
;
    mov ds,eax
    clc
    jmp ouvfDone
    
ouvfFail:

ouvfDone:
    pop edx
    pop eax
    pop es
    ret
OpenUserVfsFile   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           IsReadOnlyVfsFile
;
;           DESCRIPTION:    Check if file is on a read-only file system
;
;           PARAMETERS:     DS          Handle obj
;
;           RETURNS:        CY          Read-only
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public IsReadOnlyVfsFile

IsReadOnlyVfsFile    Proc near
    push ds
    push eax
    push edi
;
    mov ds,ds:hf_file_sel
    mov edi,ds:kf_info_linear
    mov ax,flat_sel
    mov ds,eax
    test ds:[edi].fi_flags,FI_FLAG_READ_ONLY
    clc
    jz irofDone
;
    stc

irofDone:
    pop edi
    pop eax
    pop ds
    ret
IsReadOnlyVfsFile    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           OpenKernelVfsFile
;
;           DESCRIPTION:    Open kernel file
;
;           PARAMETERS:     ES:EDI      Filename
;                           CX          Mode
;                           
;           RETURNS:        DS          Kernel handle obj
;                           NC          Success
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public OpenKernelVfsFile

OpenKernelVfsFile    Proc near
    push eax
;
    call OpenVfsFile
    jc okvfDone
;
    mov ax,ds:kf_kernel_sel
    or ax,ax
    jnz okvfKernOk
;
    inc ds:kf_ref_count
    call CreateKernelObj
    jc okvfDone
;
    mov ds:kf_kernel_sel,ax

okvfKernOk:
    mov ds,eax
    inc ds:hki_ref_count

okvfDone:
    pop eax
    ret
OpenKernelVfsFile    Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;       NAME:           init_client_file
;
;       description:    Init file
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public init_client_file

init_client_file    Proc near
    mov bx,SEG data
    mov es,ebx
    InitSection es:sys_section
;
    mov edi,OFFSET sys_handle_arr
    mov ecx,SYS_HANDLE_COUNT
    xor ax,ax
    rep stosw
;
    mov ebx,cs
    mov ds,ebx
    mov es,ebx
    GetSelectorBaseSize
    AllocateGdt
    CreateDataSelector32
    mov fs,bx
;
    mov ebx,OFFSET make_dir16
    mov esi,OFFSET make_dir32
    mov edi,OFFSET make_dir_name
    mov dx,virt_es_in
    mov ax,make_dir_nr
    LinkUserGate
    mov dword ptr fs:org_make_dir,eax
    mov word ptr fs:org_make_dir+4,dx
;
    mov ebx,OFFSET delete_file16
    mov esi,OFFSET delete_file32
    mov edi,OFFSET delete_file_name
    mov dx,virt_es_in
    mov ax,delete_file_nr
    LinkUserGate
    mov dword ptr fs:org_delete,eax
    mov word ptr fs:org_delete+4,dx
;
    mov ebx,fs
    xor eax,eax
    mov fs,eax
    FreeGdt    
    ret
init_client_file    Endp

code    ENDS

    END
