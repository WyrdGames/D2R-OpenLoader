; Test helper: enters an ordinal 1064 or 1065 entry as the game does, with r12, r13 and rbp loaded and r9 garbage.
; Arguments: entry, {r12, r13, rbp}, name, second, third on the stack.

.code

ALIGN 16
ol_cr_noname_call_icon_site PROC FRAME
    push rbp
    .pushreg rbp
    push r12
    .pushreg r12
    push r13
    .pushreg r13
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov rax, rcx
    mov r12, [rdx]
    mov r13, [rdx + 8]
    mov rbp, [rdx + 10h]
    mov rcx, r8
    mov rdx, r9
    mov r8, [rsp + 60h]
    mov r9, 0DEADBEEFDEADBEEFh
    call rax
    add rsp, 20h
    pop r13
    pop r12
    pop rbp
    ret
ol_cr_noname_call_icon_site ENDP

END
