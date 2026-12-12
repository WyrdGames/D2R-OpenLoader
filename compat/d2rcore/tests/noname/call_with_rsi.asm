; Test helper: enters an ordinal 1344 entry the way the game does, reader in rsi, cursor in rcx, rdx cleared.

.code

ALIGN 16
ol_cr_noname_1344_call_with_rsi PROC FRAME
    push rsi
    .pushreg rsi
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov rax, rcx
    mov rcx, rdx
    mov rsi, r8
    xor edx, edx
    call rax
    add rsp, 20h
    pop rsi
    ret
ol_cr_noname_1344_call_with_rsi ENDP

; Test helper: enters an ordinal 1072 entry the way the game does: rcx, rdx, r8 and r9 as arguments and a flag in r14b.
; Arguments: entry, a, b, c in registers; unit and the flag byte on the stack. The upper bits of r14 are garbage.
ALIGN 16
ol_cr_noname_1072_call_with_r14 PROC FRAME
    push r14
    .pushreg r14
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov rax, rcx
    mov rcx, rdx
    mov rdx, r8
    mov r8, r9
    mov r9, [rsp + 50h]
    mov r10, [rsp + 58h]
    movzx r10d, r10b
    mov r14, 0FFFFFFFFFFFFFF00h
    or r14, r10
    call rax
    add rsp, 20h
    pop r14
    ret
ol_cr_noname_1072_call_with_r14 ENDP

; Test helpers: enter an ordinal 1047, 1051 or 1052 entry the way the game does: rcx, edx and r8 as arguments, the owner in
; rsi, rbp or rdi, r9 garbage. Arguments: entry, p1, page (32 bits), flag (64 bits, upper bits garbage), owner on the stack.
ALIGN 16
ol_cr_noname_1047_call_with_rsi PROC FRAME
    push rsi
    .pushreg rsi
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov rax, rcx
    mov rsi, [rsp + 30h + 20h]
    mov rcx, rdx
    mov edx, r8d
    mov r8, r9
    mov r9, 0DEADBEEFDEADBEEFh
    call rax
    add rsp, 20h
    pop rsi
    ret
ol_cr_noname_1047_call_with_rsi ENDP

ALIGN 16
ol_cr_noname_1051_call_with_rbp PROC FRAME
    push rbp
    .pushreg rbp
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov rax, rcx
    mov rbp, [rsp + 30h + 20h]
    mov rcx, rdx
    mov edx, r8d
    mov r8, r9
    mov r9, 0DEADBEEFDEADBEEFh
    call rax
    add rsp, 20h
    pop rbp
    ret
ol_cr_noname_1051_call_with_rbp ENDP

ALIGN 16
ol_cr_noname_1052_call_with_rdi PROC FRAME
    push rdi
    .pushreg rdi
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov rax, rcx
    mov rdi, [rsp + 30h + 20h]
    mov rcx, rdx
    mov edx, r8d
    mov r8, r9
    mov r9, 0DEADBEEFDEADBEEFh
    call rax
    add rsp, 20h
    pop rdi
    ret
ol_cr_noname_1052_call_with_rdi ENDP

; Test helper: enters an ordinal 1073 entry with non-zero sentinels at [rbp-38h] and [rbp-28h] and rbx=0, writing both slots back to out pointers.
ALIGN 16
ol_cr_noname_1073_call_with_frame PROC FRAME
    push rbp
    .pushreg rbp
    push rbx
    .pushreg rbx
    mov rbp, rsp
    .setframe rbp, 0
    sub rsp, 68h
    .allocstack 68h
    .endprolog
    mov [rbp - 8h], rdx
    mov [rbp - 10h], r8
    mov rax, 0DEADBEEFCAFEBABEh
    mov [rbp - 38h], rax
    mov rax, 0123456789ABCDEFh
    mov [rbp - 28h], rax
    xor ebx, ebx
    call rcx
    mov rdx, [rbp - 8h]
    mov rax, [rbp - 38h]
    mov [rdx], rax
    mov r8, [rbp - 10h]
    mov rax, [rbp - 28h]
    mov [r8], rax
    add rsp, 68h
    pop rbx
    pop rbp
    ret
ol_cr_noname_1073_call_with_frame ENDP

; Test helper: enters an ordinal 1342 entry with sentinel garbage in r13, writes r13 to out_r13 and returns eax.
ALIGN 16
ol_cr_noname_1342_call_capture_r13 PROC FRAME
    push r13
    .pushreg r13
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov [rsp + 38h], rdx
    mov r13, 0DEADBEEFCAFEBABEh
    call rcx
    mov rdx, [rsp + 38h]
    mov [rdx], r13
    add rsp, 20h
    pop r13
    ret
ol_cr_noname_1342_call_capture_r13 ENDP

END
