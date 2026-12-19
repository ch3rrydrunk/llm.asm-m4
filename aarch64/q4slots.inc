        .global q4_group_step
q4_group_step:
        stp     x29, x30, [sp, #-80]!
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        stp     x23, x24, [sp, #48]
        stp     x25, x26, [sp, #64]
        mov     x19, x0
        mov     x20, x1
        mov     x21, x2
        mov     x22, x3
        ADDR    x23, g_ctx
        ADDR    x24, tfb_n
        ldr     x25, [x24]
        mov     x26, #0
1:      mov     x0, x26
        bl      tfb_swap
        ldr     x0, [x22, x26, lsl #3]
        bl      q4_select_slot
        ldr     w0, [x19, x26, lsl #2]
        ldr     x1, [x20, x26, lsl #3]
        mov     x2, #2
        bl      qwen4_forward
        add     x26, x26, #1
        cmp     x26, x21
        b.lo    1b
        str     x21, [x24]
        mov     x26, #0
2:      mov     x0, x26
        bl      tfb_swap
        ldr     x0, [x23, #CTX_BUF_X]
        ldr     x1, [x23, #CTX_DIM]
        mov     x2, x26
        mov     x3, x21
        bl      q8b_quant
        add     x26, x26, #1
        cmp     x26, x21
        b.lo    2b
        ldr     w0, [x23, #CTX_Q4_EMBED]
        bl      lm_set_wq4
        ldr     x0, [x23, #CTX_LM_PTR]
        cbnz    x0, 3f
        ldr     x0, [x23, #CTX_EMB_PTR]
3:      ldr     x1, [x23, #CTX_VOCAB_SIZE]
        ldr     x2, [x23, #CTX_DIM]
        mov     x3, #CTX_BUF_LOGITS
        bl      tfb_mm
        str     x25, [x24]
        ldp     x25, x26, [sp, #64]
        ldp     x23, x24, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #80
        ret
q4_slot_span:
        cmp     x10, #Q4B_PHIST
        ccmp    x10, #Q4B_IRING, #4, ne
        ccmp    x10, #Q4B_IPOOL, #4, ne
        b.ne    1f
        ADDR    x11, g_want_slots
        ldr     x11, [x11]
        mul     x9, x9, x11
1:      ret

        .global q4_select_slot
q4_select_slot:
        stp     x0, x30, [sp, #-16]!
        bl      q4_need
        ldp     x0, x30, [sp], #16
        ADDR    x9, q4_slot
        str     x0, [x9]
        ADDR    x9, q4_buf
        ADDR    x10, q4_base
        ADDR    x11, q4_sz
        .irp    part,Q4B_PHIST,Q4B_IRING,Q4B_IPOOL
        ldr     x12, [x10, #(\part * 8)]
        ldr     x13, [x11, #(\part * 8)]
        madd    x12, x13, x0, x12
        str     x12, [x9, #(\part * 8)]
        .endr
        ADDR    x9, g_mtp_depth
        ldr     x9, [x9]
        cbz     x9, 2f
        ADDR    x10, q4_saved
        ldr     x10, [x10]
        cbnz    x10, 2f
        ADDR    x10, g_ctx
        ldr     x12, [x10, #CTX_DIM]
        ADDR    x13, g_q4k
        ldr     x13, [x13, #(Q4K_HC * 8)]
        mul     x12, x12, x13
        lsl     x12, x12, #2
        ADDR    x13, q4_stride
        str     x12, [x13]
        ldr     x10, [x10, #CTX_DN_ZERO_BYTES]
        ldr     x11, [x11, #(Q4B_PHIST * 8)]
        add     x10, x10, x11
        ADDR    x11, g_want_slots
        ldr     x11, [x11]
        mul     x12, x12, x11
        madd    x0, x10, x9, x12
        stp     x10, x12, [sp, #-32]!
        str     x30, [sp, #16]
        bl      sys_mmap_anon
        ldr     x30, [sp, #16]
        ldp     x10, x12, [sp], #32
        cmp     x0, #0
        b.le    .Lq4_nomem
        ADDR    x9, q4_saved
        str     x0, [x9]
        add     x0, x0, x12
        ADDR    x9, q4_snaps
        str     x0, [x9]
        add     x0, x0, x10
        str     x0, [x9, #8]
2:      ret
.Lq4_nomem:
        ADDR    x0, q4_nomem
        b       plat_fatal

        .global q4_prime
q4_prime:
        stp     x29, x30, [sp, #-64]!
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        stp     x23, x24, [sp, #48]
        add     x19, x0, x1, lsl #2
        mov     x20, x1
        mov     x21, x2
        ADDR    x9, q4_slot
        ldr     x22, [x9]
        ADDR    x9, q4_buf
        ldr     x23, [x9, #(Q4B_RES * 8)]
        ADDR    x9, q4_stride
        ldr     x24, [x9]
1:      ldr     w0, [x19, #4]!
        mov     x1, x20
        mov     x2, x23
        mov     x3, x22
        bl      mtp_prefill
        add     x20, x20, #1
        add     x23, x23, x24
        subs    x21, x21, #1
        b.ne    1b
        ldp     x23, x24, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #64
        ret

        .global q4_keep_hidden, q4_hidden, q4_residual
q4_keep_hidden:
        mov     x4, x0
        stp     x29, x30, [sp, #-16]!
        bl      q4_hidden
        mov     x5, x0
        mov     x0, x4
        bl      q4_residual
        mov     x1, x0
        mov     x0, x5
        ldp     x29, x30, [sp], #16
        b       tfb_copy
q4_hidden:
        ADDR    x9, q4_slot
        ldr     x10, [x9]
        ADDR    x9, q4_stride
        ldr     x2, [x9]
        ADDR    x9, q4_saved
        ldr     x0, [x9]
        madd    x0, x2, x10, x0
        ret
q4_residual:
        ADDR    x9, q4_stride
        ldr     x2, [x9]
        ADDR    x9, q4_buf
        ldr     x9, [x9, #(Q4B_RES * 8)]
        madd    x0, x2, x0, x9
        ret

        .global q4_restore
q4_restore:
        stp     x29, x30, [sp, #-16]!
        ADDR    x9, q4_snaps
        ldr     x1, [x9, x0, lsl #3]
        ADDR    x9, g_ctx
        ldr     x0, [x9, #CTX_BUF_DN_STATE]
        ldr     x2, [x9, #CTX_DN_ZERO_BYTES]
        cbz     x2, 2f
1:      ldp     q0, q1, [x1], #32
        ldp     q2, q3, [x1], #32
        stp     q0, q1, [x0], #32
        stp     q2, q3, [x0], #32
        subs    x2, x2, #64
        b.ne    1b
2:      ADDR    x9, q4_buf
        ldr     x0, [x9, #(Q4B_PHIST * 8)]
        ADDR    x9, q4_sz
        ldr     x2, [x9, #(Q4B_PHIST * 8)]
        ldp     x29, x30, [sp], #16
        b       tfb_copy

        .section .rodata
q4_nomem: .asciz "MTP: insufficient checkpoint memory"
        .bss
        .balign 8
q4_stride: .skip 8
q4_saved: .skip 8
        .global q4_snaps
q4_snaps: .skip 24
        .text
