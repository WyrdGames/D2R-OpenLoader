; Ordinal 1344 entry: the game's call site keeps its TXT row reader in rsi and the row cursor in rcx.

EXTERN ol_cr_noname_1344_row_check:PROC

.code

ALIGN 16
ol_cr_noname_1344_entry PROC FRAME
    sub rsp, 28h
    .allocstack 28h
    .endprolog
    mov rdx, rsi
    call ol_cr_noname_1344_row_check
    add rsp, 28h
    ret
ol_cr_noname_1344_entry ENDP

END
