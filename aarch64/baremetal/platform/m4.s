        .arch armv8.2-a
        .include "bm.inc"
        .equ LOCATE_HANDLE, 176
        .equ HANDLE_PROTOCOL, 152
        .equ ALLOCATE_PAGES, 40
        .equ BOOT_SERVICES, 96
        .equ PLE_BASE, 0x80000000
        .text
        .global m4_setup, m4_disk_read, m4_disk
m4_setup:
        ENTER 400
        mov x19, x0
        mov x20, #32
        str x20, [sp, #96]
        add x1, sp, #96
        add x2, sp, #104
        ldr x9, [x19, #32]
        blr x9
        cbnz x0, .Lfail
        ldr x9, [sp, #96]
        cmp x9, #32
        b.ne .Lfail
        ldp x21, x22, [sp, #104]
        ldp x23, x24, [sp, #120]
        cmp x23, #2
        b.hi .Lfail
        cmp x24, #31
        b.hi .Lfail
        ubfx x9, x24, #4, #1
        STG x9, g_metal_moe
        ubfx x9, x24, #3, #1
        STG x9, g_metal_head
        ubfx x9, x24, #2, #1
        STG x9, g_share_prefix
        ubfx x10, x24, #1, #1
        cmp x9, x10
        b.hi .Lfail
        STG x10, g_reuse_prefix
        and x24, x24, #1
        STG x23, g_mtp_depth
        cbz x21, .Lfail
        lsr x9, x21, #36
        cbnz x9, .Lfail
        LDG x19, g_efi_systab
        ldr x19, [x19, #BOOT_SERVICES]
        LDG x9, g_metal_head
        LDG x10, g_metal_moe
        orr x9, x9, x10
        cbz x9, .Lple
        mov x0, #2
        mov x1, #2
        mov x2, #2048
        mov x9, #0x70000000
        str x9, [sp, #120]
        add x3, sp, #120
        ldr x9, [x19, #ALLOCATE_PAGES]
        blr x9
        cbnz x0, .Lfail
        mov x9, #0x70000000
        ldar w10, [x9]
        ldr w11, =0x34475055
        cmp w10, w11
        b.ne .Lfail
.Lple:
        cbz x22, .Lfail
        lsr x9, x22, #34
        cbnz x9, .Lfail
        cbz x24, .Lmapped
        STG x22, g_ple_disk_size
        b .Lfind
.Lmapped:
        mov x0, #2
        mov x1, #2
        add x2, x22, #4095
        lsr x2, x2, #12
        mov x9, #PLE_BASE
        str x9, [sp, #120]
        add x3, sp, #120
        ldr x9, [x19, #ALLOCATE_PAGES]
        blr x9
        cbnz x0, .Lfail
        mov x1, #PLE_BASE
        ldr w9, [x1]
        ldr w10, =0x46554747
        cmp w9, w10
        b.ne .Lfail
        mov x2, x22
        ADRL x0, ple_name
        bl la_add_file
.Lfind:
        mov x9, #256
        str x9, [sp, #128]
        mov x0, #2
        ADRL x1, block_guid
        mov x2, #0
        add x3, sp, #128
        add x4, sp, #144
        ldr x9, [x19, #LOCATE_HANDLE]
        blr x9
        cbnz x0, .Lfail
        ldr x23, [sp, #128]
        add x24, sp, #144
.Lnext:
        subs x23, x23, #8
        b.lo .Lfail
        ldr x25, [x24, x23]
        mov x0, x25
        ADRL x1, block_guid
        add x2, sp, #136
        ldr x9, [x19, #HANDLE_PROTOCOL]
        blr x9
        cbnz x0, .Lnext
        ldr x9, [sp, #136]
        ldr x9, [x9, #8]
        ldrb w10, [x9, #6]
        cbnz w10, .Lnext
        ldr w10, [x9, #12]
        cmp w10, #512
        b.ne .Lnext
        ldr x10, [x9, #24]
        sub x11, x21, #1
        cmp x10, x11, lsr #9
        b.ne .Lnext
        ldr w26, [x9]
        mov x0, x25
        ADRL x1, disk_guid
        add x2, sp, #136
        ldr x9, [x19, #HANDLE_PROTOCOL]
        blr x9
        cbnz x0, .Lnext
        ldr x9, [sp, #136]
        STG x9, m4_disk
        STG w26, m4_media
        STG x21, m4_bytes
        mov x0, x21
        LEAVE 400
.Lfail:
        ADRL x0, m4_error
        bl efi_puts
        mov x0, #0
        LEAVE 400

m4_disk_read:
        LDG x9, m4_bytes
        subs x9, x9, x0
        b.lo .Lrange
        cmp x9, x1
        b.lo .Lrange
        mov x4, x2
        mov x3, x1
        mov x2, x0
        LDG w1, m4_media
        LDG x0, m4_disk
        ldr x9, [x0, #8]
        br x9
.Lrange:
        mov x0, #-1
        ret

        .section .rodata
        .balign 8
block_guid:
        .word 0x964e5b21
        .short 0x6459, 0x11d2
        .byte 0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b
disk_guid:
        .word 0xce345171
        .short 0xba0b, 0x11d2
        .byte 0x8e,0x4f,0x00,0xa0,0xc9,0x69,0x72,0x3b
ple_name: .asciz "PLE.GGUF"
m4_error: .asciz "\nM4: check disk descriptor, NVMe, PLE window and Metal mailbox\n"
        .bss
        .balign 8
m4_disk: .skip 8
m4_bytes: .skip 8
        .global g_mtp_depth, g_ple_disk_size
g_mtp_depth: .skip 8
g_ple_disk_size: .skip 8
        .global g_reuse_prefix
g_reuse_prefix: .skip 8
        .global g_share_prefix
g_share_prefix: .skip 8
        .global g_metal_head, g_metal_moe, g_moe_calls, g_moe_checks, g_moe_pairs
g_metal_head: .skip 8
g_metal_moe: .skip 8
g_moe_calls: .skip 8
g_moe_checks: .skip 8
g_moe_pairs: .skip 8
m4_media: .skip 4
