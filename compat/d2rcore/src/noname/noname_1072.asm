; Ordinal 1072 entry: the game's call site keeps a flag byte in r14b; the body takes it as a fifth argument.

EXTERN ol_cr_noname_1072_body:PROC

.code

ALIGN 16
ol_cr_noname_1072_entry PROC FRAME
    sub rsp, 38h
    .allocstack 38h
    .endprolog
    movzx eax, r14b
    mov [rsp + 20h], rax
    call ol_cr_noname_1072_body
    add rsp, 38h
    ret
ol_cr_noname_1072_entry ENDP

END
