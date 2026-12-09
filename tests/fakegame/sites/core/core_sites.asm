; Core-lane hook sites of the fakegame image: fixed machine code so manifest hashes do not depend on the compiler.

.code

ALIGN 16
site_core_add PROC
    mov rax, rcx
    add rax, rdx
    nop
    nop
    ret
site_core_add ENDP

ALIGN 16
site_core_call PROC
    sub rsp, 28h
    call site_core_add
    add rsp, 28h
    ret
site_core_call ENDP

.data

ALIGN 8
PUBLIC site_core_slot
site_core_slot dq site_core_add

END
