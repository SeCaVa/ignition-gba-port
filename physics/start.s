.section .boot,"ax"
.arm
.global _start
_start:
    b boot
    .space 188
boot:
    ldr sp, =0x03007f00
    @ Same wait states as start_clock. Without them and with single stores
    @ the copy and the clear kept the screen blank for nine refreshes.
    ldr r0, =0x04000204
    ldr r1, =0x4317
    strh r1, [r0]
    ldr r0, =_code
    ldr r1, =_fast
    ldr r2, =_endfast-32
code:
    cmp r1, r2
    ldmlsia r0!, {r3-r10}
    stmlsia r1!, {r3-r10}
    bls code
    add r2, r2, #32
codetail:
    cmp r1, r2
    ldrlo r3, [r0], #4
    strlo r3, [r1], #4
    blo codetail
    ldr r0, =_load
    ldr r1, =_data
    ldr r2, =_enddata
copy:
    cmp r1, r2
    ldrlo r3, [r0], #4
    strlo r3, [r1], #4
    blo copy
    ldr r1, =_bss
    ldr r2, =_endbss-32
    mov r3, #0
    mov r4, #0
    mov r5, #0
    mov r6, #0
    mov r7, #0
    mov r8, #0
    mov r9, #0
    mov r10, #0
clear:
    cmp r1, r2
    stmlsia r1!, {r3-r10}
    bls clear
    add r2, r2, #32
zero:
    cmp r1, r2
    strlo r3, [r1], #4
    blo zero
    ldr r0, =main
    bx r0
    b .
