/* Exercise the classic packed timer word and mouse D0/D1 vector ABI. */
        .text
        .globl timer_vector
timer_vector:
        tst.w 4(%sp)
        ble .Ltimer_bad
        addq.l #1,timer_calls
        bra.l check_timer_syscall
.Ltimer_bad:
        move.l #1,timer_error
        rts

        .globl button_vector
button_vector:
        btst #0,%d0
        beq .Lbutton_done
        addq.l #1,button_calls
.Lbutton_done:
        rts

        .globl motion_vector
motion_vector:
        addq.l #1,motion_calls
        rts

        .globl cursor_vector
cursor_vector:
        addq.l #1,cursor_calls
        rts

        .globl wheel_vector
wheel_vector:
        tst.w %d0
        bne .Lwheel_done
        tst.w %d1
        beq .Lwheel_done
        addq.l #1,wheel_calls
.Lwheel_done:
        rts

        .section .note.GNU-stack,"",@progbits
