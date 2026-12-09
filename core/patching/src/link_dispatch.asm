; Shared entry thunk of every link and site head (record in r11, dispatch.h layout): gate closed bypasses to next, else calls detour inside the gate.

EXTERN olDispatchEnter:PROC
EXTERN olDispatchLeave:PROC

DISP_GATE    EQU 0
DISP_DETOUR  EQU 8
DISP_NEXT    EQU 16

FRAME_SIZE   EQU 0108h
FWD_SLOTS    EQU 16
SAVE_LINK    EQU 0A0h
SAVE_RCX     EQU 0A8h
SAVE_RDX     EQU 0B0h
SAVE_R8      EQU 0B8h
SAVE_R9      EQU 0C0h
SAVE_XMM0    EQU 0C8h
SAVE_XMM1    EQU 0D8h
SAVE_XMM2    EQU 0E8h
SAVE_XMM3    EQU 0F8h
CALLER_ARGS  EQU FRAME_SIZE + 28h

.code

ALIGN 16
olLinkDispatch PROC FRAME
    sub rsp, FRAME_SIZE
    .allocstack FRAME_SIZE
    .endprolog

    mov [rsp+SAVE_LINK], r11
    mov [rsp+SAVE_RCX], rcx
    mov [rsp+SAVE_RDX], rdx
    mov [rsp+SAVE_R8], r8
    mov [rsp+SAVE_R9], r9
    movups xmmword ptr [rsp+SAVE_XMM0], xmm0
    movups xmmword ptr [rsp+SAVE_XMM1], xmm1
    movups xmmword ptr [rsp+SAVE_XMM2], xmm2
    movups xmmword ptr [rsp+SAVE_XMM3], xmm3

    mov rcx, [r11+DISP_GATE]
    call olDispatchEnter
    test al, al
    jz bypass

    xor r10d, r10d
forward:
    mov rax, [rsp+CALLER_ARGS+r10*8]
    mov [rsp+20h+r10*8], rax
    inc r10
    cmp r10, FWD_SLOTS
    jb forward

    mov r11, [rsp+SAVE_LINK]
    mov rcx, [rsp+SAVE_RCX]
    mov rdx, [rsp+SAVE_RDX]
    mov r8, [rsp+SAVE_R8]
    mov r9, [rsp+SAVE_R9]
    movups xmm0, xmmword ptr [rsp+SAVE_XMM0]
    movups xmm1, xmmword ptr [rsp+SAVE_XMM1]
    movups xmm2, xmmword ptr [rsp+SAVE_XMM2]
    movups xmm3, xmmword ptr [rsp+SAVE_XMM3]
    call qword ptr [r11+DISP_DETOUR]

    mov [rsp+SAVE_RCX], rax
    mov [rsp+SAVE_RDX], rdx
    movups xmmword ptr [rsp+SAVE_XMM0], xmm0
    movups xmmword ptr [rsp+SAVE_XMM1], xmm1
    mov rcx, [rsp+SAVE_LINK]
    mov rcx, [rcx+DISP_GATE]
    call olDispatchLeave
    mov rax, [rsp+SAVE_RCX]
    mov rdx, [rsp+SAVE_RDX]
    movups xmm0, xmmword ptr [rsp+SAVE_XMM0]
    movups xmm1, xmmword ptr [rsp+SAVE_XMM1]
    add rsp, FRAME_SIZE
    ret

bypass:
    mov r11, [rsp+SAVE_LINK]
    mov rcx, [rsp+SAVE_RCX]
    mov rdx, [rsp+SAVE_RDX]
    mov r8, [rsp+SAVE_R8]
    mov r9, [rsp+SAVE_R9]
    movups xmm0, xmmword ptr [rsp+SAVE_XMM0]
    movups xmm1, xmmword ptr [rsp+SAVE_XMM1]
    movups xmm2, xmmword ptr [rsp+SAVE_XMM2]
    movups xmm3, xmmword ptr [rsp+SAVE_XMM3]
    add rsp, FRAME_SIZE
    jmp qword ptr [r11+DISP_NEXT]
olLinkDispatch ENDP

END
