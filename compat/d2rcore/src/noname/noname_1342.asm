; Ordinal 1342 entry: the game's save loop reads the returned save-buffer limit from r13.

EXTERN ol_cr_noname_1342_limit:PROC

.code

ALIGN 16
ol_cr_noname_1342_entry PROC FRAME
    sub rsp, 28h
    .allocstack 28h
    .endprolog
    call ol_cr_noname_1342_limit
    mov r13d, eax
    add rsp, 28h
    ret
ol_cr_noname_1342_entry ENDP

END
