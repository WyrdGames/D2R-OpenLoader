; Test helper: enters an ordinal 1344 entry the way the game does, reader in rsi, cursor in rcx, rdx cleared.

.code

ALIGN 16
ol_cr_noname_1344_call_with_rsi PROC FRAME
    push rsi
    .pushreg rsi
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov rax, rcx
    mov rcx, rdx
    mov rsi, r8
    xor edx, edx
    call rax
    add rsp, 20h
    pop rsi
    ret
ol_cr_noname_1344_call_with_rsi ENDP

END
