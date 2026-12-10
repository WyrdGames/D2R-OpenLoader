; Test helper: enters an ordinal 1106 entry the way the game does, context in ecx, id in edx, item in rdi, r8 stale.

.code

ALIGN 16
ol_cr_noname_1106_call_with_rdi PROC FRAME
    push rdi
    .pushreg rdi
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov rax, rcx
    mov ecx, edx
    mov edx, r8d
    mov rdi, r9
    mov r8, 0DEADBEEFh
    call rax
    add rsp, 20h
    pop rdi
    ret
ol_cr_noname_1106_call_with_rdi ENDP

END
