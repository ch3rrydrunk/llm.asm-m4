.Lws_qwen:
        cmp     x25, #2
        b.lo    .Lws_qserial
        LDQ     x9, g_mtp_depth
        cbz     x9, .Lws_batch
.Lws_qserial:
        mov     x21, #0
.Lws_qnext:
        ldr     x19, [x26, x21, lsl #3]
        mov     x0, x19
        mov     x1, #0
        bl      ws_place
        mov     x0, x19
        bl      ws_swap_in
        mov     x0, x19
        bl      q4_select_slot
        mov     x0, x19
        bl      ws_slot_ptr
        mov     x20, x0
        bl      ws_qwen_decode
        add     x21, x21, #1
        cmp     x21, x25
        b.lo    .Lws_qnext
        b       .Lws_swap0

ws_can_prime:
        LDQ     x0, g_mtp_depth
        cbz     x0, 1f
        ldr     w10, [x20, #SL_TEMP]
        ldr     x11, [x20, #SL_LP]
        orr     x10, x10, x11
        ldr     x11, [x20, #SL_GRAM]
        orr     x10, x10, x11
        cbnz    x10, 2f
        ADDR    x9, g_q4k
        ldr     x12, [x9, #(Q4K_CR * 8)]
1:      ret
2:      mov     x0, #0
        ret

ws_qwen_decode:
        stp     x29, x30, [sp, #-112]!
        stp     x21, x22, [sp, #16]
        stp     x24, x25, [sp, #32]
        stp     x26, x27, [sp, #48]
        str     x28, [sp, #64]
        ldr     x21, [x20, #SL_POS]
        bl      ws_can_prime
        mov     x22, x0
        cbz     x22, .Lq_single
        ldr     x10, [x20, #SL_MAXTOK]
        ldr     x11, [x20, #SL_NGEN]
        sub     x10, x10, x11
        ldr     x11, [x23, #CTX_MAX_SEQ]
        sub     x11, x11, x21
        cmp     x10, x11
        csel    x10, x10, x11, lo
        cmp     x10, #2
        b.lo    .Lq_single
        sub     x10, x10, #1
        cmp     x22, x10
        csel    x22, x22, x10, lo
        udiv    x10, x21, x12
        msub    x10, x10, x12, x21
        sub     x10, x12, x10
        cmp     x10, #2
        mov     x11, #1
        csel    x22, x11, x22, eq
        add     x24, sp, #80
        add     x25, sp, #96
        ldr     w10, [x20, #SL_TOK]
        str     w10, [x24]
        mov     x26, #0
        bl      q4_hidden
        mov     x27, x0
.Lq_draft:
        ldr     w0, [x24, x26, lsl #2]
        add     x1, x21, x26
        sub     x1, x1, #1
        mov     x2, x27
        mov     x3, x19
        mov     x4, #1
        bl      mtp_forward
        mov     x27, x0
        ldr     x0, [x23, #CTX_BUF_LOGITS]
        ldr     x1, [x23, #CTX_SAMPLE_N]
        bl      argmax_f32
        add     x26, x26, #1
        str     w0, [x24, x26, lsl #2]
        cmp     x26, x22
        b.lo    .Lq_draft
        ADDR    x10, q4_snaps
        ldr     x11, [x10, #8]
        str     x11, [sp, #72]
        str     xzr, [x10, x22, lsl #3]
        STQ     x10, g_dn_snapv
        mov     x0, x24
        add     x1, x22, #1
        mov     x2, x21
        mov     x3, x25
        bl      tfb_verify
        STQ     xzr, g_dn_snapv
        ADDR    x10, q4_snaps
        ldr     x11, [sp, #72]
        str     x11, [x10, #8]
        LDQ     x10, g_mtp_drafts
        add     x10, x10, x22
        STQ     x10, g_mtp_drafts
        LDQ     x10, g_mtp_batches
        add     x10, x10, #1
        STQ     x10, g_mtp_batches
        mov     x26, #0
.Lq_match:
        ldr     w10, [x25, x26, lsl #2]
        add     x11, x26, #1
        ldr     w12, [x24, x11, lsl #2]
        cmp     w10, w12
        b.ne    .Lq_reject
        mov     x26, x11
        cmp     x26, x22
        b.lo    .Lq_match
        b       .Lq_commit
.Lq_reject:
        mov     x0, x26
        bl      q4_restore
.Lq_commit:
        LDQ     x10, g_mtp_accepted
        add     x10, x10, x26
        STQ     x10, g_mtp_accepted
        mov     x27, #0
        cbz     x26, .Lq_keep
.Lq_teacher:
        mov     x0, x27
        bl      q4_residual
        mov     x2, x0
        add     x1, x21, x27
        add     x27, x27, #1
        ldr     w0, [x24, x27, lsl #2]
        mov     x3, x19
        bl      mtp_prefill
        cmp     x27, x26
        b.lo    .Lq_teacher
.Lq_keep:
        mov     x0, x26
        bl      q4_keep_hidden
        mov     x27, #0
.Lq_emit:
        ldr     w1, [x25, x27, lsl #2]
        add     x27, x27, #1
        add     x10, x21, x27
        str     x10, [x20, #SL_POS]
        mov     x0, x19
        bl      ws_after
        ldr     w10, [x20, #SL_STATE]
        cmp     w10, #2
        b.ne    .Lq_return
        cmp     x27, x26
        b.ls    .Lq_emit
        b       .Lq_return
.Lq_single:
        ldr     x0, [x20, #SL_TOK]
        mov     x1, x21
        mov     x2, #1
        bl      transformer_forward
        add     x21, x21, #1
        str     x21, [x20, #SL_POS]
        mov     x0, x19
        bl      ws_pick
        mov     x1, x0
        mov     x0, x19
        bl      ws_after
.Lq_return:
        ldr     x28, [sp, #64]
        ldp     x26, x27, [sp, #48]
        ldp     x24, x25, [sp, #32]
        ldp     x21, x22, [sp, #16]
        ldp     x29, x30, [sp], #112
        ret

        .bss
        .balign 8
        .global g_mtp_drafts, g_mtp_accepted, g_mtp_batches
g_mtp_drafts: .skip 8
g_mtp_accepted: .skip 8
g_mtp_batches: .skip 8
        .text
