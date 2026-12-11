; Ordinal 1208 entry: rcx is the item, writer is at caller [rsp+28h], and caller expects r14 == writer on return.

EXTERN ol_cr_saves_write_set_unique_id:PROC

.code

ALIGN 16
ol_cr_saves_1208_entry PROC FRAME
    sub rsp, 28h
    .allocstack 28h
    .endprolog
    mov rdx, qword ptr [rsp+58h]
    mov r14, rdx
    call ol_cr_saves_write_set_unique_id
    add rsp, 28h
    ret
ol_cr_saves_1208_entry ENDP

END
