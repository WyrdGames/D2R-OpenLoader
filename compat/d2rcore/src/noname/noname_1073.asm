; Ordinal 1073 entry: replays the caller's displaced [rbp-38h] and [rbp-28h] zero-init stores from rbx before forwarding to the C body.

EXTERN ol_cr_noname_1073_body:PROC

.code

ALIGN 16
ol_cr_noname_1073_entry PROC
    mov qword ptr [rbp - 38h], rbx
    mov qword ptr [rbp - 28h], rbx
    jmp ol_cr_noname_1073_body
ol_cr_noname_1073_entry ENDP

END
