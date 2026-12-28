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
; IP.ASM
; IP protocol
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

INCLUDE protseg.def
INCLUDE system.def
INCLUDE ..\driver.def
INCLUDE ..\user.def
INCLUDE ..\os.def
INCLUDE ..\user.inc
INCLUDE ..\os.inc
INCLUDE system.inc
INCLUDE ip.inc
INCLUDE udp.inc

    extrn init_task_dhcp:near
    extrn InitTaskCache:far
    extrn InitTaskDns:far
    extrn InitTaskMdns:far
    extrn init_task_icmp:near
    extrn init_task_udp:near
    extrn init_task_ntp:near
    extrn init_task_tcp:near
    extrn init_task_syslog:near
    extrn dhcp_link_up:near

    extrn InitCache:far
    extrn IsDhcpDone:near
    extrn IsDhcpEnabled:near
    extrn CalcUdpCheckSum:near

Reverse MACRO
    xchg al,ah
    rol eax,16
    xchg al,ah
        ENDM

data    SEGMENT byte public 'DATA'

my_ip               DD ?
bc_ip               DD ?
ip_mask             DD ?
gateway             DD ?
reroute_src         DD ?
reroute_dst         DD ?
reroute_ip          DD ?
ip_handle               DW ?
curr_id             DW ?
host_name_sel       DW ?
host_env_sel        DW ?
protocol_count      DW ?
protocol_arr        DW 16 DUP(?)
dhcp_no_netmask     DB ?

data    ENDS

_TEXT    SEGMENT byte public 'CODE'

.386p
    
    assume cs:_TEXT


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           CalcCheckSum
;
;           DESCRIPTION:    Calculate checksum for UDP
;
;           PARAMETERS:     AX          Checksum in
;                           CX          Size of data
;                           ES:EDI      Data
;
;           RETURNS:        AX          Checksum out
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public CalcCheckSum

CalcCheckSum    Proc near
    push ds
    push ecx
    push edx
    push esi
;
    mov esi,es
    mov ds,esi
    mov esi,edi
    mov dx,ax
    shr ecx,1
    pushf
    clc
checksum_loop:
    lodsw
    adc dx,ax
    loop checksum_loop
    adc dx,0
    adc dx,0
    popf
    jnc calc_checksum_done
    xor ah,ah
    lodsb
    add dx,ax
    adc dx,0
    adc dx,0
calc_checksum_done:
    mov ax,dx
;
    pop esi
    pop edx
    pop ecx
    pop ds
    ret
CalcCheckSum    Endp
        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           CalcHeaderChecksum
;
;       Purpose:        Calculate checksum for IP header
;
;       Parameters:         DS:EDI   IP header
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

CalcHeaderChecksum    Proc near
    push eax
    push ecx
    push edx
    push esi
;    
    mov ds:[edi].ip_checksum,0
    movzx ecx,ds:[edi].ip_hdr_ver
    and cl,0Fh
    shl cl,1
    mov esi,edi
    xor dx,dx
    clc
    
calc_hdr_checksum_loop:
    lodsw
    adc     dx,ax
    loop calc_hdr_checksum_loop
;       
    adc dx,0
    adc dx,0
    not dx
    mov ds:[edi].ip_checksum,dx
;
    pop esi
    pop edx
    pop ecx
    pop eax      
    ret
CalcHeaderChecksum    Endp    

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           ConvertOne
;
;           description:    Convert one digit
;
;           RETURNS:        AL          Digit
;                           SS:EBP   Result buffer
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ConvertOne      Proc near
    push eax
    push ecx
;
    cmp al,100
    jb conv_10_cond
;
    xor ah,ah
    mov cl,100
    div cl
    add al,'0'
    mov [ebp],al
    inc ebp
    mov al,ah
    jmp conv_10

conv_10_cond:   
    cmp al,10
    jb conv_1

conv_10:
    xor ah,ah
    mov cl,10
    div cl
    add al,'0'
    mov [ebp],al
    inc ebp
    mov al,ah

conv_1:
    add al,'0'
    mov [ebp],al
    inc ebp
;
    pop ecx
    pop eax
    ret
ConvertOne      Endp


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           WriteIpEnv
;
;           description:    Write IP address to sys-env
;
;           RETURNS:        EDX         IP address
;                           ES:EDI  Variabel name
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public WriteIpEnv

WriteIpEnv      Proc near
    push ds
    push es
    pushad
    sub esp,20
    mov ebp,esp
;
    mov al,dl
    call ConvertOne
    mov al,'.'
    mov [ebp],al
    inc ebp
    shr edx,8
;
    mov al,dl
    call ConvertOne
    mov al,'.'
    mov [ebp],al
    inc ebp
    shr edx,8
;
    mov al,dl
    call ConvertOne
    mov al,'.'
    mov [ebp],al
    inc ebp
    shr edx,8
;
    mov al,dl
    call ConvertOne
    xor al,al
    mov [ebp],al
;
    OpenSysEnv
;
    mov eax,es
    mov ds,eax
    mov esi,edi
    mov eax,ss
    mov es,eax
    mov edi,esp
    AddEnvVar
    CloseEnv
;
    add esp,20
    popad
    pop es
    pop ds
    ret
WriteIpEnv      Endp


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           GetPppIP
;
;           description:    Get PPP IP address
;
;           RETURNS:        NC          Valid
;                           EDX         My Internet IP address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

get_ppp_ip_name DB 'Get PPP IP',0

get_ppp_ip      Proc far
    push ds
    mov dx,SEG data
    mov ds,dx
    mov edx,ds:my_ip
    clc
    pop ds
    ret
get_ppp_ip      Endp


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           GetPppDns
;
;           description:    Get PPP DNS IP address
;
;           RETURNS:        EAX         Primary DNS IP address
;                           EDX         Secondary DNS IP address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

get_ppp_dns_name    DB 'Get PPP DNS IP',0

get_ppp_dns     Proc far
    xor eax,eax
    xor edx,edx
    ret
get_ppp_dns     Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           hook_ip
;
;       Purpose:        register IP receiver callback
;
;       Parameters:     AL          Protocol
;                       ES:EDI      Receiver callback
;                           AX          Size of options
;                           BX          Id
;                           CX          Size of data
;                           EDX         Source IP address
;                           DS:ESI      Options
;                           ES:EDI      Data
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

hook_ip_name    DB 'Hook IP',0

hook_ip Proc far
    push ds
    push es
    push eax
    push ebx
;
    push eax
    mov ebx,es
    mov eax,SIZE ip_protocol_data
    AllocateSmallGlobalMem
    mov dword ptr es:prot_callback,edi
    mov word ptr es:prot_callback+4,bx
    pop eax
    mov es:prot_id,al
;
    mov eax,SEG data
    mov ds,eax
    movzx ebx,ds:protocol_count
    inc ds:protocol_count
    add ebx,ebx
    mov ds:[ebx].protocol_arr,es
;
    pop ebx
    pop eax
    pop es
    pop ds
    ret
hook_ip Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           get_ip_address
;
;       Purpose:        Get IP address of my node
;
;       Returns:        EDX         IP address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

get_ip_address_name     DB 'Get IP Address',0

get_ip_address  Proc far
    push ds
;
    mov edx,SEG data
    mov ds,edx
    mov edx,ds:my_ip
;
    pop ds
    ret
get_ip_address  Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           get_gateway
;
;       Purpose:        Get IP address of gateway
;
;       Returns:        EDX         IP address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

get_gateway_name    DB 'Get Gateway',0

get_gateway     Proc far
    push ds
;
    mov edx,SEG data
    mov ds,edx
    mov edx,ds:gateway
;
    pop ds
    ret
get_gateway     Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           get_ip_mask
;
;       Purpose:        Get IP mask
;
;       Returns:        EDX         IP mask
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

get_ip_mask_name    DB 'Get IP Mask',0

get_ip_mask     Proc far
    push ds
;
    mov edx,SEG data
    mov ds,edx
    mov edx,ds:ip_mask
;
    pop ds
    ret
get_ip_mask     Endp
        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           create_ip_header
;
;       Purpose:        create an IP header, and allocate space for data
;
;       Parameters:     AL          Protocol
;                       AH          Time to live
;                       ECX         Size of data
;                       EDX         Destination IP
;                       DS:ESI  Options
;
;       Returns:        ES:EDI  Ip data
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

create_ip_header_name   DB 'Create IP Header',0

create_ip_header    Proc far
    push ds
    push fs
    push eax
    push ebx
    push ecx
    push esi
    push ebp

create_header_dhcp_loop:
    call IsDhcpDone
    jnc create_header_dhcp_done
;
    push eax
    mov ax,10
    WaitMilliSec
    pop eax
    jmp create_header_dhcp_loop

create_header_dhcp_done:
    push ds
    push eax
    push ecx
    mov ecx,SIZE ip_header
    push esi
create_header_opt_loop:
    mov al,[esi]
    or al,al
    jz create_header_alloc
    inc esi
    inc ecx
    cmp al,1
    jz create_header_opt_loop
;
    movzx eax,byte ptr [esi]
    dec al
    add ecx,eax
    add esi,eax
    jmp create_header_opt_loop

create_header_alloc:    
    pop esi
    mov ebx,ecx
    dec ecx
    and ecx,NOT 3
    add ecx,4
    mov eax,ecx
    pop ecx
    add eax,ecx
;
    push eax
    push ebx
    mov ecx,eax
    mov ebx,SEG data
    mov fs,ebx
    mov bx,fs:ip_handle
;
    cmp edx,fs:my_ip
    je create_header_local
;
    cmp dl,127
    je create_header_local
;
    mov al,dl
    and al,0F0h
    cmp al,0E0h                 ; multicast, use gateway driver
    jne create_header_unicast
;
    mov eax,fs:gateway
    or eax,eax
    jnz create_header_gw
    jmp create_header_fail_pop

create_header_unicast:
    push edx
    and edx,fs:ip_mask
    mov eax,fs:my_ip
    and eax,fs:ip_mask
    cmp eax,edx
    pop edx
    je create_header_not_ppp
;
    mov eax,fs:gateway
    or eax,eax
    jz create_header_ppp

create_header_gw:
    push ds
    push esi
    push eax
    mov eax,ss
    mov ds,eax
    mov esi,esp
    GetNetBuffer
    jc create_header_gw_pop
;       
    mov eax,fs:my_ip
    mov es:[edi].ip_source,eax

create_header_gw_pop:
    pop eax
    pop esi
    pop ds
    jnc create_header_fill
    jmp create_header_fail_pop

create_header_local:
    mov edi,6
    mov eax,ecx
    add eax,edi
    AllocateSmallGlobalMem
    mov es:[edi].ip_source,edx
    jmp create_header_fill

create_header_ppp:
    GetPppBuffer
;       
    push edx
    GetPppIp
    mov es:[edi].ip_source,edx
    pop edx
    jmp create_header_fill

create_header_not_ppp:
    push ds
    push esi
    push edx
    mov eax,ss
    mov ds,eax
    mov esi,esp
    GetNetBuffer
    jc create_header_local_pop
;       
    mov eax,fs:my_ip
    mov es:[edi].ip_source,eax

create_header_local_pop:
    pop edx
    pop esi
    pop ds
    jnc create_header_fill
    jmp create_header_fail_pop

create_header_fill:
    mov ebp,edi
    mov es:[0],di
    pop eax
    dec ax
    shr ax,2
    inc ax
    or al,40h
    mov es:[edi].ip_hdr_ver,al
    mov es:[edi].ip_tos,0
    pop eax
    xchg al,ah
    mov es:[edi].ip_size,ax
    mov es:[edi].ip_frags,40h
    pop eax
    mov es:[edi].ip_ttl,ah
    mov es:[edi].ip_proto,al
    mov es:[edi].ip_checksum,0
    mov eax,SEG data
    mov ds,eax
    mov ax,ds:curr_id
    inc ds:curr_id
    xchg al,ah
    mov es:[edi].ip_id,ax
    mov es:[edi].ip_dest,edx

create_header_ip_done:
    pop ds
;
    add edi,SIZE ip_header
create_header_copy_opt:
    mov al,[esi]
    or al,al
    jz create_header_pad
    movs byte ptr es:[edi],ds:[esi]
    cmp al,1
    je create_header_copy_opt
    movzx ecx,byte ptr [esi]
    rep movs byte ptr es:[edi],ds:[esi]
    jmp create_header_copy_opt

create_header_pad:
    mov esi,edi
    sub esi,ebp
    xor al,al
create_header_pad_loop:
    test si,3
    jz create_header_ok
    stos byte ptr es:[edi]
    inc si
    jmp create_header_pad_loop          

create_header_fail_pop:
    xor eax,eax
    mov es,eax
    xor edi,edi
    pop eax
    pop eax
    pop eax
    pop ds
    stc
    jmp create_header_done

create_header_ok:
    clc

create_header_done:
    pop ebp
    pop esi
    pop ecx
    pop ebx
    pop eax
    pop fs
    pop ds  
    ret
create_ip_header    Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           send_ip_data
;
;       Purpose:        send IP data
;
;       Parameters:     ES          Data selector, IP datagram
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

send_ip_data_name       DB 'Send IP Data',0

send_ip_data    Proc far
    push ds
    push fs
    push eax
    push ebx
    push edx
    push ecx
    push esi
    push edi
;
    mov ax,es
    mov ds,ax
    movzx edi,ds:[0]
    call CalcHeaderChecksum
;
    movzx ecx,ds:[edi].ip_size
    xchg cl,ch
;
    mov eax,SEG data
    mov fs,eax
    mov bx,fs:ip_handle
    mov eax,ds:[edi].ip_dest
    cmp eax,fs:my_ip
    je send_self
;
    cmp al,127
    je send_self
;
    push eax
    and al,0F0h
    cmp al,0E0h
    pop eax
    je send_multicast
;
    and eax,fs:ip_mask
    mov esi,fs:my_ip
    and esi,fs:ip_mask
    cmp eax,esi
    je send_local_net
;
    mov eax,fs:gateway
    or eax,eax
    jnz send_gateway

send_ppp:       
    SendPpp
    jmp send_done

send_gateway:
    mov eax,fs
    mov ds,eax
    mov esi,OFFSET gateway
    SendNet
    jmp send_done

send_self:
    xor eax,eax
    mov ds,ax
    mov eax,cs
    push eax                    ; far frame: CS, then EIP from near call
    call near ptr Receive
;
    xor eax,eax
    mov ds,eax
    FreeMem
    jmp send_done

send_local_net:
    push ds:[edi].ip_dest
    mov eax,ss
    mov ds,eax
    mov esi,esp
    SendNet
    pop eax
    jmp send_done

send_multicast:
    call get_gateway_driver
    jc send_done
;
    mov eax,ds:[edi].ip_dest
    sub esp,8                   ; MAC = 01:00:5E + low 23 bits of IP
    mov byte ptr ss:[esp],1
    mov byte ptr ss:[esp+1],0
    mov byte ptr ss:[esp+2],5Eh
    shr eax,8
    and al,7Fh
    mov ss:[esp+3],al
    mov ss:[esp+4],ah
    shr eax,16
    mov ss:[esp+5],al
;
    mov ax,fs:ip_handle
    mov fs,bx
    mov bx,ax
    mov eax,ss
    mov ds,eax
    mov esi,esp
    SendNetDriver
    add esp,8

send_done:
    pop edi
    pop esi
    pop ecx
    pop edx
    pop ebx
    pop eax
    pop fs
    pop ds
    ret
send_ip_data    Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           create_broadcast_ip
;
;       Purpose:        create a broadcast IP header, and allocate space for data
;
;       Parameters:     AL          Protocol
;                       AH          Time to live
;                       ECX         Size of data
;                       DS:ESI      Options
;                       FS          Driver handle
;
;       Returns:        ES:EDI  Ip data
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

create_broadcast_ip_name    DB 'Create Broadcast IP',0

create_broadcast_ip     Proc far
    push eax
    push ebx
    push ecx
    push esi
    push ebp
;
    push ds
    push eax
    push ecx
    mov ecx,SIZE ip_header
    push esi
create_broad_opt_loop:
    mov al,[esi]
    or al,al
    jz create_broad_alloc
    inc esi
    inc ecx
    cmp al,1
    jz create_broad_opt_loop
;
    movzx eax,byte ptr [esi]
    dec al
    add ecx,eax
    add esi,eax
    jmp create_broad_opt_loop

create_broad_alloc:     
    pop esi
    mov ebx,ecx
    dec ecx
    and ecx,NOT 3
    add ecx,4
    mov eax,ecx
    pop ecx
    add eax,ecx
;
    push eax
    push ebx
    mov ecx,eax
    mov ebx,SEG data
    mov ds,ebx
    mov bx,ds:ip_handle
    GetBroadcastBuffer
    pop eax
    pop ecx
    pop edx
    pop ds
    jc create_broad_fail

create_broad_fill:
    mov ebp,edi
    mov es:[0],di
    dec ax
    shr ax,2
    inc ax
    or al,40h
    mov es:[edi].ip_hdr_ver,al
    mov es:[edi].ip_tos,0
    xchg cl,ch
    mov es:[edi].ip_size,cx
    mov es:[edi].ip_frags,40h
    mov es:[edi].ip_ttl,dh
    mov es:[edi].ip_proto,dl
    mov es:[edi].ip_checksum,0
;
    push ds
    mov eax,SEG data
    mov ds,eax
    mov ax,ds:curr_id
    inc ds:curr_id
    xchg al,ah
    mov es:[edi].ip_id,ax
    mov eax,ds:bc_ip
    mov es:[edi].ip_source,eax
    mov es:[edi].ip_dest,-1
    pop ds
;
    add edi,SIZE ip_header
create_broad_copy_opt:
    mov al,[esi]
    or al,al
    jz create_broad_pad
    movs byte ptr es:[edi],ds:[esi]
    cmp al,1
    je create_broad_copy_opt
    movzx ecx,byte ptr [esi]
    rep movs byte ptr es:[edi],ds:[esi]
    jmp create_broad_copy_opt

create_broad_pad:
    mov esi,edi
    sub esi,ebp
    xor al,al
create_broad_pad_loop:
    test esi,3
    jz create_broad_ok
    stos byte ptr es:[edi]
    inc esi
    jmp create_broad_pad_loop           

create_broad_fail:
    xor eax,eax
    mov es,eax
    xor edi,edi
    stc
    jmp create_broad_done

create_broad_ok:
    clc

create_broad_done:
    pop ebp
    pop esi
    pop ecx
    pop ebx
    pop eax
    ret
create_broadcast_ip     Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           CreateUnboundIp
;
;       Purpose:        create a broadcast IP header and use IP = 0 as source
;
;       Parameters:     AL          Protocol
;                       AH          Time to live
;                       ECX         Size of data
;                       DS:ESI      Options
;                       FS          Driver handle
;
;       Returns:        ES:EDI  Ip data
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public CreateUnboundIp

CreateUnboundIp     Proc near
    push eax
    push ebx
    push ecx
    push esi
    push ebp
;
    push ds
    push eax
    push ecx
    mov ecx,SIZE ip_header
    push esi

create_unb_broad_opt_loop:
    mov al,[esi]
    or al,al
    jz create_unb_broad_alloc
;
    inc esi
    inc ecx
    cmp al,1
    jz create_unb_broad_opt_loop
;
    movzx eax,byte ptr [esi]
    dec al
    add ecx,eax
    add esi,eax
    jmp create_unb_broad_opt_loop

create_unb_broad_alloc:
    pop esi
    mov ebx,ecx
    dec ecx
    and ecx,NOT 3
    add ecx,4
    mov eax,ecx
    pop ecx
    add eax,ecx
;
    push eax
    push ebx
    mov ecx,eax
    mov ebx,SEG data
    mov ds,ebx
    mov bx,ds:ip_handle
    GetBroadcastBuffer
    pop eax
    pop ecx
    pop edx
    pop ds
    jc create_unb_broad_fail

create_unb_broad_fill:
    mov ebp,edi
    mov es:[0],di
    dec ax
    shr ax,2
    inc ax
    or al,40h
    mov es:[edi].ip_hdr_ver,al
    mov es:[edi].ip_tos,0
    xchg cl,ch
    mov es:[edi].ip_size,cx
    mov es:[edi].ip_frags,40h
    mov es:[edi].ip_ttl,dh
    mov es:[edi].ip_proto,dl
    mov es:[edi].ip_checksum,0
;
    push ds
    mov eax,SEG data
    mov ds,eax
    mov ax,ds:curr_id
    inc ds:curr_id
    xchg al,ah
    mov es:[edi].ip_id,ax
    mov es:[edi].ip_source,0
    mov es:[edi].ip_dest,-1
    pop ds
;
    add edi,SIZE ip_header

create_unb_broad_copy_opt:
    mov al,[esi]
    or al,al
    jz create_unb_broad_pad
;
    movs byte ptr es:[edi],ds:[esi]
    cmp al,1
    je create_unb_broad_copy_opt
;
    movzx ecx,byte ptr [esi]
    rep movs byte ptr es:[edi],ds:[esi]
    jmp create_unb_broad_copy_opt

create_unb_broad_pad:
    mov esi,edi
    sub esi,ebp
    xor al,al

create_unb_broad_pad_loop:
    test esi,3
    jz create_unb_broad_ok
;
    stos byte ptr es:[edi]
    inc esi
    jmp create_unb_broad_pad_loop

create_unb_broad_fail:
    xor eax,eax
    mov es,eax
    xor edi,edi
    stc
    jmp create_unb_broad_done

create_unb_broad_ok:
    clc

create_unb_broad_done:
    pop ebp
    pop esi
    pop ecx
    pop ebx
    pop eax
    ret
CreateUnboundIp     Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           send_broadcast_ip
;
;       Purpose:        send broadcast IP data
;
;       Parameters:     ES          Data selector, IP datagram
;                       FS          Driver selector
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

send_broadcast_ip_name  DB 'Send Broadcast IP',0

send_broadcast_ip       Proc far
    push ds
    push eax
    push ebx
    push ecx
    push edi
;
    mov eax,es
    mov ds,eax
    movzx edi,word ptr ds:[0]
    call CalcHeaderChecksum
;
    movzx ecx,ds:[edi].ip_size
    xchg cl,ch
;
    mov eax,SEG data
    mov ds,eax
    mov bx,ds:ip_handle
    SendBroadcast
;
    pop edi
    pop ecx
    pop ebx
    pop eax
    pop ds
    ret
send_broadcast_ip       Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           create_driver_ip
;
;       Purpose:        create an IP header for a specific driver, and allocate space for data
;
;       Parameters:     AL          Protocol
;                       AH          Time to live
;                       ECX         Size of data
;                       EDX         IP address
;                       DS:ESI      Options
;                       FS          Driver handle
;
;       Returns:        ES:EDI  Ip data
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

create_driver_ip_name    DB 'Create Driver IP',0

create_driver_ip     Proc far
    push eax
    push ebx
    push ecx
    push esi
    push ebp
;
    push ds
    push eax
    push ecx
    mov ecx,SIZE ip_header
    push esi

create_driver_opt_loop:
    mov al,[esi]
    or al,al
    jz create_driver_alloc
    inc esi
    inc ecx
    cmp al,1
    jz create_driver_opt_loop
;
    movzx eax,byte ptr [esi]
    dec al
    add ecx,eax
    add esi,eax
    jmp create_driver_opt_loop

create_driver_alloc:
    pop esi
    mov ebx,ecx
    dec ecx
    and ecx,NOT 3
    add ecx,4
    mov eax,ecx
    pop ecx
    add eax,ecx
;
    push eax
    push ebx
    mov ecx,eax
    mov ebx,SEG data
    mov ds,ebx
    mov bx,ds:ip_handle
    GetNetDriverBuffer
    jc create_driver_no_buf
;
    mov es:[edi].ip_dest,edx

create_driver_no_buf:
    pop eax
    pop ecx
    pop edx
    pop ds
    jc create_driver_fail

create_driver_fill:
    mov ebp,edi
    mov es:[0],di
    dec ax
    shr ax,2
    inc ax
    or al,40h
    mov es:[edi].ip_hdr_ver,al
    mov es:[edi].ip_tos,0
    xchg cl,ch
    mov es:[edi].ip_size,cx
    mov es:[edi].ip_frags,40h
    mov es:[edi].ip_ttl,dh
    mov es:[edi].ip_proto,dl
    mov es:[edi].ip_checksum,0
;
    push ds
    mov eax,SEG data
    mov ds,eax
    mov ax,ds:curr_id
    inc ds:curr_id
    xchg al,ah
    mov es:[edi].ip_id,ax
    mov eax,ds:bc_ip
    mov es:[edi].ip_source,eax
    pop ds
;
    add edi,SIZE ip_header

create_driver_copy_opt:
    mov al,[esi]
    or al,al
    jz create_driver_pad
    movs byte ptr es:[edi],ds:[esi]
    cmp al,1
    je create_driver_copy_opt
    movzx ecx,byte ptr [esi]
    rep movs byte ptr es:[edi],ds:[esi]
    jmp create_driver_copy_opt

create_driver_pad:
    mov esi,edi
    sub esi,ebp
    xor al,al

create_driver_pad_loop:
    test esi,3
    jz create_driver_ok
    stos byte ptr es:[edi]
    inc esi
    jmp create_driver_pad_loop

create_driver_fail:
    xor eax,eax
    mov es,eax
    xor edi,edi
    stc
    jmp create_driver_done

create_driver_ok:
    clc

create_driver_done:
    pop ebp
    pop esi
    pop ecx
    pop ebx
    pop eax
    ret
create_driver_ip     Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           send_driver_ip
;
;       Purpose:        send driver IP data
;
;       Parameters:     ES          Data selector, IP datagram
;                       FS          Driver selector
;                       DS:ESI      Dest address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

send_driver_ip_name  DB 'Send Driver IP',0

send_driver_ip       Proc far
    push ds
    push eax
    push ebx
    push ecx
    push edi
;
    push ds
    mov eax,es
    mov ds,eax
    movzx edi,word ptr ds:[0]
    call CalcHeaderChecksum
;
    movzx ecx,ds:[edi].ip_size
    xchg cl,ch
;
    mov eax,SEG data
    mov ds,eax
    mov bx,ds:ip_handle
;
    pop ds
    SendNetDriver
;
    pop edi
    pop ecx
    pop ebx
    pop eax
    pop ds
    ret
send_driver_ip       Endp
        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           receive
;
;       Purpose:        received IP data
;
;       Parameters:         ECX         size
;                       DX          packet type
;                       DS:ESI   source address
;                       ES:EDI  data selector, IP datagram
;                       FS          driver sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

no_options      DB 0

receive Proc far
    push ds
    push fs
    push gs
    push eax
    push ebx
    push ecx
    push esi
    push ebp
;
    movzx ecx,cx
    movzx edi,di
;
    mov eax,fs
    mov gs,eax
;
    mov ebp,edi
    mov ax,es:[edi].ip_size
    xchg al,ah
    cmp ax,cx
    ja receive_done
;
    movzx ecx,es:[edi].ip_hdr_ver
    and cl,0Fh
    cmp cl,5
    jc receive_done
;
    shl cl,1
    xor bx,bx
    mov esi,edi
    clc
receive_checksum_loop:
    lods word ptr es:[esi]
    adc bx,ax
    loop receive_checksum_loop
    adc bx,0
    adc bx,0
    not bx
    or bl,bh
    jnz receive_done

receive_check_ok:
    mov eax,SEG data
    mov ds,eax
    mov eax,es:[edi].ip_source
    cmp al,127
    je receive_dhcp_done
;
    or eax,eax
    jz receive_net_add_ok
;
    mov bx,ds:ip_handle
    push edi
    lea edi,[edi].ip_source
    AddNetSourceAddress
    pop edi

receive_net_add_ok:
    call IsDhcpDone
    jnc receive_dhcp_done
;
    mov al,es:[edi].ip_proto
    cmp al,17
    jne receive_done
;
    mov al,es:[edi].ip_hdr_ver
    and al,0Fh
    shl al,2
    movzx eax,al
    mov esi,edi
    add esi,eax
;
    mov ax,es:[esi].udp_source
    xchg al,ah
    cmp ax,67
    jne receive_done
;
    mov ax,es:[esi].udp_dest
    xchg al,ah
    cmp ax,68
    jne receive_done
    jmp receive_this_node

receive_dhcp_done:
    mov eax,es:[edi].ip_dest
    rol eax,8
    cmp al,-1
    je receive_this_node
;
    ror eax,8
    cmp eax,ds:my_ip
    je receive_this_node
;
    cmp al,127
    je receive_this_node
;
    push eax
    and al,0F0h
    cmp al,0E0h                 ; multicast 224.0.0.0 - 239.255.255.255
    pop eax
    je receive_this_node
;
    push edx
    mov edx,ds:ip_mask
    not edx
    or edx,ds:my_ip
    cmp eax,edx
    pop edx
    je receive_this_node
;
    rol eax,8
    cmp al,255
    je receive_done
;
    push es
    push gs
    push edi
;
    mov eax,es
    mov gs,eax
    mov esi,edi
    movzx ecx,gs:[esi].ip_size
    xchg cl,ch
    sub ecx,SIZE ip_header
;
    mov edx,ds:reroute_src
    or edx,edx
    jz receive_not_reroute
;
    cmp edx,gs:[esi].ip_dest
    jnz receive_test_src_reroute
;
    mov al,gs:[esi].ip_proto
    cmp al,17
    jnz receive_not_reroute
;
    mov edx,gs:[esi].ip_source
    mov ds:reroute_ip,edx
;
    mov edx,ds:reroute_dst
    mov gs:[esi].ip_dest,edx
;
    push ds
    push edi
;
    mov edi,gs
    mov ds,edi
    mov edi,esi
    call CalcHeaderCheckSum
;
    mov edi,esi
    mov al,ds:[edi].ip_hdr_ver
    and al,0Fh
    shl al,2
    xor ah,ah
    add edi,SIZE ip_header
    call CalcUdpCheckSum
;
    pop edi
    pop ds
    jmp receive_not_reroute

receive_test_src_reroute:
    mov edx,ds:reroute_ip
    or edx,edx
    jz receive_not_reroute
;
    cmp edx,gs:[esi].ip_dest
    jnz receive_not_reroute
;
    mov edx,ds:reroute_dst
    cmp edx,gs:[esi].ip_source
    jnz receive_not_reroute
;
    mov al,gs:[esi].ip_proto
    cmp al,17
    jnz receive_not_reroute
;
    mov edx,ds:reroute_src
    mov gs:[esi].ip_source,edx
;
    push ds
    push edi
;
    mov edi,gs
    mov ds,edi
    mov edi,esi
    call CalcHeaderCheckSum
;
    mov edi,esi
    mov al,ds:[edi].ip_hdr_ver
    and al,0Fh
    shl al,2
    xor ah,ah
    add edi,SIZE ip_header
    call CalcUdpCheckSum
;
    pop edi
    pop ds

receive_not_reroute:
    mov esi,edi
    mov ah,gs:[esi].ip_ttl
    mov al,gs:[esi].ip_proto
    mov edx,gs:[esi].ip_dest
;
    push esi
    mov esi,cs
    mov ds,esi
    mov esi,OFFSET no_options
    CreateIpHeader
    pop esi
    jc receive_forward_fail
;
    sub edi,SIZE ip_header
    movzx ecx,gs:[esi].ip_size
    xchg cl,ch
    rep movs byte ptr es:[edi],gs:[esi]
    SendIp

receive_forward_fail:
    pop edi
    pop gs
    pop es
    jmp receive_done

receive_this_node:
    mov es:[0],bp
    movzx ecx,ds:protocol_count
    or ecx,ecx
    jz receive_done
    mov ebx,OFFSET protocol_arr

receive_prot_loop:
    mov fs,[ebx]
    mov al,fs:prot_id
    cmp al,es:[edi].ip_proto
    jne receive_prot_next
;
    mov eax,es
    mov ds,eax
    mov bx,ds:[edi].ip_id
    xchg bl,bh
    movzx ecx,ds:[edi].ip_size
    xchg cl,ch
    mov al,ds:[edi].ip_hdr_ver
    and al,0Fh
    shl al,2
    movzx eax,al
    sub ecx,eax
    mov edx,ds:[edi].ip_source
    add edi,SIZE ip_header
    mov esi,edi
    sub eax,SIZE ip_header
    add edi,eax
    call fword ptr fs:prot_callback
    jmp receive_done

receive_prot_next:
    add ebx,2
    loop receive_prot_loop
    jmp receive_done

receive_pop_fail:
    pop edx

receive_done:
    pop ebp
    pop esi
    pop ecx
    pop ebx
    pop eax
    pop gs
    pop fs
    pop ds
    ret
receive Endp


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           get_gateway_driver
;
;           description:    Get driver handle for gateway
;
;           RETURNS:        BX      Handle
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public get_gateway_driver

get_gateway_driver      Proc near
    push fs
    push eax
    push esi
;    
    mov eax,SEG data
    mov fs,eax
    mov bx,fs:ip_handle
    mov esi,OFFSET gateway
    GetNetDriver
;
    pop esi
    pop eax
    pop fs
    ret
get_gateway_driver  Endp    


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           get_host_name
;
;           description:    Get host name
;
;           RETURNS:        AX  Host name sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public get_host_name

get_host_name      Proc near
    push es
    mov ax,SEG data
    mov es,ax
    mov ax,es:host_name_sel
    pop es
    ret
get_host_name  Endp    

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           get_env_host_name
;
;           description:    Get host name from HOST environment variable
;
;           RETURNS:        AX  Host name sel, 0 if HOST is not defined
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public get_env_host_name

get_env_host_name      Proc near
    push es
    mov ax,SEG data
    mov es,ax
    mov ax,es:host_env_sel
    pop es
    ret
get_env_host_name  Endp



;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           ping_gateway
;
;           description:    Ping gateway
;
;       Parameters:     EAX     Timeout
;
;           RETURNS:        NC      OK
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public ping_gateway

ping_gateway    Proc near
    push ds
    push edx
;    
    mov dx,SEG data
    mov ds,dx
    mov edx,ds:gateway
    Ping
;
    pop edx
    pop ds
    ret
ping_gateway  Endp      


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           is_ip_in_use
;
;           description:    Check if IP is already in use
;
;       PARAMETERS:     EDX     IP
;
;           RETURNS:        NC      In use
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public is_ip_in_use

is_ip_in_use    Proc near
    push ds
    push eax
    push ebx
    push esi
;    
    mov eax,SEG data
    mov ds,eax
    mov bx,ds:ip_handle
;
    push edx
    mov eax,ss
    mov ds,eax
    mov esi,esp
;    
    IsNetAddressValid
    pop edx
;
    pop esi
    pop ebx
    pop eax
    pop ds
    ret
is_ip_in_use  Endp      


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           is_ip_local
;
;           description:    Check if a node on the local network answers ARP for IP
;
;       PARAMETERS:     EAX     Driver
;                       EDX     IP
;
;           RETURNS:        NC      Local
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public is_ip_local

is_ip_local    Proc near
    push ds
    push fs
    push eax
    push ebx
    push esi
;    
    mov fs,eax
    mov eax,SEG data
    mov ds,eax
    mov bx,ds:ip_handle
;
    push edx
    mov eax,ss
    mov ds,eax
    mov esi,esp
;    
    ProbeNetAddress
    pop edx
;
    pop esi
    pop ebx
    pop eax
    pop fs
    pop ds
    ret
is_ip_local  Endp      


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           define_ip
;
;           description:    Define IP
;
;           RETURNS:        EAX         IP address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public define_ip

define_ip       Proc near
    push es
    push eax
    push ebx
    push edx
    push esi
    push edi
;
    push ds
    mov edx,SEG data
    mov ds,edx
    mov ds:bc_ip,eax
    cmp eax,ds:my_ip
    pushf
;
    mov ds:my_ip,eax
    mov esi,OFFSET my_ip
    mov bx,ds:ip_handle
    DefineProtocolAddress
    popf
    pop ds
    je define_ip_done
;
    mov edx,eax
    mov eax,cs
    mov es,eax
    mov edi,OFFSET ip_name
    call WriteIpEnv

define_ip_done:
    pop edi
    pop esi
    pop edx
    pop ebx
    pop eax
    pop es
    ret
define_ip       Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           define_mask
;
;       Purpose:        Define IP mask
;
;       Parameters:     ECX          Size of msg
;                       ES:EDI       mask
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

define_mask     Proc far
    push ds
    push es
    push eax
    push edx
    push edi
;
    mov eax,SEG data
    mov ds,eax
    mov edx,es:[edi]
    cmp edx,ds:ip_mask
    je define_mask_done
;
    mov ds:ip_mask,edx
;
    mov eax,cs
    mov es,eax
    mov edi,OFFSET mask_name
    call WriteIpEnv

define_mask_done:
    pop edi
    pop edx
    pop eax
    pop es
    pop ds
    ret
define_mask     Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           define_gateway
;
;       Purpose:        Define gateway
;
;       Parameters:     ECX              Size of msg
;                       ES:EDI       gateway
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

define_gateway  Proc far
    push ds
    push es
    push eax
    push edx
    push edi
;
    mov eax,SEG data
    mov ds,eax
    mov edx,es:[edi]
    cmp edx,ds:gateway
    je define_gateway_done
;
    mov ds:gateway,edx
;
    mov eax,cs
    mov es,eax
    mov edi,OFFSET gateway_name
    call WriteIpEnv

define_gateway_done:
    pop edi
    pop edx
    pop eax
    pop es
    pop ds
    ret
define_gateway  Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           RebindGateway
;
;       Purpose:        Rebind gateway
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public RebindGateway

RebindGateway   Proc near        
    push ds
    push fs
    push eax
    push ebx
    push esi
;
    mov eax,SEG data
    mov fs,eax
    mov esi,OFFSET gateway
    mov bx,fs:ip_handle
    GetNetDriver
    jc rgDone
;
    mov fs,bx
    mov eax,SEG data
    mov ds,eax
    mov esi,OFFSET gateway
    mov bx,ds:ip_handle
    ReqArp

rgDone:
    pop esi
    pop ebx
    pop eax
    pop fs
    pop ds
    ret
RebindGateway   Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           RebindIp
;
;       Purpose:        Rebind IP
;
;       Parameters:     EDX             IP
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public RebindIP

RebindIP        Proc near        
    push ds
    push fs
    push eax
    push ebx
    push esi
    push ebp
    mov ebp,esp
    push edx
;
    mov eax,SEG data
    mov ds,eax
    mov eax,ss
    mov fs,eax
    lea esi,[ebp-4]
    mov bx,ds:ip_handle
    GetNetDriver
    jc riDone
;
    mov fs,bx
    mov bx,ds:ip_handle
    mov eax,ss
    mov ds,eax
    lea esi,[ebp-4]
    ReqArp

riDone:
    pop edx
    pop ebp
    pop esi
    pop ebx
    pop eax
    pop fs
    pop ds
    ret
RebindIP        Endp
        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           GetIPNumber
;
;       Purpose:        received IP data
;
;       Parameters:     ES:EDI  Name
;
;       Returns:        NC          Found
;                       EAX         IP number
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public GetIPNumber
    
GetIPNumber     Proc near
    push ds
    push ebx
    push ecx
    push esi
;
    LockSysEnv
    mov ds,bx
    xor esi,esi
find_ip:
    push edi
find_ip_loop:
    cmpsb
    jnz find_ip_next
    mov al,es:[edi]
    or al,al
    jnz find_ip_loop
    mov al,[esi]
    cmp al,'='
    je find_ip_found

find_ip_next:
    pop edi

find_ip_next_bp:
    lodsb
    or al,al
    jnz find_ip_next_bp
    mov al,[esi]
    or al,al
    jne find_ip
    xor eax,eax
    stc
    jmp find_ip_done

find_ip_found:
    pop edi
    xor ebx,ebx
    inc esi
    mov ecx,4
find_ip_decode:
    xor al,al
find_ip_digit:
    mov dl,[esi]
    inc esi
    sub dl,'0'
    jc find_ip_save
    cmp dl,10
    jnc find_ip_save
    mov ah,10
    mul ah
    add al,dl
    jmp find_ip_digit

find_ip_save:
    mov bl,al
    ror ebx,8
    loop find_ip_decode
;
    mov eax,ebx
    clc

find_ip_done:
    pushf
    UnlockSysEnv
    popf
;
    pop esi
    pop ecx
    pop ebx
    pop ds
    ret
GetIPNumber     Endp


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           GetEnvStr
;
;       Purpose:        Get environment string
;
;       Parameters:     ES:EDI  Name
;
;       Returns:        NC          Found
;                       AX          Sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public GetEnvStr

GetEnvStr     Proc near
    push ds
    push es
    push ebx
    push ecx
    push esi
    push edi
;
    LockSysEnv
    mov ds,bx
    xor esi,esi

gesRetry:
    push edi

gesLoop:
    cmpsb
    jnz gesNext
;
    mov al,es:[edi]
    or al,al
    jnz gesLoop
;
    mov al,[esi]
    cmp al,'='
    je gesFound

gesNext:
    pop edi

gesNextBp:
    lodsb
    or al,al
    jnz gesNextBp
;
    mov al,[esi]
    or al,al
    jne gesRetry
;
    stc
    jmp gesDone

gesFound:
    pop edi
    xor ebx,ebx
    inc esi
;
    xor ecx,ecx
    push esi

gesSizeLoop:
    lodsb
    or al,al
    je gesSizeOk
;
    inc ecx
    jmp gesSizeLoop

gesSizeOk:
    inc ecx
    mov eax,ecx
    AllocateSmallGlobalMem
;
    pop esi
    xor edi,edi
    rep movs byte ptr es:[edi],ds:[esi]
    mov ax,es
    clc

gesDone:
    pushf
    UnlockSysEnv
    popf
;
    pop edi
    pop esi
    pop ecx
    pop ebx
    pop es
    pop ds
    ret
GetEnvStr     Endp


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           GetValue
;
;       Purpose:        Get value from environment
;
;       Parameters:     ES:EDI  Name
;
;       Returns:        NC          Found
;                   AX      Value
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

    public GetValue

GetValue    Proc near
    push ds
    push ebx
    push ecx
    push esi
;
    LockSysEnv
    mov ds,bx
    xor esi,esi

find_val:
    push edi

find_val_loop:
    cmpsb
    jnz find_val_next
;
    mov al,es:[edi]
    or al,al
    jnz find_val_loop
    mov al,[esi]
    cmp al,'='
    je find_val_found

find_val_next:
    pop edi

find_val_next_bp:
    lodsb
    or al,al
    jnz find_val_next_bp
;
    mov al,[esi]
    or al,al
    jne find_val
;
    xor ax,ax
    stc
    jmp find_val_done

find_val_found:
    pop edi
    inc esi
    xor ax,ax

find_val_digit:
    mov bl,[esi]
    inc esi
    sub bl,'0'
    jc find_val_save
;
    cmp bl,10
    jnc find_val_save
;
    mov cx,10
    mul cx
    add al,bl
    adc ah,0
    jmp find_val_digit

find_val_save:
    clc

find_val_done:
    pushf
    UnlockSysEnv
    popf
;
    pop esi
    pop ecx
    pop ebx
    pop ds
    ret
GetValue    Endp
        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           LinkUpArp
;
;       Purpose:        Send link-up ARP identification
;
;       Parameters:     FS      Driver sel
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

link_up_arp  Proc far
    push ds
    push ebx
;    
    call dhcp_link_up
;
    call IsDhcpEnabled
    jnc link_up_done
;    
    mov ebx,SEG data
    mov ds,ebx
    mov esi,OFFSET gateway
    mov bx,ds:ip_handle
    ReqArp

link_up_done:
    pop ebx
    pop ds    
    ret
link_up_arp Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           IpToMac
;
;       Purpose:        Get Mac of IP address
;
;       Parameters:     EDX             IP
;                       ES:(E)DI        Mac buffer
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ip_to_mac_name   DB 'IP to MAC',0

ip_to_mac       proc near
    push ds
    push fs
    pushad

itmDhcpLoop:
    call IsDhcpDone
    jnc itmDhcpDone
;
    push eax
    mov ax,10
    WaitMilliSec
    pop eax
    jmp itmDhcpLoop

itmDhcpDone:
    mov ebx,SEG data
    mov fs,ebx
    mov bx,fs:ip_handle
;
    push edx
    and edx,fs:ip_mask
    mov eax,fs:my_ip
    and eax,fs:ip_mask
    cmp eax,edx
    pop edx
    stc
    jnz itmDone
;
    push es
    push edi
    push edx
    mov eax,ss
    mov ds,eax
    mov esi,esp
    GetNetAddress
;
    mov eax,es
    mov ds,eax
    mov esi,edi
;
    pop ebx
    pop edi
    pop es
    jc itmDone
;       
    rep movs byte ptr es:[edi],ds:[esi]
    clc

itmDone:
    popad
    pop fs
    pop ds  
    ret
ip_to_mac    Endp

ip_to_mac32:
    call ip_to_mac
    retf

ip_to_mac16   PROC far
    push edi
    movzx edi,di
    call ip_to_mac
    pop edi
    ret
ip_to_mac16   ENDP
        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           GetMac
;
;       Purpose:        Get Mac of local network adapter
;
;       Parameters:     ES:(E)DI        Mac buffer
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

get_mac_name   DB 'Get MAC',0

get_mac proc near
    push ds
    push fs
    pushad

gmDhcpLoop:
    call IsDhcpDone
    jnc gmDhcpDone
;
    push eax
    mov ax,10
    WaitMilliSec
    pop eax
    jmp gmDhcpLoop

gmDhcpDone:
    mov ebx,SEG data
    mov fs,ebx
    mov bx,fs:ip_handle
;
    mov edx,SEG data
    mov ds,edx
    mov edx,ds:gateway
    push edx
    mov eax,ss
    mov ds,eax
    mov esi,esp
    GetNetMac
    pop edx

gmDone:
    popad
    pop fs
    pop ds  
    ret
get_mac    Endp

get_mac32:
    call get_mac
    retf

get_mac16   PROC far
    push edi
    movzx edi,di
    call get_mac
    pop edi
    ret
get_mac16   ENDP
        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           IsCachable
;
;       Purpose:        Check if IP is cachable
;
;       Parameters:     ES:EDI      Ip address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

is_cachable     Proc far
    push ds
    push eax
    push edx
;    
    call IsDhcpDone
    jnc icCheck
;
    clc
    jmp icDone

icCheck:
    mov ax,SEG data
    mov ds,ax
    mov eax,ds:gateway
    and eax,ds:ip_mask
    mov edx,es:[edi]
    and edx,ds:ip_mask
    cmp eax,edx
    clc
    je icDone
;
    stc

icDone:
    pop edx
    pop eax
    pop ds
    ret
is_cachable     Endp

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           init_tasking
;
;           DESCRIPTION:    Init tasking
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ip_name             DB 'IP',0
mask_name           DB 'NETMASK',0
gateway_name        DB 'GATEWAY',0
dhcp_no_mask_name   DB 'DHCP.NO.NETMASK',0
host_name           DB 'HOST',0
default_host        DB 'RDOS',0

init_tasking    Proc far
    push ds
    push es
    pushad
;    
    mov eax,SEG data
    mov ds,eax
    mov eax,cs
    mov es,eax
    mov edi,OFFSET ip_name
    call GetIPNumber
    mov ds:my_ip,eax
;
    mov edi,OFFSET mask_name
    call GetIpNumber
    mov ds:ip_mask,eax
;
    mov edi,OFFSET gateway_name
    call GetIPNumber
    mov ds:gateway,eax
;
    mov edi,OFFSET host_name
    call GetEnvStr
    mov ds:host_env_sel,0
    jc iHostDefault
;
    mov ds:host_env_sel,ax
    jmp iHostOk

iHostDefault:
;
    push ds
    push es
    mov eax,5
    AllocateSmallGlobalMem
    xor edi,edi
    mov esi,OFFSET default_host
    mov ecx,5
    rep movs byte ptr es:[edi],cs:[esi]
    mov ax,es
    pop es
    pop ds
    
iHostOk:    
    mov ds:host_name_sel,ax
;
    mov ds:dhcp_no_netmask,0
    mov edi,OFFSET dhcp_no_mask_name
    call GetValue       
    jc iMaskValueOk
;
    mov ds:dhcp_no_netmask,al

iMaskValueOk:
    mov al,ds:dhcp_no_netmask
    push eax
;        
    call init_task_dhcp
;
    mov eax,cs
    mov ds,eax
    mov es,eax
;
    pop eax
    or al,al
    jnz iMaskDone
;    
    mov al,1
    mov edi,OFFSET define_mask
    AddDhcpOption

iMaskDone:
    mov al,3
    mov edi,OFFSET define_gateway
    AddDhcpOption
;
    call InitTaskCache
    call InitTaskDns
    call init_task_icmp
    call init_task_udp
    call InitTaskMdns
    call init_task_ntp
    call init_task_tcp
    call init_task_syslog
;
    popad
    pop es
    pop ds
    ret
init_tasking    Endp


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           InitIp
;
;           DESCRIPTION:    Init net driver
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

reroute_ip_src_name    DB 'REROUTE.SRC',0
reroute_ip_dst_name    DB 'REROUTE.DST',0

    public InitIp_

InitIp_    PROC near
    push ds
    push es
    push fs
    push gs
    pushad
;
    mov ebx,SEG data
    mov es,ebx
    mov ds,ebx
    mov ds:protocol_count,0
    mov ds:curr_id,1
    mov ds:reroute_ip,0
;
    mov eax,cs
    mov es,eax
    mov edi,OFFSET reroute_ip_src_name
    call GetIPNumber
    mov ds:reroute_src,eax
;
    mov edi,OFFSET reroute_ip_dst_name
    call GetIPNumber
    mov ds:reroute_dst,eax
;
    mov eax,cs
    mov ds,eax
    mov es,eax
;
    mov esi,OFFSET hook_ip
    mov edi,OFFSET hook_ip_name
    xor cl,cl
    mov ax,hook_ip_nr
    RegisterOsGate
;
    mov esi,OFFSET get_ppp_ip
    mov edi,OFFSET get_ppp_ip_name
    xor cl,cl
    mov ax,get_ppp_ip_nr
    RegisterOsGate
;
    mov esi,OFFSET get_ppp_dns
    mov edi,OFFSET get_ppp_dns_name
    xor dx,dx
    mov ax,get_ppp_dns_nr
    RegisterBimodalUserGate
;
    mov esi,OFFSET create_ip_header
    mov edi,OFFSET create_ip_header_name
    xor cl,cl
    mov ax,create_ip_header_nr
    RegisterOsGate
;
    mov esi,OFFSET send_ip_data
    mov edi,OFFSET send_ip_data_name
    xor cl,cl
    mov ax,send_ip_data_nr
    RegisterOsGate
;
    mov esi,OFFSET create_broadcast_ip
    mov edi,OFFSET create_broadcast_ip_name
    xor cl,cl
    mov ax,create_broadcast_ip_nr
    RegisterOsGate
;
    mov esi,OFFSET send_broadcast_ip
    mov edi,OFFSET send_broadcast_ip_name
    xor cl,cl
    mov ax,send_broadcast_ip_nr
    RegisterOsGate
;
    mov esi,OFFSET create_driver_ip
    mov edi,OFFSET create_driver_ip_name
    xor cl,cl
    mov ax,create_driver_ip_nr
    RegisterOsGate
;
    mov esi,OFFSET send_driver_ip
    mov edi,OFFSET send_driver_ip_name
    xor cl,cl
    mov ax,send_driver_ip_nr
    RegisterOsGate
;
    mov esi,OFFSET get_ip_address
    mov edi,OFFSET get_ip_address_name
    xor dx,dx
    mov ax,get_ip_address_nr
    RegisterBimodalUserGate
;
    mov esi,OFFSET get_gateway
    mov edi,OFFSET get_gateway_name
    xor dx,dx
    mov ax,get_gateway_nr
    RegisterBimodalUserGate
;
    mov esi,OFFSET get_ip_mask
    mov edi,OFFSET get_ip_mask_name
    xor dx,dx
    mov ax,get_ip_mask_nr
    RegisterBimodalUserGate
;
    mov ebx,OFFSET ip_to_mac16
    mov esi,OFFSET ip_to_mac32
    mov edi,OFFSET ip_to_mac_name
    mov dx,virt_es_in
    mov ax,ip_to_mac_nr
    RegisterUserGate
;
    mov ebx,OFFSET get_mac16
    mov esi,OFFSET get_mac32
    mov edi,OFFSET get_mac_name
    mov dx,virt_es_in
    mov ax,get_mac_address_nr
    RegisterUserGate
;
    mov ecx,4
    mov dx,800h
    mov eax,SEG data
    mov ds,eax
    mov ds:my_ip,0
    mov ds:bc_ip,0
    mov ds:host_name_sel,0
    mov ds:host_env_sel,0
    mov esi,OFFSET my_ip
    mov edi,OFFSET receive
    RegisterNetProtocol
    mov ds:ip_handle,bx
;
    mov eax,cs
    mov es,eax
    mov edi,OFFSET is_cachable
    SetupNetCachable
;
    mov eax,cs
    mov es,eax
    mov edi,OFFSET init_tasking
    HookInitTasking
;
    mov edi,OFFSET link_up_arp
    HookNetLinkUp
;   
    call InitCache
;
    popad
    pop gs
    pop fs
    pop es
    pop ds
    ret
InitIp_    ENDP

_TEXT    ENDS

    END
