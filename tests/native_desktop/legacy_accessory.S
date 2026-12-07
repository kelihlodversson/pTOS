/* A classic ACC. The entry and AES calls use the Atari register ABI. */
	.text
	.globl _start
_start:
	move.l %a0,%d0
	beq fail
	cmpa.l 4(%sp),%a0
	bne fail
	lea block,%a1
	move.l #control,(%a1)
	move.l #global,4(%a1)
	move.l #intin,8(%a1)
	move.l #intout,12(%a1)
	move.l #addrin,16(%a1)

	bsr aes_call			/* appl_init */
	tst.l %d0
	bne fail
	move.w intout,%d0
	ble fail

	move.w #43,control		/* objc_find on a geometry-only string object */
	move.w #4,control+2
	move.w #1,control+6
	clr.l intin
	move.w #16,intin+4
	move.w #16,intin+6
	move.l #hit_tree,addrin
	bsr aes_call
	tst.l %d0
	bne fail
	tst.w intout
	bne fail

	move.w global+4,intin
	move.l #name,addrin
	move.w #35,control		/* menu_register */
	move.w #1,control+2
	move.w #1,control+6
	bsr aes_call
	tst.l %d0
	bne fail
	tst.w intout
	bmi fail

	move.w #19,control		/* appl_exit */
	clr.w control+2
	clr.w control+6
	bsr aes_call
	tst.l %d0
	bne fail
	cmp.w #1,intout
	bne fail
	pea passed
	move.w #9,-(%sp)		/* Cconws */
	trap #1
	addq.l #6,%sp
	clr.w -(%sp)			/* Pterm0 */
	trap #1

fail:
	pea failed
	move.w #9,-(%sp)
	trap #1
	addq.l #6,%sp
	move.w #1,-(%sp)
	move.w #0x4c,-(%sp)		/* Pterm */
	trap #1

aes_call:
	move.l #block,%d1
	move.l #200,%d0
	trap #2
	rts

name:
	.asciz "Classic 68k accessory"
passed:
	.asciz "Classic OrthoTOS accessory: PASS\r\n"
failed:
	.asciz "Classic OrthoTOS accessory: FAIL\r\n"

	.data
	.even
control:
	.word 10,0,1,0,0
hit_tree:
	.word -1,-1,-1,28,0x20,0	/* G_STRING, LASTOB */
	.long 0
	.word 0,0,32,32
	.bss
	.even
block:
	.space 24
global:
	.space 30
intin:
	.space 8
intout:
	.space 2
addrin:
	.space 4
