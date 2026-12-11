; Test helper: enters ordinal 1208 with writer in slot 6 and seeded r14, returning post-call r14 in rax.

.code

ALIGN 16
ol_cr_saves_call_1208 PROC FRAME
    push r14
    .pushreg r14
    sub rsp, 30h
    .allocstack 30h
    .endprolog
    mov rax, rcx
    mov rcx, rdx
    mov qword ptr [rsp+20h], 0
    mov qword ptr [rsp+28h], r8
    mov r14, r9
    xor edx, edx
    xor r8d, r8d
    xor r9d, r9d
    call rax
    mov rax, r14
    add rsp, 30h
    pop r14
    ret
ol_cr_saves_call_1208 ENDP

END
