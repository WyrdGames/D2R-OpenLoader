; SPDX-License-Identifier: LGPL-3.0-or-later
; Full unwind info so SEH raised in fn can reach guardedInvoke's handler.
.code
olpar_invoke PROC FRAME
    push rbp
    .pushreg rbp
    push rbx
    .pushreg rbx
    push rsi
    .pushreg rsi
    sub rsp, 96
    .allocstack 96
    mov rbp, rsp
    .setframe rbp, 0
    .endprolog

    ; 96 locals + 3 pushes + return address put the fifth argument at rbp+160.
    mov rbx, r9
    mov rsi, qword ptr [rbp+160]
    mov r10, rcx
    mov r11, rdx

    movsd xmm0, qword ptr [r8]
    movsd xmm1, qword ptr [r8+8]
    movsd xmm2, qword ptr [r8+16]
    movsd xmm3, qword ptr [r8+24]

    ; ints[4..11] go to the stack slots above the 32-byte shadow space.
    mov rax, qword ptr [r11+32]
    mov qword ptr [rsp+32], rax
    mov rax, qword ptr [r11+40]
    mov qword ptr [rsp+40], rax
    mov rax, qword ptr [r11+48]
    mov qword ptr [rsp+48], rax
    mov rax, qword ptr [r11+56]
    mov qword ptr [rsp+56], rax
    mov rax, qword ptr [r11+64]
    mov qword ptr [rsp+64], rax
    mov rax, qword ptr [r11+72]
    mov qword ptr [rsp+72], rax
    mov rax, qword ptr [r11+80]
    mov qword ptr [rsp+80], rax
    mov rax, qword ptr [r11+88]
    mov qword ptr [rsp+88], rax

    mov rcx, qword ptr [r11]
    mov rdx, qword ptr [r11+8]
    mov r8, qword ptr [r11+16]
    mov r9, qword ptr [r11+24]
    call r10

    mov qword ptr [rbx], rax
    movsd qword ptr [rsi], xmm0

    lea rsp, [rbp+96]
    pop rsi
    pop rbx
    pop rbp
    ret
olpar_invoke ENDP
END
