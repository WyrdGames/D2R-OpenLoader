; Ordinal 1106 entry: the game's call site keeps the item in rdi, which the core's body takes as its third argument.

EXTERN ol_cr_noname_1106_row:PROC

.code

ALIGN 16
ol_cr_noname_1106_entry PROC
    mov r8, rdi
    jmp ol_cr_noname_1106_row
ol_cr_noname_1106_entry ENDP

END
