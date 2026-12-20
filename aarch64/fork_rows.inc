        .text
        .global q4_fork_init
        .type   q4_fork_init, %function
q4_fork_init:
        stp     x29, x30, [sp, #-32]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        mov     x19, x0
        mov     x0, #0
        bl      q4_select_slot
        ADDR    x9, g_mtp_depth
        ldr     x9, [x9]
        cbz     x9, .Lq4f_ready
        ADDR    x20, mtp_slots
.Lq4f_alloc:
        mov     x0, x20
        bl      mtp_alloc
        add     x20, x20, #(1 << MTP_S_SHIFT)
        subs    x19, x19, #1
        b.ne    .Lq4f_alloc
.Lq4f_ready:
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #32
        ret
        .size   q4_fork_init, . - q4_fork_init

        .global q4_fork_rows
        .type   q4_fork_rows, %function
q4_fork_rows:
        cbz     x3, .Lq4f_return
        stp     x29, x30, [sp, #-80]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        stp     x23, x24, [sp, #48]
        stp     x25, x26, [sp, #64]
        mov     x19, x1
        mov     x20, x2
        mov     x21, x4
        mov     x22, x3
        ADDR    x9, g_ctx
        ldr     x23, [x9, #CTX_N_FULL]
        ldr     x24, [x9, #CTX_MAX_SEQ]
        add     x6, x9, #CTX_BUF_K_CACHE
        mov     x7, x0
        ADDR    x10, q4_buf
        ldr     x25, [x10, #(Q4B_IPOOL * 8)]
        ADDR    x10, q4_base
        ldr     x26, [x10, #(Q4B_IPOOL * 8)]
        ADDR    x10, q4_sz
        ldr     x10, [x10, #(Q4B_IPOOL * 8)]
        madd    x26, x19, x10, x26
.Lq4f_layers:
        ldr     x10, [x9, #CTX_HEAD_DIM]
        lsl     x10, x10, #2
        KVHALF  x10, x11
        ldr     x11, [x9, #CTX_N_KV_HEADS]
        mul     x5, x23, x11
        mul     x2, x22, x10
        mul     x3, x24, x10
        sub     x3, x3, x2
        lsr     x2, x2, #2
        mov     x8, #2
.Lq4f_cache:
        ldr     x0, [x6], #8
        ldr     x1, [x7], #8
        mov     x4, x5
.Lq4f_head:
        bl      q4_copy
        add     x0, x0, x3
        add     x1, x1, x3
        subs    x4, x4, #1
        b.ne    .Lq4f_head
        subs    x8, x8, #1
        b.ne    .Lq4f_cache

        ADDR    x9, g_q4k
        ldr     x10, [x9, #(Q4K_CR * 8)]
        ldr     x11, [x9, #(Q4K_IKL * 8)]
        udiv    x2, x22, x10
        udiv    x3, x24, x10
        add     x3, x3, #1
        sub     x3, x3, x2
        mul     x2, x2, x11
        mul     x3, x3, x11
        mov     x0, x25
        mov     x1, x26
.Lq4f_pool:
        bl      q4_copy
        add     x0, x0, x3, lsl #2
        add     x1, x1, x3, lsl #2
        subs    x23, x23, #1
        b.ne    .Lq4f_pool

        cbz     x21, .Lq4f_done
        mov     x21, #0
        mov     x23, #1
        ADDR    x9, mtp_slots
        add     x6, x9, x20, lsl #MTP_S_SHIFT
        add     x7, x9, x19, lsl #MTP_S_SHIFT
        ldr     x25, [x6, #MTP_S_POOL]
        ldr     x26, [x7, #MTP_S_POOL]
        ADDR    x9, g_ctx
        b       .Lq4f_layers
.Lq4f_done:
        ldp     x25, x26, [sp, #64]
        ldp     x23, x24, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #80
.Lq4f_return:
        ret
        .size   q4_fork_rows, . - q4_fork_rows
