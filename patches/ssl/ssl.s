@ BadgeCade's SSL patch: the 3DS's ssl module (0004013000002F02, v9) accepts any server certificate.
@ Copyright (C) 2026 BadgeCade (neotechspurts). GPL-3.0-or-later, see LICENSE.
@
@ BadgeCade's servers can't have a certificate from Nintendo, so without this every sign-in ends in 022-5540.
@ It takes the check away for EVERY server the 3DS talks to, not only ours: anyone in between can then read or change
@ that traffic.
@
@ The spot in the module and the option that turns the check off were found by SciresM (3DS-SSL-Patch, GPL-3.0; the
@ copy in Pretendo's Nimbus is TraceEntertains's). The code here is our own.
@
@ Where a connection is set up, Nintendo's code adds 0x1B to its options (r5), keeps them at [r7, #0x28] with
@ r7 = r4 + 0x100, and copies up to r2 = 0x100 bytes of the server's name (r6, if there is one) to r4 + 0x20.
@ This does the same with one option more, 0x200. Making 0x100 first and using it three times leaves room for that in
@ the same 24 bytes.
    .syntax unified
    .cpu mpcore
    .thumb
    .text

    .equ AT, 0x6C56            @ from the start of the module's code
    .equ NO_NAME, 0x6C72 - AT  @ where Nintendo's code goes on without a server name

start:
    movs r2, #1
    lsls r2, r2, #8            @ 0x100
    adds r7, r4, r2
    lsls r0, r2, #1            @ 0x200: don't check the certificate
    adds r0, #0x1B             @ Nintendo's own options
    orrs r5, r0
    str  r5, [r7, #0x28]
    cmp  r6, #0
    beq  start + NO_NAME
    mov  r0, r4
    adds r0, #0x20
    mov  r1, r6                @ and on into Nintendo's copy at 0x6C6E
end:
    .if (end - start) != 24
    .error "the SSL patch must be exactly 24 bytes"
    .endif
