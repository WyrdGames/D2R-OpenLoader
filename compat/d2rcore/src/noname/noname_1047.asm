; Ordinal 1047 entry: the game's call site keeps the inventory owner in rsi and never writes r9.

EXTERN ol_cr_noname_1047_body:PROC

.code

ALIGN 16
ol_cr_noname_1047_entry PROC
    mov r9, rsi
    jmp ol_cr_noname_1047_body
ol_cr_noname_1047_entry ENDP

END
