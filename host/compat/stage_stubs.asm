; PRIVATE. Stage exports: report the stage, then tail-jump to the game's original with arguments and stack unchanged.
EXTERN olp_stage_enter:PROC
EXTERN olp_stage_exit:PROC
EXTERN olp_stage_originals:QWORD

STAGE_STUB MACRO index
olp_stage_stub_&index PROC FRAME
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
    mov ecx, index
    call olp_stage_enter
    movdqa xmm0, [rsp+20h]
    movdqa xmm1, [rsp+30h]
    movdqa xmm2, [rsp+40h]
    movdqa xmm3, [rsp+50h]
    mov rcx, [rsp+60h]
    mov rdx, [rsp+68h]
    mov r8, [rsp+70h]
    mov r9, [rsp+78h]
    add rsp, 88h
    jmp qword ptr [olp_stage_originals + index*8]
olp_stage_stub_&index ENDP
ENDM

; Variant that runs olp_stage_exit after the game original returns while preserving arguments and return value.
STAGE_STUB_POST MACRO index
olp_stage_stub_&index PROC FRAME
    sub rsp, 98h
    .allocstack 98h
    .endprolog
    mov [rsp+70h], rcx
    mov [rsp+78h], rdx
    mov [rsp+80h], r8
    mov [rsp+88h], r9
    movdqa [rsp+30h], xmm0
    movdqa [rsp+40h], xmm1
    movdqa [rsp+50h], xmm2
    movdqa [rsp+60h], xmm3
    mov rdx, rcx
    mov ecx, index
    call olp_stage_enter
    movdqa xmm0, [rsp+30h]
    movdqa xmm1, [rsp+40h]
    movdqa xmm2, [rsp+50h]
    movdqa xmm3, [rsp+60h]
    mov rcx, [rsp+70h]
    mov rdx, [rsp+78h]
    mov r8, [rsp+80h]
    mov r9, [rsp+88h]
    mov rax, [rsp+0c0h]
    mov [rsp+20h], rax
    call qword ptr [olp_stage_originals + index*8]
    mov [rsp+70h], rax
    movdqa [rsp+30h], xmm0
    mov ecx, index
    call olp_stage_exit
    movdqa xmm0, [rsp+30h]
    mov rax, [rsp+70h]
    add rsp, 98h
    ret
olp_stage_stub_&index ENDP
ENDM

.code
STAGE_STUB 0
STAGE_STUB 1
STAGE_STUB 2
STAGE_STUB 3
STAGE_STUB 4
STAGE_STUB 5
STAGE_STUB 6
STAGE_STUB 7
STAGE_STUB 8
STAGE_STUB 9
STAGE_STUB 10
STAGE_STUB 11
STAGE_STUB 12
STAGE_STUB 13
STAGE_STUB 14
STAGE_STUB 15
STAGE_STUB 16
STAGE_STUB 17
STAGE_STUB 18
STAGE_STUB_POST 19
STAGE_STUB 20
END
