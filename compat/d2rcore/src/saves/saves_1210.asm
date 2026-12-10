; Ordinal 1210 entry: patched into the game's character-file reader, no register arguments.
; The version dword is at the caller's rbp - 5Ch; only eax and the flags may change.

EXTERN ol_cr_saves_version_code:PROC

.code

ALIGN 16
ol_cr_saves_1210_entry PROC FRAME
    mov eax, dword ptr [rbp-5Ch]
    push rbp
    .pushreg rbp
    mov rbp, rsp
    .setframe rbp, 0
    .endprolog
    push rcx
    push rdx
    push r8
    push r9
    push r10
    push r11
    and rsp, -16
    sub rsp, 80h
    movdqu xmmword ptr [rsp+20h], xmm0
    movdqu xmmword ptr [rsp+30h], xmm1
    movdqu xmmword ptr [rsp+40h], xmm2
    movdqu xmmword ptr [rsp+50h], xmm3
    movdqu xmmword ptr [rsp+60h], xmm4
    movdqu xmmword ptr [rsp+70h], xmm5
    mov ecx, eax
    call ol_cr_saves_version_code
    mov eax, eax
    movdqu xmm0, xmmword ptr [rsp+20h]
    movdqu xmm1, xmmword ptr [rsp+30h]
    movdqu xmm2, xmmword ptr [rsp+40h]
    movdqu xmm3, xmmword ptr [rsp+50h]
    movdqu xmm4, xmmword ptr [rsp+60h]
    movdqu xmm5, xmmword ptr [rsp+70h]
    lea rsp, [rbp-30h]
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdx
    pop rcx
    pop rbp
    ret
ol_cr_saves_1210_entry ENDP

END
