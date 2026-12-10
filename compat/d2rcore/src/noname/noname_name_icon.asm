; Ordinals 1064 and 1065: rcx, rdx and r8 are the string views; the icon context and anchor stay in the caller's registers.

EXTERN ol_cr_noname_name_icon:PROC

.code

ALIGN 16
ol_cr_noname_1064_entry PROC FRAME
    sub rsp, 38h
    .allocstack 38h
    .endprolog
    mov r9, [r12 + 30h]
    mov rax, [rbp - 78h]
    sub rax, 10h
    mov [rsp + 20h], rax
    call ol_cr_noname_name_icon
    add rsp, 38h
    ret
ol_cr_noname_1064_entry ENDP

ALIGN 16
ol_cr_noname_1065_entry PROC FRAME
    sub rsp, 38h
    .allocstack 38h
    .endprolog
    mov r9, [r13 + 170h]
    mov rax, [rbp - 60h]
    mov [rsp + 20h], rax
    call ol_cr_noname_name_icon
    add rsp, 38h
    ret
ol_cr_noname_1065_entry ENDP

END
