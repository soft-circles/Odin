	.section .text.crtless_start, "ax", @progbits
	.globl _start
	.set noreorder
_start:
	la $gp, _gp
	li $t0, 0x241000E0
	mtc0 $t0, $12
	nop
	nop
	nop
	nop
	li $t0, 0x01000E00
	ctc1 $t0, $31
	la $t0, __bss_start
	la $t1, __bss_end
1:	beq $t0, $t1, 2f
	nop
	sw $zero, 0($t0)
	b 1b
	addiu $t0, $t0, 4
2:	jal main
	nop
3:	b 3b
	nop
