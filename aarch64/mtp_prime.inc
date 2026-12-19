        .equ    MTP_PRIME_JOB,  6
        .equ    MTP_PACK_EH,    0
        .equ    MTP_STORE_KV,   1
        .equ    MTP_ROW_SHIFT,  4

        .type   mtp_prime_batch, %function
mtp_prime_batch:
        stp     x29, x30, [sp, #-112]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        stp     x23, x24, [sp, #48]
        stp     x25, x26, [sp, #64]
        stp     x27, x28, [sp, #80]
        ADDR    x19, g_ctx
        mov     x20, x0
        mov     x21, x1
        mov     x22, x2
        ADDR    x23, mtp_slots
        add     x23, x23, x3, lsl #MTP_S_SHIFT
        ADDR    x24, g_mtp
        ldr     x9, [x23]
        cbnz    x9, 1f
        mov     x0, x23
        bl      mtp_alloc
1:
        mov     x0, #0
        bl      q4kb_hold
        ADDR    x9, tfb_n
        ldr     x10, [x9]
        stp     x0, x10, [sp, #96]
        str     x22, [x9]
        mov     x25, #0
        ADDR    x26, tfb_slots
.Lmtp_embeddings:
        ldr     w0, [x20, #4]!
        bl      tfb_embed
        ldr     x0, [x26, #(CTX_BUF_Q - TFB_LO)]
        ldr     x1, [x19, #CTX_BUF_X]
        ldr     x2, [x24, #MTP_ENORM]
        ldr     x3, [x19, #CTX_DIM]
        ldr     s0, [x19, #CTX_RMS_EPS]
        bl      rmsnorm_avx2
        add     x26, x26, #TFB_SZ
        add     x25, x25, #1
        cmp     x25, x22
        b.lo    .Lmtp_embeddings

        ldr     w0, [x24, #MTP_EH_WT]
        bl      matmul_set_wq4
        ADDR    x9, g_q4k
        ldr     x27, [x9, #(Q4K_HC * 8)]
        mov     x28, #TFB_PF_MAX
        udiv    x28, x28, x27
        mov     x25, #0
.Lmtp_streams:
        sub     x26, x22, x25
        cmp     x26, x28
        csel    x26, x26, x28, lo
        mul     x10, x26, x27
        ADDR    x9, q8b_n
        str     x10, [x9]
        mov     x0, #MTP_PACK_EH
        mov     x1, x25
        mov     x2, #MTP_PRIME_JOB
        mov     x3, x26
        bl      tp_gqa_attn
        ldr     x0, [x24, #MTP_EH]
        mov     x1, #0
        ADDR    x9, q8b_out
        ldr     x2, [x9]
        ldr     x3, [x19, #CTX_DIM]
        lsl     x4, x3, #1
        bl      tp_matmul_q8_0
        add     x25, x25, x26
        cmp     x25, x22
        b.lo    .Lmtp_streams
        ADDR    x9, q8b_n
        str     xzr, [x9]

        ADDR    x25, q4_buf
        ldp     x26, x9, [x25, #(Q4B_RES * 8)]
        str     x9, [x25, #(Q4B_RES * 8)]
        add     x28, x24, #MTP_Q4L
        ldp     x0, x1, [x28, #Q4L_HCAN]
        ldr     x2, [x28, #Q4L_HCAU]
        ldrh    w3, [x28, #Q4L_WT_HCAD]
        mov     x4, #0
        mov     x5, #QS_NORM
        mov     x6, #QS_GATE
        bl      q4_tb_mix
        str     x26, [x25, #(Q4B_RES * 8)]

        ldrb    w9, [x28, #Q4L_QSA]
        cbz     w9, .Lmtp_projection
        ldrb    w0, [x28, #Q4L_WT_IK]
        bl      matmul_set_wq4
        ldr     x0, [x28, #Q4L_IK]
        ADDR    x9, g_q4k
        ldr     x1, [x9, #(Q4K_IKL * 8)]
        ldr     x2, [x19, #CTX_DIM]
        mov     x3, #CTX_BUF_ATT_OUT
        bl      tfb_mm
        ldp     x26, x27, [x25, #(Q4B_IRING * 8)]
        mov     x20, #0
.Lmtp_index:
        add     x3, x21, x20
        ADDR    x9, g_q4k
        ldr     x9, [x9, #(Q4K_CR * 8)]
        udiv    x9, x3, x9
        and     x9, x9, #1
        ADDR    x10, mtp_buffers
        ldr     x10, [x10, #MTP_B_RAW_SIZE]
        ldp     x11, x12, [x23, #MTP_S_INDEX]
        madd    x11, x9, x10, x11
        stp     x11, x12, [x25, #(Q4B_IRING * 8)]
        ADDR    x9, tfb_slots
        mov     x10, #TFB_SZ
        madd    x9, x20, x10, x9
        ldr     x0, [x9, #(CTX_BUF_ATT_OUT - TFB_LO)]
        mov     x1, x28
        mov     x2, #0
        bl      q4_idx_put
        add     x20, x20, #1
        cmp     x20, x22
        b.lo    .Lmtp_index
        stp     x26, x27, [x25, #(Q4B_IRING * 8)]

.Lmtp_projection:
        add     x27, x24, #MTP_LT
        ldr     x1, [x19, #CTX_Q_DIM]
        ldr     x9, [x19, #CTX_KV_DIM]
        add     x26, x1, x9, lsl #1
        ldr     x3, [x27, #LT_PROJ_M]
        cmp     x3, x26
        csel    x3, x3, x26, lo
        subs    x3, x3, x1
        b.ls    .Lmtp_pieces
        SET_WT  LT_WT_PROJ
        ADDR    x9, tfb_slots
        ADDR    x10, q8b_out
        mov     x11, #0
1:
        ldr     x12, [x9, #(CTX_BUF_Q - TFB_LO)]
        str     x12, [x10, x11, lsl #3]
        add     x9, x9, #TFB_SZ
        add     x11, x11, #1
        cmp     x11, x22
        b.lo    1b
        ADDR    x9, q8b_n
        str     x22, [x9]
        ldr     x0, [x27, #LT_SLOT + 2*8]
        mov     x2, #MTP_PRIME_JOB
        lsr     x3, x3, #MTP_ROW_SHIFT
        bl      tp_gqa_attn
        ADDR    x9, q8b_n
        str     xzr, [x9]
.Lmtp_pieces:
        ldr     x20, [x27, #LT_NPC]
        add     x25, x27, #LT_PC
        cbz     x20, .Lmtp_v
1:
        ldr     w5, [x25, #LT_PC_ROW]
        subs    x1, x26, x5
        b.ls    .Lmtp_v
        ldr     w9, [x25, #LT_PC_M]
        cmp     x1, x9
        csel    x1, x1, x9, lo
        ldr     w0, [x25, #LT_PC_WT]
        bl      matmul_set_wq4
        ldr     x0, [x25, #LT_PC_PTR]
        ldr     x2, [x19, #CTX_DIM]
        mov     x3, #CTX_BUF_Q
        lsl     x5, x5, #2
        bl      tfb_mmo
        add     x25, x25, #LT_PC_SIZE
        subs    x20, x20, #1
        b.ne    1b
.Lmtp_v:
        ldrb    w0, [x27, #LT_WT_V]
        cmp     w0, #LT_WT_FUSED
        b.eq    .Lmtp_store
        bl      matmul_set_wq4
        ldr     x0, [x27, #LT_SLOT + LT_V_SLOT*8]
        ldr     x1, [x19, #CTX_KV_DIM]
        ldr     x2, [x19, #CTX_DIM]
        mov     x3, #CTX_BUF_V
        bl      tfb_mm
.Lmtp_store:
        mov     x0, #MTP_STORE_KV
        mov     x1, x21
        mov     x2, #MTP_PRIME_JOB
        mov     x3, x22
        bl      tp_gqa_attn
        ldp     x0, x10, [sp, #96]
        ADDR    x9, tfb_n
        str     x10, [x9]
        bl      q4kb_hold
        ldp     x27, x28, [sp, #80]
        ldp     x25, x26, [sp, #64]
        ldp     x23, x24, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #112
        ret
        .size   mtp_prime_batch, . - mtp_prime_batch

        .type   mtp_prime_range, %function
mtp_prime_range:
        cmp     x3, x4
        b.hs    1f
        cmp     x0, #MTP_STORE_KV
        b.lo    mtp_pack_range
        b.eq    mtp_store_range
        add     x5, x1, x4, lsl #MTP_ROW_SHIFT
        add     x4, x1, x3, lsl #MTP_ROW_SHIFT
        ADDR    x9, g_ctx
        ldr     x3, [x9, #CTX_DIM]
        ADDR    x9, q8b_out
        ldr     x2, [x9]
        mov     x1, #0
        b       matmul_q8_0_range
1:      ret
        .size   mtp_prime_range, . - mtp_prime_range

        .type   mtp_pack_range, %function
mtp_pack_range:
        stp     x29, x30, [sp, #-96]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        stp     x23, x24, [sp, #48]
        stp     x25, x26, [sp, #64]
        stp     x27, x28, [sp, #80]
        ADDR    x20, g_ctx
        add     x21, x1, x3
        add     x22, x1, x4
        ldr     x23, [x20, #CTX_DIM]
        ADDR    x9, g_q4k
        ldr     x25, [x9, #(Q4K_HC * 8)]
        mul     x24, x3, x25
        ADDR    x19, tfb_slots
        mov     x9, #TFB_SZ
        madd    x19, x21, x9, x19
1:
        ADDR    x9, q4_buf
        ldp     x1, x27, [x9, #(Q4B_RES * 8)]
        mul     x3, x23, x25
        mul     x9, x21, x3
        add     x1, x1, x9, lsl #2
        add     x27, x27, x9, lsl #2
        mov     x0, x27
        ADDR    x9, g_mtp
        ldr     x2, [x9, #MTP_HNORM]
        ldr     s0, [x20, #CTX_RMS_EPS]
        bl      rmsnorm_avx2
        SLOTP   x26, CTX_BUF_Q
        mov     x28, x25
2:
        add     x0, x26, x23, lsl #2
        mov     x1, x27
        mov     x2, x23
        bl      q4_copy
        ADDR    x9, q8b_out
        str     x27, [x9, x24, lsl #3]
        mov     x0, x26
        lsl     x1, x23, #1
        mov     x2, x24
        ADDR    x9, q8b_n
        ldr     x3, [x9]
        bl      q8b_quant
        add     x27, x27, x23, lsl #2
        add     x24, x24, #1
        subs    x28, x28, #1
        b.ne    2b
        add     x19, x19, #TFB_SZ
        add     x21, x21, #1
        cmp     x21, x22
        b.lo    1b
        ldp     x27, x28, [sp, #80]
        ldp     x25, x26, [sp, #64]
        ldp     x23, x24, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #96
        ret
        .size   mtp_pack_range, . - mtp_pack_range

        .type   mtp_store_range, %function
mtp_store_range:
        stp     x29, x30, [sp, #-96]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        stp     x23, x24, [sp, #48]
        stp     x25, x26, [sp, #64]
        stp     x27, x28, [sp, #80]
        ADDR    x19, tfb_slots
        mov     x9, #TFB_SZ
        madd    x19, x3, x9, x19
        ADDR    x20, g_ctx
        add     x21, x1, x3
        add     x22, x1, x4
        ADDR    x9, q4_slot
        ldr     x9, [x9]
        ADDR    x23, mtp_slots
        add     x23, x23, x9, lsl #MTP_S_SHIFT
        ldr     x24, [x20, #CTX_HEAD_DIM]
        ADDR    x9, g_mtp
        ldr     x25, [x9, #(MTP_LT + LT_SLOT + 7*8)]
        lsl     x28, x24, #2
        KVHALF  x28, x9
.Lmtp_kv_token:
        SLOTP   x0, CTX_BUF_COS
        SLOTP   x1, CTX_BUF_SIN
        ldr     x2, [x20, #CTX_BUF_INV_FREQ]
        ldr     x3, [x20, #CTX_ROT_DIM]
        lsr     x3, x3, #1
        mov     x4, x21
        bl      arch_rope_cs
        SLOTP   x26, CTX_BUF_K
        ldr     x27, [x20, #CTX_N_KV_HEADS]
1:
        mov     x0, x26
        mov     x1, x26
        mov     x2, x25
        mov     x3, x24
        ldr     s0, [x20, #CTX_RMS_EPS]
        bl      rmsnorm_avx2
        mov     x0, x26
        SLOTP   x1, CTX_BUF_COS
        SLOTP   x2, CTX_BUF_SIN
        mov     x3, #1
        ldr     x4, [x20, #CTX_ROT_DIM]
        bl      rope_apply_avx2
        add     x26, x26, x24, lsl #2
        subs    x27, x27, #1
        b.ne    1b
        ldp     x0, x2, [x23]
        madd    x0, x21, x28, x0
        madd    x2, x21, x28, x2
        SLOTP   x1, CTX_BUF_K
        SLOTP   x3, CTX_BUF_V
        lsl     x12, x24, #2
        ldr     x13, [x20, #CTX_MAX_SEQ]
        mul     x13, x13, x28
        ldr     x14, [x20, #CTX_N_KV_HEADS]
        cmp     x12, x28
        b.eq    .Lmtp_store_f32
        KV_STORE_H
        b       .Lmtp_kv_next
.Lmtp_store_f32:
        mov     x9, #0
2:
        add     x10, x1, x9
        ldp     q0, q1, [x10]
        add     x10, x3, x9
        ldp     q2, q3, [x10]
        add     x10, x0, x9
        stp     q0, q1, [x10]
        add     x10, x2, x9
        stp     q2, q3, [x10]
        add     x9, x9, #32
        cmp     x9, x12
        b.lo    2b
        add     x1, x1, x12
        add     x3, x3, x12
        add     x0, x0, x13
        add     x2, x2, x13
        subs    x14, x14, #1
        b.ne    .Lmtp_store_f32
.Lmtp_kv_next:
        add     x19, x19, #TFB_SZ
        add     x21, x21, #1
        cmp     x21, x22
        b.lo    .Lmtp_kv_token
        ldp     x27, x28, [sp, #80]
        ldp     x25, x26, [sp, #64]
        ldp     x23, x24, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #96
        ret
        .size   mtp_store_range, . - mtp_store_range
