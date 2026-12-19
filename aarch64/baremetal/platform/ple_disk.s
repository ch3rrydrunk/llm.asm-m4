        .include "bm.inc"

        .equ    PD_C_DFSEL,     0x00
        .equ    PD_C_DF,        0x04
        .equ    PD_C_GFSEL,     0x08
        .equ    PD_C_GF,        0x0c
        .equ    PD_C_STATUS,    0x14
        .equ    PD_C_GEN,       0x15
        .equ    PD_C_QSEL,      0x16
        .equ    PD_C_QSIZE,     0x18
        .equ    PD_C_QENABLE,   0x1c
        .equ    PD_C_QNOTIFY,   0x1e
        .equ    PD_C_QDESC,     0x20
        .equ    PD_C_QAVAIL,    0x28
        .equ    PD_C_QUSED,     0x30
        .equ    PD_F_RO,        1 << 5
        .equ    PD_QSIZE,       8
        .equ    PD_AVAIL,       128
        .equ    PD_USED,        192
        .equ    PD_REQ,         320
        .equ    PD_RESP,        384
        .equ    PD_SHIFT,       12
        .equ    PD_PAGE,        1 << PD_SHIFT
        .equ    PD_SECT_SHIFT,  9
        .equ    PD_PAGE_SECTS,  PD_PAGE >> PD_SECT_SHIFT
        .equ    PD_HEADER,      PD_PAGE
        .equ    PD_ROW,         2 * PD_PAGE
        .equ    PD_CACHE,       3 * PD_PAGE
        .equ    PD_CACHE_BITS,  14
        .equ    PD_PAGES,       1 << PD_CACHE_BITS
        .equ    PD_MEM,         PD_CACHE + PD_PAGES * PD_PAGE

        .macro  PD_ADDR reg, off
        str     w\reg, [x21, #\off]
        lsr     x9, x\reg, #32
        str     w9, [x21, #\off + 4]
        .endm

        .text
        .global ple_disk_open, ple_disk_row, ple_hits, ple_misses

        .type ple_disk_open, %function
ple_disk_open:
        ENTER
        mov     x19, x0
        LDG     x9, pd_length
        cbnz    x9, .Lopen_existing
        cmp     x19, #64
        b.lo    .Lopen_fail
        bl      pd_transport
        cbz     x0, .Lopen_fail
        mov     x20, x0
        mov     x21, x1
        mov     x22, x2
        mov     x23, x3
        mov     w24, w4
        mov     x25, x5
        mov     x28, #0
        bl      pci_enable
        mov     x0, x20
        bl      pci_bdf
        bl      smmu_bypass

        mov     x0, x21
        bl      pd_reset
        cbnz    x0, .Lopen_fail
        mov     w9, #1
        strb    w9, [x21, #PD_C_STATUS]
        mov     w9, #3
        strb    w9, [x21, #PD_C_STATUS]
        str     wzr, [x21, #PD_C_DFSEL]
        ldr     w9, [x21, #PD_C_DF]
        tst     w9, #PD_F_RO
        b.eq    .Lopen_reset
        mov     w10, #1
        str     w10, [x21, #PD_C_DFSEL]
        ldr     w9, [x21, #PD_C_DF]
        tbz     w9, #0, .Lopen_reset
        str     wzr, [x21, #PD_C_GFSEL]
        mov     w9, #PD_F_RO
        str     w9, [x21, #PD_C_GF]
        str     w10, [x21, #PD_C_GFSEL]
        str     w10, [x21, #PD_C_GF]
        mov     w9, #11
        strb    w9, [x21, #PD_C_STATUS]
        ldrb    w10, [x21, #PD_C_STATUS]
        cmp     w10, w9
        b.ne    .Lopen_reset

        mrs     x11, cntvct_el0
        mrs     x12, cntfrq_el0
.Lcapacity:
        ldrb    w9, [x21, #PD_C_GEN]
        ldr     w26, [x25]
        ldr     w10, [x25, #4]
        orr     x26, x26, x10, lsl #32
        ldrb    w10, [x21, #PD_C_GEN]
        cmp     w9, w10
        b.eq    .Lcapacity_check
        mrs     x13, cntvct_el0
        sub     x13, x13, x11
        cmp     x13, x12
        b.lo    .Lcapacity
        b       .Lopen_reset
.Lcapacity_check:
        sub     x9, x19, #1
        lsr     x9, x9, #PD_SECT_SHIFT
        add     x9, x9, #1
        cmp     x26, x9
        b.ne    .Lopen_reset

        strh    wzr, [x21, #PD_C_QSEL]
        ldrh    w9, [x21, #PD_C_QSIZE]
        cmp     w9, #PD_QSIZE
        b.lo    .Lopen_reset
        ldrh    w9, [x21, #PD_C_QNOTIFY]
        umull   x9, w9, w24
        sub     x10, x23, #2
        cmp     x9, x10
        b.hi    .Lopen_reset
        add     x22, x22, x9
        tbnz    x22, #0, .Lopen_reset

        ldr     x0, =PD_MEM
        bl      plat_alloc
        cbz     x0, .Lopen_reset
        mov     x28, x0
        add     x9, x28, #PD_REQ
        str     x9, [x28]
        mov     w9, #16
        str     w9, [x28, #8]
        mov     w9, #0x10001
        str     w9, [x28, #12]
        movz    w9, #3
        movk    w9, #2, lsl #16
        str     w9, [x28, #28]
        add     x9, x28, #PD_RESP
        str     x9, [x28, #32]
        mov     w9, #1
        str     w9, [x28, #40]
        mov     w9, #2
        str     w9, [x28, #44]
        mov     w9, #1
        strh    w9, [x28, #PD_AVAIL]

        mov     w9, #PD_QSIZE
        strh    w9, [x21, #PD_C_QSIZE]
        PD_ADDR 28, PD_C_QDESC
        add     x10, x28, #PD_AVAIL
        PD_ADDR 10, PD_C_QAVAIL
        add     x10, x28, #PD_USED
        PD_ADDR 10, PD_C_QUSED
        dmb     oshst
        mov     w9, #1
        strh    w9, [x21, #PD_C_QENABLE]
        mov     w9, #15
        strb    w9, [x21, #PD_C_STATUS]

        STG     x21, pd_common
        STG     x22, pd_notify
        STG     x26, pd_sectors
        STG     x28, pd_dma
        mov     x0, #0
        add     x1, x28, #PD_HEADER
        bl      pd_read
        cbnz    x0, .Lopen_reset
        add     x0, x28, #PD_HEADER
        ldr     w9, [x0]
        movz    w10, #0x4747
        movk    w10, #0x4655, lsl #16
        cmp     w9, w10
        b.ne    .Lopen_reset
        STG     x19, pd_length
        b       .Lopen_return

.Lopen_existing:
        cmp     x19, x9
        b.ne    .Lopen_fail
        LDG     x0, pd_dma
        add     x0, x0, #PD_HEADER
        b       .Lopen_return

.Lopen_reset:
        mov     x0, x21
        bl      pd_reset
        cbnz    x0, .Lopen_fail
        cbz     x28, .Lopen_fail
        mov     x0, x28
        ldr     x1, =PD_MEM
        bl      plat_free
.Lopen_fail:
        mov     x0, #0
.Lopen_return:
        LEAVE
        .size ple_disk_open, . - ple_disk_open

        .type pd_transport, %function
pd_transport:
        ENTER
        mov     w0, #0x1af4
        ADRL    x1, pd_ids
        bl      pci_find
        cbz     x0, .Ltransport_fail
        mov     x19, x0
        ldrh    w9, [x19, #6]
        tbz     w9, #4, .Ltransport_fail
        ldrb    w20, [x19, #0x34]
        mov     x21, #0
        mov     x22, #0
        mov     x25, #0
        mov     w28, #48
.Lcap:
        and     w20, w20, #0xfc
        cmp     w20, #0x40
        b.lo    .Ltransport_fail
        add     x26, x19, x20
        ldrb    w9, [x26]
        cmp     w9, #9
        b.ne    .Lcap_next
        ldrb    w27, [x26, #3]
        cmp     w27, #1
        b.eq    .Lcap_size
        cmp     w27, #2
        b.eq    .Lcap_size
        cmp     w27, #4
        b.ne    .Lcap_next
.Lcap_size:
        ldrb    w9, [x26, #2]
        mov     w10, #16
        cmp     w27, #2
        mov     w11, #20
        csel    w10, w11, w10, eq
        cmp     w9, w10
        b.lo    .Lcap_next
        add     w9, w20, w9
        cmp     w9, #256
        b.hi    .Lcap_next
        ldrb    w1, [x26, #4]
        cmp     w1, #5
        b.hi    .Lcap_next
        mov     x0, x19
        bl      pci_bar
        cbz     x0, .Lcap_next
        ldr     w9, [x26, #8]
        ldr     w10, [x26, #12]
        adds    x0, x0, x9
        b.cs    .Lcap_next
        adds    x9, x0, x10
        b.cs    .Lcap_next
        cmp     w27, #2
        b.eq    .Lcap_notify
        tst     x0, #3
        b.ne    .Lcap_next
        cmp     w27, #1
        b.eq    .Lcap_common
        cmp     w10, #8
        b.lo    .Lcap_next
        cmp     x25, #0
        csel    x25, x0, x25, eq
        b       .Lcap_found
.Lcap_notify:
        cmp     w10, #2
        b.lo    .Lcap_next
        cbnz    x22, .Lcap_found
        mov     x22, x0
        mov     x23, x10
        ldr     w24, [x26, #16]
        b       .Lcap_found
.Lcap_common:
        cmp     w10, #56
        b.lo    .Lcap_next
        cmp     x21, #0
        csel    x21, x0, x21, eq
.Lcap_found:
        cbz     x21, .Lcap_next
        cbz     x22, .Lcap_next
        cbz     x25, .Lcap_next
        mov     x0, x19
        mov     x1, x21
        mov     x2, x22
        mov     x3, x23
        mov     w4, w24
        mov     x5, x25
        LEAVE
.Lcap_next:
        ldrb    w20, [x26, #1]
        subs    w28, w28, #1
        b.ne    .Lcap
.Ltransport_fail:
        mov     x0, #0
        LEAVE
        .size pd_transport, . - pd_transport

        .type pd_reset, %function
pd_reset:
        strb    wzr, [x0, #PD_C_STATUS]
        mrs     x9, cntvct_el0
        mrs     x10, cntfrq_el0
1:      ldrb    w11, [x0, #PD_C_STATUS]
        cbz     w11, 2f
        mrs     x11, cntvct_el0
        sub     x11, x11, x9
        cmp     x11, x10
        b.lo    1b
        mov     x0, #1
        ret
2:      mov     x0, #0
        ret
        .size pd_reset, . - pd_reset

        .type pd_read, %function
pd_read:
        LDG     x9, pd_common
        ldrb    w9, [x9, #PD_C_STATUS]
        cmp     w9, #15
        b.ne    .Lread_fail
        LDG     x9, pd_sectors
        sub     x9, x9, x0
        mov     x10, #PD_PAGE_SECTS
        cmp     x9, x10
        csel    x9, x9, x10, lo
        lsl     w8, w9, #PD_SECT_SHIFT
        LDG     x9, pd_dma
        str     x0, [x9, #PD_REQ + 8]
        str     x1, [x9, #16]
        str     w8, [x9, #24]
        mov     w10, #0xff
        strb    w10, [x9, #PD_RESP]
        add     x10, x9, #PD_AVAIL
        ldrh    w11, [x10, #2]
        and     w12, w11, #PD_QSIZE - 1
        add     x13, x10, #4
        strh    wzr, [x13, x12, lsl #1]
        add     w12, w11, #1
        uxth    w12, w12
        LDG     x13, pd_notify
        dmb     oshst
        strh    w12, [x10, #2]
        dmb     oshst
        strh    wzr, [x13]
        add     x10, x9, #PD_USED
        mrs     x14, cntvct_el0
        mrs     x15, cntfrq_el0
        add     x15, x15, x15, lsl #2
.Lread_wait:
        ldrh    w13, [x10, #2]
        cmp     w13, w12
        b.eq    .Lread_done
        cmp     w13, w11
        b.ne    .Lread_fail
        mrs     x13, cntvct_el0
        sub     x13, x13, x14
        cmp     x13, x15
        b.lo    .Lread_wait
        b       .Lread_fail
.Lread_done:
        dmb     oshld
        and     w11, w11, #PD_QSIZE - 1
        add     x10, x10, x11, lsl #3
        ldp     w11, w12, [x10, #4]
        cbnz    w11, .Lread_fail
        add     w8, w8, #1
        cmp     w12, w8
        b.ne    .Lread_fail
        ldrb    w9, [x9, #PD_RESP]
        cbnz    w9, .Lread_fail
        mov     x0, #0
        ret
.Lread_fail:
        mov     x0, #1
        ret
        .size pd_read, . - pd_read

        .type pd_page, %function
pd_page:
        eor     x9, x0, x0, lsr #PD_CACHE_BITS
        and     x9, x9, #PD_PAGES - 1
        ADRL    x10, pd_tags
        add     x10, x10, x9, lsl #3
        ldr     x11, [x10]
        add     x12, x0, #1
        LDG     x13, pd_dma
        add     x13, x13, #PD_CACHE
        add     x13, x13, x9, lsl #PD_SHIFT
        cmp     x11, x12
        b.ne    .Lpage_miss
        ADRL    x9, ple_hits
        ldr     x10, [x9]
        add     x10, x10, #1
        str     x10, [x9]
        mov     x0, x13
        ret
.Lpage_miss:
        stp     x29, x30, [sp, #-48]!
        mov     x29, sp
        stp     x10, x12, [sp, #16]
        str     x13, [sp, #32]
        ADRL    x9, ple_misses
        ldr     x11, [x9]
        add     x11, x11, #1
        str     x11, [x9]
        lsl     x0, x0, #PD_SHIFT - PD_SECT_SHIFT
        mov     x1, x13
        bl      pd_read
        cbnz    x0, .Lpage_fail
        ldp     x10, x12, [sp, #16]
        str     x12, [x10]
        ldr     x0, [sp, #32]
        ldp     x29, x30, [sp], #48
        ret
.Lpage_fail:
        mov     x0, #0
        ldp     x29, x30, [sp], #48
        ret
        .size pd_page, . - pd_page

        .type ple_disk_row, %function
ple_disk_row:
        cbz     x1, .Lrow_range
        cmp     x1, #PD_PAGE
        b.hi    .Lrow_range
        LDG     x9, pd_length
        subs    x9, x9, x0
        b.lo    .Lrow_range
        cmp     x9, x1
        b.lo    .Lrow_range
        stp     x29, x30, [sp, #-48]!
        mov     x29, sp
        stp     x19, x20, [sp, #16]
        stp     x21, x22, [sp, #32]
        mov     x19, x0
        mov     x20, x1
        lsr     x0, x0, #PD_SHIFT
        bl      pd_page
        cbz     x0, .Lrow_io
        and     x9, x19, #PD_PAGE - 1
        mov     x21, #PD_PAGE
        sub     x21, x21, x9
        add     x0, x0, x9
        cmp     x20, x21
        b.ls    .Lrow_return
        mov     x1, x0
        LDG     x22, pd_dma
        add     x22, x22, #PD_ROW
        mov     x0, x22
        mov     x2, x21
        bl      k_memcpy
        lsr     x0, x19, #PD_SHIFT
        add     x0, x0, #1
        bl      pd_page
        cbz     x0, .Lrow_io
        mov     x1, x0
        add     x0, x22, x21
        sub     x2, x20, x21
        bl      k_memcpy
        mov     x0, x22
.Lrow_return:
        ldp     x19, x20, [sp, #16]
        ldp     x21, x22, [sp, #32]
        ldp     x29, x30, [sp], #48
        ret
.Lrow_range:
        ADRL    x0, pd_range_error
        b       plat_fatal
.Lrow_io:
        ADRL    x0, pd_io_error
        b       plat_fatal
        .size ple_disk_row, . - ple_disk_row
        .ltorg

        .section .rodata
        .balign 2
pd_ids:         .short 0x1042, 0
pd_range_error: .asciz "PLE disk row outside shard or larger than 4096 bytes"
pd_io_error:    .asciz "PLE virtio-blk read failed"

        .bss
        .balign 8
ple_hits:       .skip 8
ple_misses:     .skip 8
pd_length:      .skip 8
pd_sectors:     .skip 8
pd_dma:         .skip 8
pd_common:      .skip 8
pd_notify:      .skip 8
pd_tags:        .skip PD_PAGES * 8
