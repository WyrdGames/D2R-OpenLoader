; Ordinals 1047, 1051 and 1052: the game's call site keeps the inventory owner in rsi, rbp or rdi and never writes r9.

EXTERN ol_cr_noname_inventory_grid_body:PROC

.code

ALIGN 16
ol_cr_noname_1047_entry PROC
    mov r9, rsi
    jmp ol_cr_noname_inventory_grid_body
ol_cr_noname_1047_entry ENDP

ALIGN 16
ol_cr_noname_1051_entry PROC
    mov r9, rbp
    jmp ol_cr_noname_inventory_grid_body
ol_cr_noname_1051_entry ENDP

ALIGN 16
ol_cr_noname_1052_entry PROC
    mov r9, rdi
    jmp ol_cr_noname_inventory_grid_body
ol_cr_noname_1052_entry ENDP

END
