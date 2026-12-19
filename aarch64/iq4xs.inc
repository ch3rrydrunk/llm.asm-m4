        .balign 16
iq4_codes:
        .byte -127,-104,-83,-65,-49,-35,-22,-10,1,13,25,38,53,69,89,113
        .global gg_d_iq4xs
gg_d_iq4xs:
        ldr h0, [x0]
        fcvt s0, h0
        ldrh w2, [x0, #2]
        ldr w3, [x0, #4]
        add x0, x0, #8
        adr x4, iq4_codes
        ldr q1, [x4]
        movi v2.16b, #15
        mov w5, #8
1:
        and w6, w3, #15
        bfi w6, w2, #4, #2
        sub w6, w6, #32
        scvtf s3, w6
        fmul s3, s3, s0
        lsr w3, w3, #4
        lsr w2, w2, #2
        ldr q4, [x0], #16
        and v5.16b, v4.16b, v2.16b
        ushr v4.16b, v4.16b, #4
        tbl v5.16b, {v1.16b}, v5.16b
        tbl v4.16b, {v1.16b}, v4.16b
        .irp r,5,4
        sshll v6.8h, v\r\().8b, #0
        sshll2 v7.8h, v\r\().16b, #0
        sshll v16.4s, v6.4h, #0
        sshll2 v17.4s, v6.8h, #0
        sshll v18.4s, v7.4h, #0
        sshll2 v19.4s, v7.8h, #0
        scvtf v16.4s, v16.4s
        scvtf v17.4s, v17.4s
        scvtf v18.4s, v18.4s
        scvtf v19.4s, v19.4s
        fmul v16.4s, v16.4s, v3.s[0]
        fmul v17.4s, v17.4s, v3.s[0]
        fmul v18.4s, v18.4s, v3.s[0]
        fmul v19.4s, v19.4s, v3.s[0]
        st1 {v16.4s-v19.4s}, [x1], #64
        .endr
        subs w5, w5, #1
        b.ne 1b
        ret
