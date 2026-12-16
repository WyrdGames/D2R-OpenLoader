; PRIVATE. Initial target of every thunk slot: eax holds the slot index set by the thunk.
EXTERN olp_report_unbound:PROC
.code
olp_unbound_trap PROC
    mov ecx, eax
    jmp olp_report_unbound
olp_unbound_trap ENDP
END
