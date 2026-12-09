; Runs a short stretch of foreign machine code with a chosen register state
; and captures the state where it stops.
;
; GuestRun(const GuestState* in, GuestState* out, const void* entry) loads
; every general purpose register, RFLAGS and XMM0-XMM15 from `in`, then jumps
; to `entry`. The code must end by jumping to GuestCaptureReturn or
; GuestCaptureDetour, which store the state into `out`, switch back to the
; host stack and return 1 or 2 from GuestRun. A vectored exception handler
; that redirects RIP to GuestFault makes GuestRun return 0FFh instead.
;
; GuestState layout: gpr[16] (rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi,
; r8-r15) at 0, rflags at 128, xmm[16] at 144; 400 bytes.

.data
g_hostRsp   dq 0
g_out       dq 0
g_entry     dq 0
g_saveRax   dq 0
g_saveFlags dq 0
g_landing   dq 0

.code

GuestRun PROC
	push rbx
	push rbp
	push rsi
	push rdi
	push r12
	push r13
	push r14
	push r15
	sub rsp, 168
	movdqu [rsp+0], xmm6
	movdqu [rsp+16], xmm7
	movdqu [rsp+32], xmm8
	movdqu [rsp+48], xmm9
	movdqu [rsp+64], xmm10
	movdqu [rsp+80], xmm11
	movdqu [rsp+96], xmm12
	movdqu [rsp+112], xmm13
	movdqu [rsp+128], xmm14
	movdqu [rsp+144], xmm15
	mov g_out, rdx
	mov g_entry, r8
	mov g_hostRsp, rsp
	mov rax, rcx
	movdqu xmm0, [rax+144]
	movdqu xmm1, [rax+160]
	movdqu xmm2, [rax+176]
	movdqu xmm3, [rax+192]
	movdqu xmm4, [rax+208]
	movdqu xmm5, [rax+224]
	movdqu xmm6, [rax+240]
	movdqu xmm7, [rax+256]
	movdqu xmm8, [rax+272]
	movdqu xmm9, [rax+288]
	movdqu xmm10, [rax+304]
	movdqu xmm11, [rax+320]
	movdqu xmm12, [rax+336]
	movdqu xmm13, [rax+352]
	movdqu xmm14, [rax+368]
	movdqu xmm15, [rax+384]
	push qword ptr [rax+128]
	popfq
	mov rcx, [rax+8]
	mov rdx, [rax+16]
	mov rbx, [rax+24]
	mov rbp, [rax+40]
	mov rsi, [rax+48]
	mov rdi, [rax+56]
	mov r8, [rax+64]
	mov r9, [rax+72]
	mov r10, [rax+80]
	mov r11, [rax+88]
	mov r12, [rax+96]
	mov r13, [rax+104]
	mov r14, [rax+112]
	mov r15, [rax+120]
	mov rsp, [rax+32]
	mov rax, [rax]
	jmp qword ptr [g_entry]
GuestRun ENDP

GuestCaptureReturn PROC
	mov qword ptr [g_landing], 1
	jmp CaptureCommon
GuestCaptureReturn ENDP

GuestCaptureDetour PROC
	mov qword ptr [g_landing], 2
	jmp CaptureCommon
GuestCaptureDetour ENDP

CaptureCommon PROC
	mov g_saveRax, rax
	pushfq
	pop qword ptr [g_saveFlags]
	mov rax, g_out
	mov [rax+8], rcx
	mov [rax+16], rdx
	mov [rax+24], rbx
	mov [rax+32], rsp
	mov [rax+40], rbp
	mov [rax+48], rsi
	mov [rax+56], rdi
	mov [rax+64], r8
	mov [rax+72], r9
	mov [rax+80], r10
	mov [rax+88], r11
	mov [rax+96], r12
	mov [rax+104], r13
	mov [rax+112], r14
	mov [rax+120], r15
	mov rcx, g_saveRax
	mov [rax], rcx
	mov rcx, g_saveFlags
	mov [rax+128], rcx
	movdqu [rax+144], xmm0
	movdqu [rax+160], xmm1
	movdqu [rax+176], xmm2
	movdqu [rax+192], xmm3
	movdqu [rax+208], xmm4
	movdqu [rax+224], xmm5
	movdqu [rax+240], xmm6
	movdqu [rax+256], xmm7
	movdqu [rax+272], xmm8
	movdqu [rax+288], xmm9
	movdqu [rax+304], xmm10
	movdqu [rax+320], xmm11
	movdqu [rax+336], xmm12
	movdqu [rax+352], xmm13
	movdqu [rax+368], xmm14
	movdqu [rax+384], xmm15
	mov rax, g_landing
	jmp RestoreHost
CaptureCommon ENDP

GuestFault PROC
	mov eax, 0FFh
	jmp RestoreHost
GuestFault ENDP

RestoreHost PROC
	mov rsp, g_hostRsp
	cld
	movdqu xmm6, [rsp+0]
	movdqu xmm7, [rsp+16]
	movdqu xmm8, [rsp+32]
	movdqu xmm9, [rsp+48]
	movdqu xmm10, [rsp+64]
	movdqu xmm11, [rsp+80]
	movdqu xmm12, [rsp+96]
	movdqu xmm13, [rsp+112]
	movdqu xmm14, [rsp+128]
	movdqu xmm15, [rsp+144]
	add rsp, 168
	pop r15
	pop r14
	pop r13
	pop r12
	pop rdi
	pop rsi
	pop rbp
	pop rbx
	ret
RestoreHost ENDP

END
