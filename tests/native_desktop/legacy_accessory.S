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

	move.w #42,control		/* objc_draw: hidden, depth-limited and absent payloads */
	move.w #6,control+2
	move.l #draw_tree,addrin
	clr.w intin
	move.w #1,intin+2
	clr.l intin+4
	clr.l intin+8
	bsr aes_call
	tst.l %d0
	bne fail
	cmp.w #1,intout
	bne fail
	move.w #1,intin
	move.w #8,intin+2		/* draw the hidden subtree directly */
	bsr aes_call
	tst.l %d0
	bne fail
	cmp.w #1,intout
	bne fail

	move.w #54,control		/* form_center only needs the root geometry */
	clr.w control+2
	move.w #5,control+4
	bsr aes_call
	tst.l %d0
	bne fail
	cmp.w #1,intout
	bne fail
	move.w #1,control+4

	move.w #32,control		/* menu_ienable without redraw */
	move.w #2,control+2
	move.w #2,intin
	clr.w intin+2
	bsr aes_call
	tst.l %d0
	bne fail
	cmp.w #1,intout
	bne fail
	move.w menu_item+10,%d0
	andi.w #8,%d0			/* DISABLED */
	beq fail

	move.w #114,control		/* rsrc_obfix past the first LASTOB */
	move.w #1,control+2
	move.w #1,intin
	move.l #resource_objects,addrin
	bsr aes_call
	tst.l %d0
	bne fail
	cmp.w #1,intout
	bne fail
	cmp.w #1,resource_objects+20
	bne fail
	cmp.w #1,resource_later+20
	ble fail

	pea form_ready
	move.w #9,-(%sp)		/* Cconws */
	trap #1
	addq.l #6,%sp
	move.w #50,control		/* form_do with a hidden text object */
	move.w #1,control+2
	clr.w intin
	move.l #form_tree,addrin
	bsr aes_call
	tst.l %d0
	bne fail
	cmp.w #2,intout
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
form_ready:
	.asciz "Classic OrthoTOS form ready\r\n"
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
draw_tree:
	.word -1,1,5,20,0,0		/* root box */
	.long 0x1100
	.word 0,0,64,64
	.word 3,2,2,31,0x80,0		/* hidden icon with a child */
	.long 0
	.word 0,0,32,32
menu_item:
	.word 1,-1,-1,31,0,0
	.long 0
	.word 0,0,16,16
	.word 5,4,4,20,0,0		/* visible box, but its child is below depth one */
	.long 0x1100
	.word 32,0,32,32
	.word 3,-1,-1,31,0,0
	.long 0
	.word 0,0,16,16
	.word 0,-1,-1,21,0x20,0	/* visible G_TEXT with the no-draw marker */
	.long -1
	.word 0,32,32,16
resource_objects:
	.word -1,-1,-1,20,0x20,0
	.long 0x1100
	.word 0,0,1,1
resource_later:
	.word -1,-1,-1,20,0x20,0
	.long 0x1100
	.word 0,0,1,1
form_tree:
	.word -1,1,2,20,0,0
	.long 0x1100
	.word 0,0,64,64
	.word 2,-1,-1,21,0x88,0		/* hidden editable text with no TEDINFO */
	.long 0
	.word 0,0,32,16
	.word 0,-1,-1,26,0x27,1		/* selected default exit button, LASTOB */
	.long name
	.word 0,16,32,16
	.bss
	.even
block:
	.space 24
global:
	.space 30
intin:
	.space 12
intout:
	.space 10
addrin:
	.space 4
