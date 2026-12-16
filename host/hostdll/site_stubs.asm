; PRIVATE. Signature-agnostic site detours: save the argument registers, report the site event,
; restore them and continue in the original code through the hook trampoline.
EXTERN olp_site_event:PROC
EXTERN olp_site_originals:QWORD

SITE_STUB MACRO stubName, kind
stubName PROC FRAME
    sub rsp, 88h
    .allocstack 88h
    .endprolog
    mov [rsp+60h], rcx
    mov [rsp+68h], rdx
    mov [rsp+70h], r8
    mov [rsp+78h], r9
    movdqa [rsp+20h], xmm0
    movdqa [rsp+30h], xmm1
    movdqa [rsp+40h], xmm2
    movdqa [rsp+50h], xmm3
    mov rdx, rcx
    mov ecx, kind
    call olp_site_event
    movdqa xmm0, [rsp+20h]
    movdqa xmm1, [rsp+30h]
    movdqa xmm2, [rsp+40h]
    movdqa xmm3, [rsp+50h]
    mov rcx, [rsp+60h]
    mov rdx, [rsp+68h]
    mov r8, [rsp+70h]
    mov r9, [rsp+78h]
    add rsp, 88h
    jmp qword ptr [olp_site_originals + kind*8]
stubName ENDP
ENDM

.code
SITE_STUB olp_site_stub_frame, 0
SITE_STUB olp_site_stub_ui, 1
SITE_STUB olp_site_stub_create, 2
SITE_STUB olp_site_stub_destroy, 3
END
