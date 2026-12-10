; Test helper: enters ordinal 1210 as the game does, with a caller frame in rbp and marked volatile registers.
; rcx = entry, rdx = probe (6 GPRs, 6 XMMs, result rax, rbp), r8 = caller rbp, r9 = stack misalignment.

.code

ALIGN 16
ol_cr_saves_call_1210 PROC FRAME
    push rbp
    .pushreg rbp
    push rbx
    .pushreg rbx
    push rsi
    .pushreg rsi
    push rdi
    .pushreg rdi
    sub rsp, 28h
    .allocstack 28h
    mov rdi, rsp
    .setframe rdi, 0
    .endprolog
    mov rbx, rcx
    mov rsi, rdx
    mov rbp, r8
    sub rsp, r9
    movdqu xmm0, xmmword ptr [rsi+30h]
    movdqu xmm1, xmmword ptr [rsi+40h]
    movdqu xmm2, xmmword ptr [rsi+50h]
    movdqu xmm3, xmmword ptr [rsi+60h]
    movdqu xmm4, xmmword ptr [rsi+70h]
    movdqu xmm5, xmmword ptr [rsi+80h]
    mov rcx, qword ptr [rsi]
    mov rdx, qword ptr [rsi+8]
    mov r8, qword ptr [rsi+10h]
    mov r9, qword ptr [rsi+18h]
    mov r10, qword ptr [rsi+20h]
    mov r11, qword ptr [rsi+28h]
    mov rax, -1
    call rbx
    mov qword ptr [rsi], rcx
    mov qword ptr [rsi+8], rdx
    mov qword ptr [rsi+10h], r8
    mov qword ptr [rsi+18h], r9
    mov qword ptr [rsi+20h], r10
    mov qword ptr [rsi+28h], r11
    movdqu xmmword ptr [rsi+30h], xmm0
    movdqu xmmword ptr [rsi+40h], xmm1
    movdqu xmmword ptr [rsi+50h], xmm2
    movdqu xmmword ptr [rsi+60h], xmm3
    movdqu xmmword ptr [rsi+70h], xmm4
    movdqu xmmword ptr [rsi+80h], xmm5
    mov qword ptr [rsi+90h], rax
    mov qword ptr [rsi+98h], rbp
    lea rsp, [rdi+28h]
    pop rdi
    pop rsi
    pop rbx
    pop rbp
    ret
ol_cr_saves_call_1210 ENDP

END
