        .equ    MM_BOX,         0x70000000
        .equ    MM_ROUTES,      MM_BOX + 524288
        .equ    MM_OUTPUT,      MM_BOX + 1048576
        .equ    MM_F,           512
        .equ    MM_PAIR_SHIFT,  12
        .equ    MM_QH,          MM_F * 11 / 8

.Ltm_metal:
        sub     x9, x24, #16
        cmp     x9, #(128 - 16)
        b.hi    .Ltm_save
        cmp     x20, #256
        b.ne    .Ltm_save
        cmp     x21, #8
        b.ne    .Ltm_save
        cmp     x22, #MM_F
        b.ne    .Ltm_save
        cmp     x23, #2048
        b.ne    .Ltm_save
        adrp    x9, g_q4_on
        ldr     x9, [x9, :lo12:g_q4_on]
        cbz     x9, .Ltm_save
        ldrb    w9, [x27, #LT_MOE_WT_DOWN]
        cbnz    w9, .Ltm_save
        ldr     x9, [x28, #MJ_FDN]
        cbz     x9, .Ltm_save
        ldr     x9, [x19, #CTX_LAYER_TAB]
        sub     x9, x27, x9
        mov     x10, #LT_STRIDE
        udiv    x10, x9, x10
        sub     x9, x10, #8
        cmp     x9, #23
        b.hi    .Ltm_save
        mov     x9, #MM_BOX
        mov     w11, #1
        str     w11, [x9, #4]
        stp     w10, w24, [x9, #8]
        add     x0, x9, #16384
        str     x0, [sp, #TM_Q4_X]
        mov     x1, x23
        mov     x2, x24
        bl      q4kb_moe_save
        mov     x0, #MM_ROUTES
        ADDR    x1, moe_bsel
        lsl     x2, x24, #3
        bl      q4_copy
        bl      metal_submit
        mov     x26, x9
        b       .Ltm_shared

.Ltm_metal_finish:
        bl      metal_wait
        mov     x26, x9
        cbz     x9, .Ltm_per_expert
        ADDR    x9, g_moe_pairs
        ldr     x10, [x9]
        add     x10, x10, x24, lsl #3
        str     x10, [x9]
        ADDR    x9, g_moe_calls
        ldr     x10, [x9]
        add     x10, x10, #1
        str     x10, [x9]
        mov     x26, #MM_OUTPUT
        cmp     x10, #24
        b.ls    .Ltm_per_expert
        mov     x11, #257
        udiv    x12, x10, x11
        msub    x12, x12, x11, x10
        cbz     x12, .Ltm_per_expert
        b       .Ltm_pool

.Ltm_metal_compare:
        ADDR    x9, moe_pw
        add     x9, x9, x28, lsl #2
        ADDR    x10, moe_bgu
        mov     x11, x26
1:
        ldr     w12, [x9], #4
        add     x12, x21, x12, lsl #MM_PAIR_SHIFT
        mov     x13, #(1 << MM_PAIR_SHIFT)
        movi    v4.16b, #0
2:
        ldp     q0, q1, [x10], #32
        ldp     q2, q3, [x12], #32
        eor     v0.16b, v0.16b, v2.16b
        eor     v1.16b, v1.16b, v3.16b
        orr     v0.16b, v0.16b, v1.16b
        orr     v4.16b, v4.16b, v0.16b
        subs    x13, x13, #32
        b.ne    2b
        umaxv   b4, v4.16b
        umov    w12, v4.b[0]
        cbnz    w12, .Ltm_metal_mismatch
        subs    x11, x11, #1
        b.ne    1b
        add     x9, x28, x26
        cmp     x9, x24, lsl #3
        b.ne    .Ltm_silu
        ADDR    x9, g_moe_checks
        ldr     x10, [x9]
        add     x10, x10, #1
        str     x10, [x9]
        b       .Ltm_silu
.Ltm_metal_mismatch:
        mov     x21, xzr
        ADDR    x9, g_metal_moe
        str     xzr, [x9]
        ADDR    x9, g_metal_errors
        mov     x10, #1
        str     x10, [x9]
        b       .Ltm_silu

        .type   moe_metal_h_range, %function
moe_metal_h_range:
        stp     x29, x30, [sp, #-64]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        str     x23, [sp, #48]
        ADDR    x19, moe_pw
        add     x20, x19, x4, lsl #2
        add     x19, x19, x3, lsl #2
        ADDR    x21, moe_qh
        mov     x9, #MM_QH
        madd    x21, x3, x9, x21
        mov     x22, x1
1:
        cmp     x19, x20
        b.hs    2f
        ldr     w9, [x19], #4
        add     x23, x22, x9, lsl #MM_PAIR_SHIFT
        mov     x0, x23
        add     x1, x23, #(4 * MM_F)
        mov     x2, #MM_F
        bl      silu_mul_avx2
        mov     x0, x23
        mov     x1, #(MM_F / 32)
        mov     x2, x21
        add     x3, x2, #MM_F
        add     x4, x3, #(MM_F / 8)
        add     x5, x4, #(MM_F / 8)
        bl      q8_quant_to
        add     x21, x21, #MM_QH
        b       1b
2:
        ldr     x23, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #64
        ret
        .size   moe_metal_h_range, . - moe_metal_h_range
