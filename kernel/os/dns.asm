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
; DNS.ASM
; Simple client-only DNS implementation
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
INCLUDE dns.inc

Reverse MACRO
    xchg al,ah
    rol eax,16
    xchg al,ah
        ENDM

    extrn GetHostNameSize:near
    extrn FindHostByName:near
    extrn FindHostByAddress:near
    extrn DefineHostByName:near
    extrn WriteIpEnv:near
    extrn GetIPNumber:near

data    SEGMENT byte public 'DATA'

dns1            DD ?
dns2            DD ?
dns_curr_id     DW ?
dns_spinlock    spinlock_typ <>

data    ENDS

code    SEGMENT byte public 'CODE'

IFDEF __WASM__
    .686p
    .xmm2
ELSE
    .386p
ENDIF
    
    assume cs:code

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           DecodeNameRequest
;
;       Purpose:        Decode DNS name request answer
;
;       Parameters:     ES:EDI       DNS answer
;
;       Returns:        NC              ok
;                       EDX             IP address
;                       CY              error
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

DecodeNameRequest       Proc near
    push eax
    push ecx
;
    mov ax,es:[edi].dns_id
    cmp ax,fs:dns_id
    jne decode_name_temp_inv
    mov ax,es:[edi].dns_op
    xchg al,ah
    test ah,80h
    jz decode_name_temp_inv
;    
    mov dx,es:[edi].dns_qdcount
    xchg dl,dh
    cmp dx,1
    jne decode_name_temp_inv
;    
    mov dx,es:[edi].dns_ancount
    xchg dl,dh
    or dx,dx
    jz decode_name_temp_inv
;
    add edi,SIZE dns_header
    sub ecx,SIZE dns_header
    jc decode_name_temp_inv
    jz decode_name_temp_inv

decode_name_question:
    movzx eax,byte ptr es:[edi]
    or eax,eax
    jz decode_name_question_opt
;    
    add edi,eax
    sub ecx,eax
    jc decode_name_temp_inv
    inc edi
    sub ecx,1
    jz decode_name_temp_inv
    jmp decode_name_question    
    
decode_name_temp_inv:
    FreeMem
    stc
    jmp decode_name_done

decode_name_question_opt:
    add edi,1
    sub ecx,5
    jc decode_name_inv_resp
    mov ax,es:[edi]
    xchg al,ah
    cmp ax,1
    jnz decode_name_inv_resp
;    
    add edi,2
    mov ax,es:[edi]
    xchg al,ah
    cmp ax,1
    jnz decode_name_inv_resp
;
    add edi,2

decode_name_answer:
    or ecx,ecx
    jz decode_name_inv_resp
;    
    mov al,es:[edi]
    test al,80h
    jnz decode_name_answer_ref
;    
    movzx eax,al
    or eax,eax
    jz decode_name_answer_opt
;    
    add edi,eax
    sub ecx,eax
    jc decode_name_inv_resp
;    
    inc edi
    sub ecx,1
    jz decode_name_inv_resp
    jmp decode_name_answer

decode_name_answer_ref:
    add edi,2
    sub ecx,2
    jc decode_name_inv_resp

decode_name_answer_opt:
    sub ecx,SIZE dns_host_answer
    jc decode_name_inv_resp
;    
    mov ax,es:[edi].dns_atype
    xchg al,ah
    cmp ax,1
    jne decode_name_skip_answer
;    
    mov ax,es:[edi].dns_aclass
    xchg al,ah
    cmp ax,1
    jne decode_name_skip_answer
;    
    mov ax,es:[edi].dns_alen
    xchg al,ah
    cmp ax,4
    jne decode_name_inv_resp
;    
    add edi,SIZE dns_host_answer
    sub ecx,4
    jc decode_name_inv_resp
;    
    mov edx,es:[edi]
    FreeMem
    clc
    jmp decode_name_done

decode_name_skip_answer:
    mov ax,es:[edi].dns_alen
    add edi,SIZE dns_host_answer
    xchg al,ah
    movzx eax,ax
    sub ecx,eax
    jc decode_name_inv_resp
; 
    add edi,eax
    sub dx,1
    jnz decode_name_answer

decode_name_inv_resp:
    FreeMem
    stc

decode_name_done:
    pop ecx
    pop eax
    ret
DecodeNameRequest       Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           NameToIp
;
;       Purpose:        Convert host address to IP address
;
;       Parameters:         ES:(E)DI    Host name
;
;       Returns:        NC              ok
;                       EDX             IP address
;                       CY              error
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

name_to_ip_name DB 'Name To IP',0

name_to_ip      Proc near
    push ds
    push es
    push fs
    push gs
    push eax
    push ebx
    push ecx
    push esi
    push edi
    push ebp
;
    mov eax,es
    mov gs,eax
    mov ebp,edi
;
    call FindHostByName
    jc name_to_ip_lookup
;
    mov ds,eax
    mov edx,ds:host_addr
    jmp name_to_ip_done

name_to_ip_lookup:
    call GetHostNameSize
    jc name_to_ip_done
;
    push es
    push edi
    mov eax,ecx
    add eax,SIZE dns_header + SIZE dns_host_query + 2
    AllocateSmallGlobalMem
    pop esi
    pop ds
;    
    push eax
    mov edi,SIZE dns_header
    xor ecx,ecx

name_to_ip_move_loop:
    push esi
    xor cl,cl

name_to_ip_move_dot_loop:
    mov al,[esi]
    cmp al,'.'
    je name_to_ip_move_part
;    
    or al,al
    je name_to_ip_move_part
;    
    inc esi
    inc cl
    jmp name_to_ip_move_dot_loop
    
name_to_ip_move_part:
    pop esi
    mov al,cl
    stosb
    rep movs byte ptr es:[edi],ds:[esi]
    lods byte ptr [esi]
    cmp al,'.'
    je name_to_ip_move_loop
;
    xor al,al
    stosb
    mov eax,SEG data
    mov ds,eax
;    
    RequestSpinlock ds:dns_spinlock
    mov ax,ds:dns_curr_id
    inc ds:dns_curr_id
    ReleaseSpinlock ds:dns_spinlock
;    
    mov es:dns_id,ax
    mov es:dns_op,1
    mov es:dns_qdcount,100h     ; = 1
    mov es:dns_ancount,0
    mov es:dns_nscount,0
    mov es:dns_arcount,0
    mov ax,100h
    stosw                       ; qtype = 1
    stosw                       ; qclass = 1
    mov eax,es
    mov fs,eax
    pop ecx  
;
    mov edx,ds:dns1
    mov bx,53
    mov eax,2000
    push ecx
    or edx,edx
    jz name_to_ip_ppp
;    
    xor edi,edi
    QueryUdp
    jc name_to_ip_second
;
    call DecodeNameRequest
    jnc name_to_ip_ok

name_to_ip_second:
    pop ecx
    mov eax,fs
    mov es,eax
;
    mov edx,ds:dns2
    mov bx,53
    mov eax,2000
    push ecx
    or edx,edx
    jz name_to_ip_ppp
;
    xor edi,edi
    QueryUdp
    jc name_to_ip_fail
;
    call DecodeNameRequest
    jnc name_to_ip_ok

name_to_ip_ppp:
    pop ecx
    mov eax,fs
    mov es,eax
;
    GetPppDns
    mov edx,eax
    mov bx,53
    mov eax,2000
    push ecx
    or edx,edx
    jz name_to_ip_fail
;
    xor edi,edi
    QueryUdp
    jc name_to_ip_ppp_second
;
    call DecodeNameRequest
    jnc name_to_ip_ok

name_to_ip_ppp_second:
    pop ecx
    mov eax,fs
    mov es,eax
;
    GetPppDns
    mov bx,53
    mov eax,2000
    push ecx
    or edx,edx
    jz name_to_ip_fail
;
    xor edi,edi
    QueryUdp
    jc name_to_ip_fail
    call DecodeNameRequest
    jnc name_to_ip_ok

name_to_ip_fail:
    pop eax
    mov eax,fs
    mov es,eax
    xor eax,eax
    mov fs,eax
    FreeMem
    stc
    jmp name_to_ip_done

name_to_ip_ok:
    pop eax
    mov eax,fs
    mov es,eax
    xor eax,eax
    mov fs,eax
    FreeMem
    mov eax,gs
    mov es,eax
    mov edi,ebp
    call DefineHostByName
    clc

name_to_ip_done:
    pop ebp
    pop edi
    pop esi
    pop ecx
    pop ebx
    pop eax
    pop gs
    pop fs
    pop es
    pop ds
    ret
name_to_ip      Endp

name_to_ip16    Proc far
    push edi
    movzx edi,di
    call name_to_ip
    pop edi
    retf32
name_to_ip16    Endp

name_to_ip32    Proc far
    call name_to_ip
    retf32
name_to_ip32    Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           DecodeNodeRequest
;
;       Purpose:        Decode DNS node answer
;
;       Parameters:         ES:EDI      DNS answer
;
;       Returns:        NC              ok
;                       EDI             node name offset
;                       CY              error
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

DecodeNodeRequest       Proc near
    push ax
    push cx
;
    mov ax,es:[edi].dns_id
    cmp ax,fs:dns_id
    jne decode_node_temp_inv
;    
    mov ax,es:[edi].dns_op
    xchg al,ah
    test ah,80h
    jz decode_node_temp_inv
;    
    mov dx,es:[edi].dns_qdcount
    xchg dl,dh
    cmp dx,1
    jne decode_node_temp_inv
; 
    mov dx,es:[edi].dns_ancount
    xchg dl,dh
    or dx,dx
    jz decode_node_temp_inv
;    
    add edi,SIZE dns_header
    sub ecx,SIZE dns_header
    jc decode_node_temp_inv
    jz decode_node_temp_inv

decode_node_question:
    movzx eax,byte ptr es:[edi]
    or eax,eax
    jz decode_node_question_opt
;
    add edi,eax
    sub ecx,eax
    jc decode_node_temp_inv
;    
    inc edi
    sub ecx,1
    jz decode_node_temp_inv
    jmp decode_node_question    

decode_node_question_opt:
    add edi,1
    sub ecx,5
    jc decode_node_temp_inv
;    
    mov ax,es:[edi]
    xchg al,ah
    cmp ax,1
    jnz decode_node_temp_inv
;    
    add edi,2
    mov ax,es:[edi]
    xchg al,ah
    cmp ax,1
    jnz decode_node_temp_inv
;    
    add edi,2

decode_node_answer:
    or cx,cx
    jz decode_node_temp_inv
;    
    mov al,es:[edi]
    test al,80h
    jnz decode_node_answer_ref
;    
    movzx eax,al
    or eax,eax
    jz decode_node_answer_opt
;    
    add edi,eax
    sub ecx,eax
    jc decode_node_temp_inv
;    
    inc edi
    sub ecx,1
    jz decode_node_temp_inv
    jmp decode_node_answer
    
decode_node_temp_inv:
    FreeMem
    stc
    jmp decode_node_done

decode_node_answer_ref:
    add edi,2
    sub ecx,2
    jc decode_node_inv_resp

decode_node_answer_opt:
    sub ecx,SIZE dns_host_answer
    jc decode_node_inv_resp
;    
    mov ax,es:[edi].dns_atype
    xchg al,ah
    cmp ax,1
    jne decode_node_skip_answer
;    
    mov ax,es:[edi].dns_aclass
    xchg al,ah
    cmp ax,1
    jne decode_node_skip_answer
;    
    mov ax,es:[edi].dns_alen
    xchg al,ah
    cmp ax,4
    jne decode_node_inv_resp
;    
    add edi,SIZE dns_host_answer
    sub ecx,4
    jc decode_node_inv_resp
;    
    mov edx,es:[edi]
    FreeMem
    clc
    jmp decode_node_done

decode_node_skip_answer:
    mov ax,es:[edi].dns_alen
    add edi,SIZE dns_host_answer
    xchg al,ah
    movzx eax,ax
    sub ecx,eax
    jc decode_node_inv_resp
;    
    add edi,eax
    sub dx,1
    jnz decode_node_answer

decode_node_inv_resp:
    FreeMem
    stc

decode_node_done:
    pop ecx
    pop eax
    ret
DecodeNodeRequest       Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           DigitToString
;
;       Purpose:        Convert IP address to text notation
;
;       Parameters:     AL              Digit
;                       ES:EDI           Buffer
;                       ECX              Count 
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

DigitToString   Proc near
    push edi
    inc edi
    xor ecx,ecx
    xor ah,ah

digit_100_loop:
    sub al,100
    jc digit_100_done
    inc ah
    jmp digit_100_loop

digit_100_done:
    add al,100
    or ah,ah
    jz digit_10_loop
;
    add ah,'0'
    mov es:[edi],ah
    inc edi
    inc ecx
    xor ah,ah

digit_10_loop:
    sub al,10
    jc digit_10_done
    inc ah
    jmp digit_10_loop

digit_10_done:
    add al,10
    or ecx,ecx
    jnz digit_10_save
;
    or ah,ah
    jz digit1

digit_10_save:
    add ah,'0'
    mov es:[edi],ah
    inc edi
    inc ecx
    xor ah,ah

digit1:
    add al,'0'
    mov es:[edi],al
    inc ecx
    pop edi
    mov es:[edi],cl
    inc edi
    add edi,ecx
    ret
DigitToString   Endp


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           GetDns
;
;           description:    Get DNS IP address
;
;           RETURNS:        EAX         Primary DNS IP address
;                           EDX         Secondary DNS IP address
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

get_dns_name    DB 'Get DNS IP',0

get_dns Proc far
    push ds
;    
    mov edx,SEG data
    mov ds,edx
    mov eax,ds:dns1
    mov edx,ds:dns2
;    
    pop ds
    retf32
get_dns Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           IpToName
;
;       Purpose:        Convert IP address to host name
;
;       Parameters:     EDX             IP address
;                       ES:(E)DI    Host name buffer
;                       (E)CX       Size of name buffer
;
;       Returns:        NC              ok
;                       CY              error
;                       (E)AX       Length of host name
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

ip_to_name_name DB 'IP To Name',0

ReverseDomain   DB 7,'IN-ADDR',4,'ARPA',0

ip_to_name      Proc near
    push ds
    push es
    push fs
    push ebx
    push ecx
    push edx
    push esi
;
    push es
    push ecx
    push edi
;
    call FindHostByAddress
    jc ip_to_name_lookup
;
    mov ds,eax
    mov al,[ebx]
    or al,al
    jnz ip_to_name_registered

ip_to_name_lookup:
    mov ecx,29
    mov eax,ecx
    add eax,SIZE dns_header + SIZE dns_host_query + 2
    AllocateSmallGlobalMem
    mov edi,SIZE dns_header
    xor ecx,ecx
    mov al,dl
    call DigitToString
    shr edx,8
    mov al,dl
    call DigitToString
    shr edx,8
    mov al,dl
    call DigitToString
    mov al,dh
    call DigitToString      
    mov eax,cs
    mov ds,eax
    mov esi,OFFSET ReverseDomain
    mov ecx,7
    rep movsw
;
    mov eax,SEG data
    mov ds,eax
;    
    RequestSpinlock ds:dns_spinlock
    mov ax,ds:dns_curr_id
    inc ds:dns_curr_id
    ReleaseSpinlock ds:dns_spinlock
;
    mov es:dns_id,ax
    mov es:dns_op,1
    mov es:dns_qdcount,100h     ; = 1
    mov es:dns_ancount,0
    mov es:dns_nscount,0
    mov es:dns_arcount,0
    mov ax,0C00h
    stosw                       ; qtype = 12 (PTR)
    mov ax,100h
    stosw                       ; qclass = 1
    mov eax,es
    mov fs,eax
    mov ecx,edi
    mov edx,ds:dns1
    mov bx,53
    mov eax,2000
    push ecx
    or edx,edx
    jz ip_to_name_fail
;
    xor edi,edi
    QueryUdp
    jc ip_to_name_second
    call DecodeNodeRequest
    jnc ip_to_name_ok
ip_to_name_second:
    pop ecx
    mov eax,fs
    mov es,eax
    mov edx,ds:dns2
    mov bx,53
    mov eax,2000
    push ecx
;    
    or edx,edx
    jz ip_to_name_fail
;
    xor edi,edi
    QueryUdp
    jc ip_to_name_fail
    call DecodeNodeRequest
    jnc ip_to_name_ok

ip_to_name_fail:
    pop eax
    mov eax,fs
    mov es,eax
    xor eax,eax
    mov fs,eax
    FreeMem
    pop edi
    pop ecx
    pop es
    stc
    jmp ip_to_name_done

ip_to_name_ok:
    pop eax
    pop edi
    pop ecx
    pop es
;
; decode it here!
;
    mov eax,fs
    mov es,eax
    xor eax,eax
    mov fs,eax
    FreeMem
    stc
    jmp ip_to_name_done

ip_to_name_registered:
    pop edi
    pop ecx
    pop es
    xor edx,edx
    mov esi,ebx

ip_to_name_retr_loop:
    or ecx,ecx
    jz ip_to_name_retr_done
;
    dec ecx
    inc edx
    lodsb
    stos byte ptr es:[edi]
    or al,al
    jnz ip_to_name_retr_loop

ip_to_name_retr_done:
    mov eax,edx
    clc

ip_to_name_done:
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop fs
    pop es
    pop ds
    ret
ip_to_name      Endp

ip_to_name16    Proc far
    push ecx
    push edi
    movzx ecx,cx
    movzx edi,di
    call ip_to_name
    pop edi
    pop ecx
    retf32
ip_to_name16    Endp

ip_to_name32    Proc far
    call ip_to_name
    retf32
ip_to_name32    Endp

        
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;       Name:           define_dns
;
;       Purpose:        Define DNS
;
;       Parameters:     ECX          Size of msg
;                       ES:EDI       dns
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

define_dns      Proc far
    push ds
    push eax
    push ecx
    push edx
    push edi
;
    mov eax,SEG data
    mov ds,eax
    or ecx,ecx
    jz define_dns_done
;
    mov edx,es:[edi]
    cmp edx,ds:dns1
    je define_dns1_ok
;
    mov ds:dns1,edx
;
    push es
    push edi
    mov eax,cs
    mov es,eax
    mov edi,OFFSET dns1_name
    call WriteIpEnv
    pop edi
    pop es

define_dns1_ok:
    add edi,4
    sub ecx,4
    or ecx,ecx
    jz define_dns_done
;
    mov edx,es:[edi]
    cmp edx,ds:dns2
    je define_dns_done
;
    mov ds:dns2,edx
;
    push es
    mov eax,cs
    mov es,eax
    mov edi,OFFSET dns2_name
    call WriteIpEnv
    pop es

define_dns_done:
    pop edi
    pop edx
    pop ecx
    pop eax
    pop ds
    retf32
define_dns      Endp


;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;
;
;           NAME:           init_task_dns
;
;           DESCRIPTION:    Init dns driver, tasking part
;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

dns1_name           DB 'DNS1',0
dns2_name           DB 'DNS2',0

    public init_task_dns

init_task_dns    PROC near
    mov eax,SEG data
    mov ds,eax
    mov ds:dns_curr_id,1
    InitSpinlock ds:dns_spinlock
;
    mov eax,cs
    mov es,eax
;
    mov edi,OFFSET dns1_name
    call GetIPNumber
    mov ds:dns1,eax
;
    mov edi,OFFSET dns2_name
    call GetIPNumber
    mov ds:dns2,eax
;
    mov eax,cs
    mov ds,eax
    mov es,eax
;
    mov ebx,OFFSET name_to_ip16
    mov esi,OFFSET name_to_ip32
    mov edi,OFFSET name_to_ip_name
    mov dx,virt_es_in
    mov ax,name_to_ip_nr
    RegisterUserGate
;
    mov ebx,OFFSET ip_to_name16
    mov esi,OFFSET ip_to_name32
    mov edi,OFFSET ip_to_name_name
    mov dx,virt_es_in
    mov ax,ip_to_name_nr
    RegisterUserGate
;
    mov esi,OFFSET get_dns
    mov edi,OFFSET get_dns_name
    xor dx,dx
    mov ax,get_dns_nr
    RegisterBimodalUserGate
;
    mov al,6
    mov edi,OFFSET define_dns
    AddDhcpOption
;
    ret
init_task_dns    ENDP

code    ENDS

    END
