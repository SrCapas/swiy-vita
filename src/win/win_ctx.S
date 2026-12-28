/* win_ctx.S - Windows x64 context switch for include/ucontext.h (offsets of mcontext_t).
 * Saved: the Microsoft ABI's callee-saved registers (rbx rbp rsi rdi r12-r15 xmm6-xmm15), rsp, rip, MXCSR, the x87
 * control word, and the thread block's stack base / limit / allocation base, which Windows needs for guard-page growth
 * and exception dispatch. */
	.text
.macro SAVE_CTX
	movq	%rbx, 0(%rcx)
	movq	%rbp, 8(%rcx)
	movq	%rsi, 16(%rcx)
	movq	%rdi, 24(%rcx)
	movq	%r12, 32(%rcx)
	movq	%r13, 40(%rcx)
	movq	%r14, 48(%rcx)
	movq	%r15, 56(%rcx)
	movq	(%rsp), %rax
	movq	%rax, 72(%rcx)
	leaq	8(%rsp), %rax
	movq	%rax, 64(%rcx)
	stmxcsr	80(%rcx)
	fnstcw	84(%rcx)
	movq	%gs:0x08, %rax
	movq	%rax, 88(%rcx)
	movq	%gs:0x10, %rax
	movq	%rax, 96(%rcx)
	movq	%gs:0x1478, %rax
	movq	%rax, 104(%rcx)
	movups	%xmm6, 128(%rcx)
	movups	%xmm7, 144(%rcx)
	movups	%xmm8, 160(%rcx)
	movups	%xmm9, 176(%rcx)
	movups	%xmm10, 192(%rcx)
	movups	%xmm11, 208(%rcx)
	movups	%xmm12, 224(%rcx)
	movups	%xmm13, 240(%rcx)
	movups	%xmm14, 256(%rcx)
	movups	%xmm15, 272(%rcx)
.endm

	.globl getcontext
	.def getcontext; .scl 2; .type 32; .endef
getcontext:
	SAVE_CTX
	xorl	%eax, %eax
	ret

	.globl swapcontext
	.def swapcontext; .scl 2; .type 32; .endef
swapcontext:
	SAVE_CTX
	movq	%rdx, %rcx
	/* fall through */
	.globl setcontext
	.def setcontext; .scl 2; .type 32; .endef
setcontext:
	cmpq	$0, 72(%rcx)
	je	win_ctx_bad
	movups	128(%rcx), %xmm6
	movups	144(%rcx), %xmm7
	movups	160(%rcx), %xmm8
	movups	176(%rcx), %xmm9
	movups	192(%rcx), %xmm10
	movups	208(%rcx), %xmm11
	movups	224(%rcx), %xmm12
	movups	240(%rcx), %xmm13
	movups	256(%rcx), %xmm14
	movups	272(%rcx), %xmm15
	ldmxcsr	80(%rcx)
	fldcw	84(%rcx)
	movq	88(%rcx), %rax
	movq	%rax, %gs:0x08
	movq	96(%rcx), %rax
	movq	%rax, %gs:0x10
	movq	104(%rcx), %rax
	movq	%rax, %gs:0x1478
	movq	0(%rcx), %rbx
	movq	8(%rcx), %rbp
	movq	16(%rcx), %rsi
	movq	24(%rcx), %rdi
	movq	32(%rcx), %r12
	movq	40(%rcx), %r13
	movq	48(%rcx), %r14
	movq	56(%rcx), %r15
	movq	64(%rcx), %rsp
	xorl	%eax, %eax
	jmp	*72(%rcx)

/* first code of a makecontext context: rbx = the function, rsi = the ucontext_t */
	.globl win_ctx_entry
	.def win_ctx_entry; .scl 2; .type 32; .endef
	.seh_proc win_ctx_entry
	.seh_handler win_ctx_last_chance, @except
win_ctx_entry:
	subq	$40, %rsp
	.seh_stackalloc 40
	.seh_endprologue
	call	*%rbx
	movq	%rsi, %rcx
	call	win_ctx_done
	int3
	.seh_endproc
