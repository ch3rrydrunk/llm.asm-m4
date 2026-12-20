        .equ    MTP_ENORM,      0
        .equ    MTP_HNORM,      8
        .equ    MTP_EH,         16
        .equ    MTP_EH_WT,      24
        .equ    MTP_HEAD,       32
        .equ    MTP_LT,         64
        .equ    MTP_Q4L,        MTP_LT + LT_STRIDE

        .equ    MTP_S_INDEX,    16
        .equ    MTP_S_POOL,     MTP_S_INDEX + 8
        .equ    MTP_S_SHIFT,    5
        .equ    MTP_S_COUNT,    4
        .equ    MTP_B_ROPE,     8
        .equ    MTP_B_PACK,     24
        .equ    MTP_B_RAW_SIZE, 32
        .equ    MTP_B_SIZE,     40

        .equ    MTP_F_KV,       96
        .equ    MTP_F_INDEX,    112
        .equ    MTP_F_ROPE,     128
        .equ    MTP_F_SIZE,     144
        .equ    MTP_PREFILL,    2

        .text
        .type   mtp_alloc, %function
mtp_alloc:
        stp     x29, x30, [sp, #-80]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        stp     x23, x24, [sp, #48]
        stp     x25, x26, [sp, #64]
        mov     x19, x0
        ADDR    x20, g_ctx
        ADDR    x21, g_q4k
        ADDR    x22, mtp_buffers

        ldr     x9, [x20, #CTX_MAX_SEQ]
        ldr     x23, [x20, #CTX_KV_DIM]
        mul     x23, x23, x9
        lsl     x23, x23, #2
        KVHALF  x23, x10
        ALIGN64 x23
        ldr     x10, [x21, #(Q4K_CR * 8)]
        ldr     x11, [x21, #(Q4K_IKL * 8)]
        lsl     x11, x11, #2
        mul     x24, x10, x11
        udiv    x9, x9, x10
        add     x9, x9, #1
        mul     x25, x9, x11
        add     x26, x23, x24
        add     x26, x25, x26, lsl #1
        ldr     x9, [x22]
        mov     x0, x26
        cbnz    x9, 1f
        ldr     x9, [x20, #CTX_DIM]
        ldr     x10, [x21, #(Q4K_HC * 8)]
        ldr     x11, [x20, #CTX_ROT_DIM]
        madd    x9, x9, x10, x11
        add     x0, x0, x9, lsl #2
1:
        bl      sys_mmap_anon
        cbz     x0, .Lmtp_alloc_fail
        tbnz    x0, #63, .Lmtp_alloc_fail
        add     x9, x0, x23
        stp     x0, x9, [x19]
        add     x9, x9, x23
        add     x10, x9, x24, lsl #1
        stp     x9, x10, [x19, #MTP_S_INDEX]
        ldr     x9, [x22]
        cbnz    x9, 2f
        add     x0, x0, x26
        ldr     x9, [x20, #CTX_DIM]
        ldr     x10, [x21, #(Q4K_HC * 8)]
        mul     x9, x9, x10
        add     x9, x0, x9, lsl #2
        ldr     x10, [x20, #CTX_ROT_DIM]
        add     x10, x9, x10, lsl #1
        stp     x0, x9, [x22]
        str     x10, [x22, #(MTP_B_ROPE + 8)]
        str     x24, [x22, #MTP_B_RAW_SIZE]
        ldr     x9, [x20, #CTX_HEAD_DIM]
        ucvtf   s0, x9
        fsqrt   s0, s0
        fmov    s1, #1.0
        fdiv    s0, s1, s0
        fmov    w11, s0
        ldr     x9, [x20, #CTX_N_HEADS]
        ldr     x10, [x20, #CTX_N_KV_HEADS]
        udiv    x9, x9, x10
        orr     x9, x11, x9, lsl #32
        str     x9, [x22, #MTP_B_PACK]
2:
        ldp     x25, x26, [sp, #64]
        ldp     x23, x24, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #80
        ret
.Lmtp_alloc_fail:
        ADDR    x0, q4_e_mem
        bl      str_len
        mov     x2, x0
        ADDR    x1, q4_e_mem
        mov     x0, #2
        bl      sys_write_all
        mov     x0, #1
        bl      sys_exit_group
        brk     #0
        .size   mtp_alloc, . - mtp_alloc

        .global mtp_prefill
        .type   mtp_prefill, %function
mtp_prefill:
        mov     x4, #MTP_PREFILL
        b       mtp_forward
        .size   mtp_prefill, . - mtp_prefill

        .global mtp_forward
        .type   mtp_forward, %function
mtp_forward:
        stp     x29, x30, [sp, #-MTP_F_SIZE]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        stp     x23, x24, [sp, #48]
        stp     x25, x26, [sp, #64]
        stp     x27, x28, [sp, #80]
        mov     w28, w0
        mov     x20, x1
        mov     x21, x2
        ADDR    x22, mtp_slots
        add     x22, x22, x3, lsl #MTP_S_SHIFT
        mov     x23, x4
        ADDR    x19, g_ctx
        ADDR    x26, g_mtp
        ldr     x24, [x19, #CTX_DIM]
        bl      q4_need
        ldr     x9, [x22]
        cbnz    x9, 1f
        mov     x0, x22
        bl      mtp_alloc
1:
        mov     w0, w28
        bl      tfb_embed
        ldr     x28, [x19, #CTX_BUF_Q]
        mov     x0, x28
        ldr     x1, [x19, #CTX_BUF_X]
        ldr     x2, [x26, #MTP_ENORM]
        mov     x3, x24
        ldr     s0, [x19, #CTX_RMS_EPS]
        bl      rmsnorm_avx2

        ADDR    x9, q4_buf
        ldr     x0, [x9, #(Q4B_XN * 8)]
        mov     x1, x21
        mov     x21, x0
        ldr     x2, [x26, #MTP_HNORM]
        ADDR    x9, g_q4k
        ldr     x27, [x9, #(Q4K_HC * 8)]
        mul     x3, x24, x27
        ldr     s0, [x19, #CTX_RMS_EPS]
        bl      rmsnorm_avx2

        ldr     w0, [x26, #MTP_EH_WT]
        bl      matmul_set_wq4
        ADDR    x9, mtp_buffers
        ldr     x25, [x9]
2:
        add     x0, x28, x24, lsl #2
        mov     x1, x21
        mov     x2, x24
        bl      q4_copy
        ldr     x0, [x26, #MTP_EH]
        mov     x1, x28
        mov     x2, x25
        mov     x3, x24
        lsl     x4, x24, #1
        bl      tp_matmul_q8_0
        add     x21, x21, x24, lsl #2
        add     x25, x25, x24, lsl #2
        subs    x27, x27, #1
        b.ne    2b

        ADDR    x9, mtp_buffers
        ldr     x25, [x9]
        add     x27, x26, #MTP_Q4L
        mov     x0, x25
        mov     x1, x27
        mov     x2, #0
        bl      q4_mix_lt

        ADDR    x21, q4_buf
        ldp     x9, x10, [x19, #CTX_BUF_K_CACHE]
        stp     x9, x10, [sp, #MTP_F_KV]
        ldp     x9, x10, [x22]
        stp     x9, x10, [x19, #CTX_BUF_K_CACHE]
        ldp     x9, x10, [x21, #(Q4B_IRING * 8)]
        stp     x9, x10, [sp, #MTP_F_INDEX]
        ldp     x9, x10, [x22, #MTP_S_INDEX]
        ADDR    x11, g_q4k
        ldr     x11, [x11, #(Q4K_CR * 8)]
        udiv    x11, x20, x11
        and     x11, x11, #1
        ADDR    x12, mtp_buffers
        ldr     x13, [x12, #MTP_B_RAW_SIZE]
        madd    x9, x11, x13, x9
        stp     x9, x10, [x21, #(Q4B_IRING * 8)]
        ldp     x9, x10, [x19, #CTX_BUF_COS]
        stp     x9, x10, [sp, #MTP_F_ROPE]
        ldp     x0, x1, [x12, #MTP_B_ROPE]
        stp     x0, x1, [x19, #CTX_BUF_COS]
        ldr     x2, [x19, #CTX_BUF_INV_FREQ]
        ldr     x3, [x19, #CTX_ROT_DIM]
        lsr     x3, x3, #1
        mov     x4, x20
        bl      arch_rope_cs

        add     x28, x26, #MTP_LT
        mov     x0, x28
        mov     x1, x27
        mov     x2, x20
        mov     x3, #0
        ADDR    x9, mtp_buffers
        ldr     x4, [x9, #MTP_B_PACK]
        cmp     x23, #MTP_PREFILL
        csel    x4, xzr, x4, eq
        bl      q4_attn_one

        ldp     x9, x10, [sp, #MTP_F_KV]
        stp     x9, x10, [x19, #CTX_BUF_K_CACHE]
        ldp     x9, x10, [sp, #MTP_F_INDEX]
        stp     x9, x10, [x21, #(Q4B_IRING * 8)]
        ldp     x9, x10, [sp, #MTP_F_ROPE]
        stp     x9, x10, [x19, #CTX_BUF_COS]
        cmp     x23, #MTP_PREFILL
        b.eq    .Lmtp_done

        ldr     x20, [x21, #(Q4B_INJ * 8)]
        mov     x0, x25
        ldr     x1, [x19, #CTX_BUF_XB]
        mov     x2, x20
        bl      q4_comb
        mov     x0, x25
        mov     x1, x27
        mov     x2, #1
        bl      q4_mix_lt
        mov     x0, x28
        bl      moe_ffn
        mov     x0, x25
        ldr     x1, [x19, #CTX_BUF_XB]
        mov     x2, x20
        bl      q4_comb
        cbz     x23, .Lmtp_done

        add     x9, x26, #MTP_HEAD
        mov     x0, x25
        ldp     x1, x2, [x9]
        ldr     x3, [x9, #16]
        ldrh    w4, [x9, #24]
        ldr     x5, [x19, #CTX_BUF_X]
        mov     x6, #0
        bl      q4_mix_one
        ldr     w0, [x19, #CTX_Q4_EMBED]
        bl      lm_set_wq4
        ldr     x0, [x19, #CTX_LM_PTR]
        cbnz    x0, 3f
        ldr     x0, [x19, #CTX_EMB_PTR]
3:
        ldr     x1, [x19, #CTX_BUF_X]
        ldr     x2, [x19, #CTX_BUF_LOGITS]
        ldr     x3, [x19, #CTX_VOCAB_SIZE]
        mov     x4, x24
        bl      q4_head
.Lmtp_done:
        mov     x0, x25
        ldp     x27, x28, [sp, #80]
        ldp     x25, x26, [sp, #64]
        ldp     x23, x24, [sp, #48]
        ldp     x21, x22, [sp, #32]
        ldp     x19, x20, [sp, #16]
        ldp     x29, x30, [sp], #MTP_F_SIZE
        ret
        .size   mtp_forward, . - mtp_forward

        .bss
        .balign 16
mtp_slots:
        .skip   MTP_S_COUNT << MTP_S_SHIFT
mtp_buffers:
        .skip   MTP_B_SIZE
        .text

        .include "mtp_prime.inc"
