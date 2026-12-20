        .equ    Q4P_SHIFT,       6
        .equ    Q4P_KV,         32
        .equ    Q4P_PROMPT,     48
        .equ    Q4P_N,          16
        .equ    Q4P_FLAGS,      24
        .equ    Q4P_VALID,       2
        .equ    Q4P_VALID_BIT,   1
        .equ    Q4P_MIN_TOKENS, 64
        .equ    Q4P_IM_START,   248045
        .equ    Q4P_SYSTEM,     8678
        .equ    Q4P_NL,          198

        .text
        .global q4_reuse
        .type   q4_reuse, %function
q4_reuse:
        ADDR    x9, q4_prefix_slots
        add     x9, x9, x0, lsl #Q4P_SHIFT
        cmp     x1, #Q4P_MIN_TOKENS
        b.ls    .Lq4p_no_candidate
        ADDR    x10, g_ctx
        ldr     x11, [x10, #CTX_BUF_PROMPT]
        ldr     x5, [x10, #CTX_EOS_1]
        ldr     x6, [x10, #CTX_EOS_2]
        movz    w12, #(Q4P_IM_START & 0xffff)
        movk    w12, #(Q4P_IM_START >> 16), lsl #16
        mov     w13, #Q4P_SYSTEM
        mov     w14, #Q4P_NL
        ldp     w7, w8, [x11]
        cmp     w7, w12
        ccmp    w8, w13, #0, eq
        ldr     w7, [x11, #8]
        ccmp    w7, w14, #0, eq
        b.ne    .Lq4p_no_candidate
        mov     x4, #3
.Lq4p_preamble_end:
        ldr     w7, [x11, x4, lsl #2]
        cmp     x7, x5
        b.eq    .Lq4p_next_system
        add     x4, x4, #1
        cmp     x4, #(Q4P_MIN_TOKENS - 4)
        b.lo    .Lq4p_preamble_end
        b       .Lq4p_no_candidate
.Lq4p_next_system:
        add     x10, x11, x4, lsl #2
        ldp     w7, w8, [x10, #4]
        cmp     w7, w14
        ccmp    w8, w12, #0, eq
        ldp     w7, w8, [x10, #12]
        ccmp    w7, w13, #0, eq
        ccmp    w8, w14, #0, eq
        b.ne    .Lq4p_no_candidate
        add     x4, x4, #5
.Lq4p_find_end:
        ldr     w7, [x11, x4, lsl #2]
        cmp     x7, x5
        ccmp    x7, x6, #4, ne
        b.eq    .Lq4p_align
        add     x4, x4, #1
        cmp     x4, x1
        b.lo    .Lq4p_find_end
        b       .Lq4p_no_candidate
.Lq4p_align:
        ADDR    x10, g_q4k
        ldr     x10, [x10, #(Q4K_CR * 8)]
        neg     x5, x10
        and     x5, x5, x10
        mov     x6, #16
        cmp     x5, x6
        csel    x5, x5, x6, lo
        udiv    x10, x10, x5
        lsl     x10, x10, #4
        udiv    x5, x4, x10
        mul     x4, x5, x10
        cmp     x4, #Q4P_MIN_TOKENS
        b.lo    .Lq4p_no_candidate
        cmp     x2, #0
        cset    x2, ne
        mov     x15, x0
        mov     x16, x9
        mov     x17, #-1
.Lq4p_probe:
        ldp     x5, x6, [x16, #Q4P_N]
        and     x7, x6, #1
        cmp     x4, x5
        ccmp    x7, x2, #0, eq
        b.ne    .Lq4p_next
        ldr     x14, [x16]
        tbnz    x6, #Q4P_VALID_BIT, .Lq4p_compare
        cmp     x15, x0
        b.eq    .Lq4p_next
        ldr     x14, [x16, #Q4P_PROMPT]
.Lq4p_compare:
        mov     x12, x11
        mov     x5, x4
.Lq4p_match_ids:
        ldp     x6, x7, [x12], #16
        ldp     x8, x10, [x14], #16
        cmp     x6, x8
        ccmp    x7, x10, #0, eq
        b.ne    .Lq4p_next
        subs    x5, x5, #4
        b.ne    .Lq4p_match_ids
        ldr     w6, [x12]
        ldr     w7, [x14]
        cmp     w6, w7
        b.ne    .Lq4p_next
        ldr     x6, [x16, #Q4P_FLAGS]
        tbz     x6, #Q4P_VALID_BIT, .Lq4p_wait
        stp     x29, x30, [sp, #-64]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        stp     x23, x24, [sp, #48]
        mov     x19, x4
        mov     x20, x11
        mov     x23, x0
        mov     x24, x14
        cmp     x0, x15
        b.eq    .Lq4p_restore
        stp     x19, x2, [x9, #Q4P_N]
        add     x0, x16, #Q4P_KV
        mov     x1, x15
        mov     x4, x2
        mov     x2, x23
        mov     x3, x19
        bl      q4_fork_rows
        ADDR    x9, g_shared_tokens
        ldr     x10, [x9]
        add     x10, x10, x19
        str     x10, [x9]
.Lq4p_restore:
        ADDR    x21, q4_tokh
        mov     x0, x23
        add     x21, x21, x0, lsl #10
        and     x22, x19, #255
        add     x0, x24, #16
        mov     x1, #0
        bl      q4_prefix_state
        cmp     x19, #256
        b.lo    .Lq4p_history_tail
        sub     x2, x19, #256
        add     x1, x20, x2, lsl #2
        add     x0, x21, x22, lsl #2
        mov     x2, #256
        sub     x2, x2, x22
        lsl     x2, x2, #2
        bl      q4_prefix_copy
.Lq4p_history_tail:
        cbz     x22, .Lq4p_count
        sub     x1, x19, x22
        add     x1, x20, x1, lsl #2
        mov     x0, x21
        lsl     x2, x22, #2
        bl      q4_prefix_copy
.Lq4p_count:
        mov     x0, x23
        mov     x1, x19
        bl      q4_capture
        ADDR    x9, g_reused_tokens
        ldr     x10, [x9]
        add     x10, x10, x19
        str     x10, [x9]
        mov     x0, x19
        ldp     x23, x24, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #64
        ret
.Lq4p_next:
        cmp     x15, x0
        b.ne    .Lq4p_scan
        ADDR    x5, g_share_prefix
        ldr     x5, [x5]
        cbz     x5, .Lq4p_miss
        ADDR    x5, g_ctx
        ldp     x6, x7, [x5, #CTX_BUF_K_CACHE]
        stp     x6, x7, [x9, #Q4P_KV]
        str     x11, [x9, #Q4P_PROMPT]
.Lq4p_scan:
        add     x17, x17, #1
        cmp     x17, x0
        cinc    x17, x17, eq
        cmp     x17, #MTP_S_COUNT
        b.hs    .Lq4p_miss
        mov     x15, x17
        ADDR    x16, q4_prefix_slots
        add     x16, x16, x15, lsl #Q4P_SHIFT
        b       .Lq4p_probe
.Lq4p_wait:
        stp     xzr, xzr, [x9, #Q4P_N]
        mov     x0, #-1
        ret
.Lq4p_no_candidate:
        mov     x4, #0
        mov     x2, #0
.Lq4p_miss:
        stp     x4, x2, [x9, #Q4P_N]
        mov     x0, #0
        ret
        .size   q4_reuse, . - q4_reuse

        .global q4_prefix_cap
        .type   q4_prefix_cap, %function
q4_prefix_cap:
        ADDR    x9, q4_prefix_slots
        add     x9, x9, x1, lsl #Q4P_SHIFT
        ldr     x10, [x9, #Q4P_N]
        subs    x10, x10, x2
        b.ls    1f
        cmp     x10, x0
        csel    x0, x10, x0, lo
1:      ret
        .size   q4_prefix_cap, . - q4_prefix_cap

        .global q4_capture
        .type   q4_capture, %function
q4_capture:
        ADDR    x9, q4_prefix_slots
        add     x9, x9, x0, lsl #Q4P_SHIFT
        ldp     x10, x11, [x9, #Q4P_N]
        cbz     x10, .Lq4p_skip_capture
        tbnz    x11, #Q4P_VALID_BIT, .Lq4p_skip_capture
        cmp     x1, x10
        b.lo    .Lq4p_skip_capture
        b.hi    .Lq4p_abandon
        stp     x29, x30, [sp, #-64]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        str     x23, [sp, #48]
        mov     x19, x9
        mov     x20, x10
        ADDR    x21, g_ctx
        ldp     x22, x11, [x19]
        ADDR    x9, q4_sz
        ldr     x10, [x9, #(Q4B_PHIST * 8)]
        ldr     x23, [x21, #CTX_DN_ZERO_BYTES]
        add     x23, x23, x10
        add     x23, x23, x20, lsl #2
        add     x23, x23, #16
        add     x23, x23, #4095
        and     x23, x23, #~4095
        cmp     x11, x23
        b.hs    .Lq4p_save
        cbz     x22, .Lq4p_alloc
        mov     x0, x22
        mov     x1, x11
        bl      sys_munmap
        stp     xzr, xzr, [x19]
.Lq4p_alloc:
        mov     x0, x23
        bl      sys_mmap_anon
        cmp     x0, #0
        b.le    .Lq4p_no_memory
        mov     x22, x0
        stp     x22, x23, [x19]
.Lq4p_save:
        mov     x0, x22
        ldr     x1, [x21, #CTX_BUF_PROMPT]
        lsl     x2, x20, #2
        bl      q4_prefix_copy
        ldr     w9, [x1]
        str     w9, [x0]
        add     x0, x0, #16
        mov     x1, #1
        bl      q4_prefix_state
        ldr     x9, [x19, #Q4P_FLAGS]
        orr     x9, x9, #Q4P_VALID
        str     x9, [x19, #Q4P_FLAGS]
        b       .Lq4p_capture_return
.Lq4p_no_memory:
        stp     xzr, xzr, [x19, #Q4P_N]
.Lq4p_capture_return:
        ldr     x23, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #64
.Lq4p_skip_capture:
        ret
        .size   q4_capture, . - q4_capture

        .global q4_has_checkpoint
q4_has_checkpoint:
        ADDR    x9, q4_prefix_slots
        add     x9, x9, x0, lsl #Q4P_SHIFT
        ldr     x0, [x9, #Q4P_FLAGS]
        ands    x0, x0, #Q4P_VALID
        b.eq    .Lq4p_abandon
        ret

        .global q4_forget
        .type   q4_forget, %function
q4_forget:
        ADDR    x9, q4_prefix_slots
        add     x9, x9, x0, lsl #Q4P_SHIFT
.Lq4p_abandon:
        stp     xzr, xzr, [x9, #Q4P_N]
        ret
        .size   q4_forget, . - q4_forget

        .type   q4_prefix_state, %function
q4_prefix_state:
        stp     x29, x30, [sp, #-16]!
        mov     x29, sp
        ADDR    x9, g_ctx
        ldr     x2, [x9, #CTX_DN_ZERO_BYTES]
        ldr     x10, [x9, #CTX_BUF_DN_STATE]
        add     x3, x0, x2
        mov     x4, x1
        cmp     x4, #0
        csel    x1, x0, x10, eq
        csel    x0, x10, x0, eq
        cbz     x2, .Lq4p_phist
        bl      q4_prefix_copy
.Lq4p_phist:
        ADDR    x9, q4_buf
        ldr     x10, [x9, #(Q4B_PHIST * 8)]
        ADDR    x9, q4_sz
        ldr     x2, [x9, #(Q4B_PHIST * 8)]
        cmp     x4, #0
        csel    x0, x10, x3, eq
        csel    x1, x3, x10, eq
        ldp     x29, x30, [sp], #16
        b       q4_prefix_copy
        .size   q4_prefix_state, . - q4_prefix_state

        .type   q4_prefix_copy, %function
q4_prefix_copy:
        ldp     q0, q1, [x1], #32
        ldp     q2, q3, [x1], #32
        stp     q0, q1, [x0], #32
        stp     q2, q3, [x0], #32
        subs    x2, x2, #64
        b.ne    q4_prefix_copy
        ret
        .size   q4_prefix_copy, . - q4_prefix_copy

        .bss
        .balign 16
q4_prefix_slots: .skip MTP_S_COUNT << Q4P_SHIFT
        .global g_reused_tokens
        .balign 8
g_reused_tokens: .skip 8
        .global g_shared_tokens
g_shared_tokens: .skip 8
        .text
