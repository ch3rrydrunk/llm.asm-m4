        .text
        .type   q4_head, %function
q4_head:
        ADDR    x9, g_metal_head
        ldr     x9, [x9]
        cbz     x9, .Lhead_cpu
        cmp     x4, #2048
        b.ne    .Lhead_off
        mov     x9, #0xca00
        movk    x9, #3, lsl #16
        cmp     x3, x9
        b.ne    .Lhead_off
        mov     x9, #0x70000000
        str     wzr, [x9, #4]
        add     x10, x9, #16384
        mov     x11, x1
        lsl     x12, x4, #2
1:      ldp     q0, q1, [x11], #32
        stp     q0, q1, [x10], #32
        subs    x12, x12, #32
        b.ne    1b
        stp     x29, x30, [sp, #-16]!
        bl      metal_submit
        cbz     x9, 2f
        bl      metal_wait
2:      ldp     x29, x30, [sp], #16
        cbz     x9, .Lhead_cpu
        mov     x9, #0x70000000
        b       .Lhead_done
.Lhead_off:
        ADDR    x9, g_metal_head
        str     xzr, [x9]
        ADDR    x9, g_metal_errors
        mov     x10, #1
        str     x10, [x9]
.Lhead_cpu:
        b       tp_matmul_q8_0

.Lhead_done:
        ADDR    x10, g_metal_calls
        ldr     x11, [x10]
        add     x12, x11, #1
        str     x12, [x10]
        tst     x11, #255
        b.eq    .Lhead_check
        mov     x0, x2
        add     x1, x9, #32768
        mov     x2, x3
        b       q4_copy
.Lhead_check:
        stp     x29, x30, [sp, #-64]!
        mov     x29, sp
        stp     x0, x1, [sp, #16]
        stp     x2, x3, [sp, #32]
        str     x4, [sp, #48]
        bl      tp_matmul_q8_0
        ldp     x0, x1, [sp, #16]
        ldp     x2, x3, [sp, #32]
        ldr     x4, [sp, #48]
        ldp     x29, x30, [sp], #64
        mov     x9, #0x70000000
        add     x10, x9, #32768
        mov     x11, x2
        mov     x12, x3
3:      ldp     x13, x14, [x11], #16
        ldp     x15, x16, [x10], #16
        cmp     x13, x15
        ccmp    x14, x16, #0, eq
        b.ne    .Lhead_off
        subs    x12, x12, #4
        b.ne    3b
        ADDR    x9, g_metal_checks
        ldr     x10, [x9]
        add     x10, x10, #1
        str     x10, [x9]
        ret
        .size   q4_head, . - q4_head

        .type   metal_submit, %function
metal_submit:
        mov     x9, #0x70000000
        ldar    w10, [x9]
        mov     w11, #0x5055
        movk    w11, #0x3447, lsl #16
        cmp     w10, w11
        b.ne    .Lmetal_disable
        add     x10, x9, #64
        ldr     w11, [x10]
        add     w11, w11, #1
        stlr    w11, [x10]
        ret
        .size   metal_submit, . - metal_submit

        .type   metal_wait, %function
metal_wait:
        mov     x9, #0x70000000
        ldr     w11, [x9, #64]
        add     x10, x9, #128
        mrs     x12, cntfrq_el0
        mrs     x13, cntvct_el0
        add     x12, x13, x12, lsl #1
1:      ldar    w13, [x10]
        cmp     w13, w11
        b.eq    2f
        yield
        mrs     x13, cntvct_el0
        cmp     x13, x12
        b.lo    1b
.Lmetal_disable:
        ADDR    x9, g_metal_head
        str     xzr, [x9]
        ADDR    x9, g_metal_moe
        str     xzr, [x9]
        ADDR    x9, g_metal_errors
        mov     x10, #1
        str     x10, [x9]
        mov     x9, #0
2:      ret
        .size   metal_wait, . - metal_wait

        .bss
        .balign 8
        .global g_metal_calls, g_metal_checks, g_metal_errors
g_metal_calls: .skip 8
g_metal_checks: .skip 8
g_metal_errors: .skip 8
        .text
