.syntax unified
.arm
.section .text.raster,"ax"
.align 2

@ r2 = U in 8.24, r3 = V in 16.16. Form the offset into a 256x256
@ texture without losing precision as the scan progresses.
.macro sample dst
    and     \dst, r3, #0xff0000
    orr     \dst, \dst, r2, lsr #16
    ldrb    \dst, [r6, \dst, lsr #8]
    add     r2, r2, r4
    add     r3, r3, r5
.endm

@ Blend one pixel when only one byte of a VRAM halfword belongs to us.
@ r9 contains the existing colour. sp: 1 keyed, else SHD table.
.macro blend_edge
    cmp     sp, #1
    orrhi   r8, r9, r8, lsl #8
    ldrbhi  r8, [sp, r8]
    cmpeq   r8, #0
    moveq   r8, r9
.endm

.macro opaque_pair
    sample  r8
    sample  r9
    orr     r8, r8, r9, lsl #8
    strh    r8, [r0], #2
.endm
.macro keyed_pair
    sample  r8
    sample  r9
    ldrh    lr, [r0]
    cmp     r8, #0
    andeq   r8, lr, #255
    cmp     r9, #0
    moveq   r9, lr, lsr #8
    orr     r8, r8, r9, lsl #8
    strh    r8, [r0], #2
.endm
@ Sample one wave texel per pair on the distant layer, keeping each
@ seabed colour and both lookups in the original shading table.
.macro shade_pair distant
    .if \distant
    and     r8, r3, #0xff0000
    orr     r8, r8, r2, lsr #16
    ldrb    r8, [r6, r8, lsr #8]
    add     r2, r2, r4, lsl #1
    add     r3, r3, r5, lsl #1
    mov     r9, r8, lsl #8
    .else
    sample  r8
    sample  r9
    mov     r9, r9, lsl #8
    .endif
    ldrh    lr, [r0]
    orr     r9, r9, lr, lsr #8
    and     lr, lr, #255
    orr     r8, lr, r8, lsl #8
    ldrb    r8, [sp,r8]
    ldrb    r9, [sp,r9]
    orr     r8, r8, r9, lsl #8
    strh    r8, [r0], #2
.endm
.macro water_pair
    shade_pair 1
.endm
.macro shaded_pair
    shade_pair 0
.endm

@ Two pairs per branch. Enter on the second pair for spans of length
@ two modulo four. r8 holds the byte count from the bounds check.
@ Odd pixels at the edges are still handled separately.
.macro span_pair_loop emit
    tst     r8, #2
    bne     2f
1:
    \emit
2:
    \emit
    cmp     r0, r10
    blo     1b
.endm

@ The scanline state stays in the banked FIQ registers, so no row has to
@ reload it: r8/r9 left and right edge, r10/r11 U and V at x=0, r12/r13
@ edge steps and r14 the U step. The V step is the shared r7. r4-r6 hold
@ du, dv and the texture. In System mode r11 is the row and r12 the
@ extent (columns<<8 | lines left). Interrupts use their own stack, so sp
@ holds the row pitch or the blend table while painting.
.equ FIQ_REGS, 0x11
.equ SYS_REGS, 0x1f
.macro next_line
    add     r8, r8, r12
    add     r9, r9, r13
    add     r10, r10, r14
    add     r11, r11, r7
.endm
@ r0/r1 = span, r2/r3 = first texel. Leave the edges on the next line.
.macro span_setup clipped, empty, next
    msr     cpsr_c, #FIQ_REGS
    .if \clipped
    movs    r0, r8, asr #12
    movmi   r0, #0
    .else
    mov     r0, r8, asr #12
    .endif
    mov     r1, r9, asr #12
    cmp     r0, r1
    bge     \empty
    mla     r2, r4, r0, r10
    mla     r3, r5, r0, r11
    next_line
    msr     cpsr_c, #SYS_REGS
    .if \clipped
    cmp     r1, r12, lsr #8
    movgt   r1, r12, lsr #8
    cmp     r0, r1
    bge     \next
    .endif
    add     r1, r11, r1
    add     r0, r11, r0
    tst     r0, #1
.endm

@ Ordinary road and scenery need no colour key or SHD lookup. A single
@ edge texel needs only the neighbouring byte. VRAM writes are always
@ halfword aligned. Triangles inside the viewport skip both clamps.
.macro solid clipped
.Lsolid_row\@:
    span_setup \clipped, .Lsolid_empty\@, .Lsolid_next\@
    beq     .Lsolid_pairs\@
    ldrb    lr, [r0,#-1]!
    sample  r8
    orr     lr, lr, r8, lsl #8
    strh    lr, [r0], #2
.Lsolid_pairs\@:
    bic     r10, r1, #1
    subs    r8, r0, r10
    bhs     .Lsolid_tail\@
    @ Enter the last 1..4 pairs of the unrolled opaque block.
    @ ARM reads PC two instructions ahead, i.e. at .Lpaint.
    and     r8, r8, #6
    add     r8, r8, r8, lsl #1
    add     pc, pc, r8, lsl #3
    nop
.Lpaint\@:
    opaque_pair
.Lpair_end\@:
    .if (.Lpair_end\@ - .Lpaint\@) != 48
    .error "Adjust the opaque dispatch stride"
    .endif
    opaque_pair
    opaque_pair
    opaque_pair
    cmp     r0, r10
    blo     .Lpaint\@
.Lsolid_tail\@:
    cmp     r0, r1
    bhs     .Lsolid_next\@
    ldrb    lr, [r0,#1]
    and     r8, r3, #0xff0000
    orr     r8, r8, r2, lsr #16
    ldrb    r8, [r6, r8, lsr #8]
    orr     r8, r8, lr, lsl #8
    strh    r8, [r0]
.Lsolid_next\@:
    add     r11, r11, sp
    sub     r12, r12, #1
    tst     r12, #255
    bne     .Lsolid_row\@
    b       .Lpainted
.Lsolid_empty\@:
    next_line
    msr     cpsr_c, #SYS_REGS
    b       .Lsolid_next\@
.endm

.Linside:
    solid 0
.Lclipped:
    solid 1
.Lblended:
    span_setup 1, .Lblend_empty, .Lblend_next
    beq     .Lpairs
    ldrh    lr, [r0,#-1]!
    sample  r8
    mov     r9, lr, lsr #8
    blend_edge
    and     lr, lr, #255
    orr     lr, lr, r8, lsl #8
    strh    lr, [r0], #2
.Lpairs:
    bic     r10, r1, #1
    subs    r8, r10, r0
    ble     .Ltail
    cmp     sp, #1
    bhi     .Lshaded
    span_pair_loop keyed_pair
    b       .Ltail
.Lshaded:
    ldr     r9, .Lpitch
    tst     r9, #256
    bne     .Lwater
    span_pair_loop shaded_pair
    b       .Ltail
.Lwater:
    span_pair_loop water_pair
.Ltail:
    tst     r1, #1
    beq     .Lblend_next
    ldrh    lr, [r0]
    and     r8, r3, #0xff0000
    orr     r8, r8, r2, lsr #16
    ldrb    r8, [r6, r8, lsr #8]
    and     r9, lr, #255
    blend_edge
    and     lr, lr, #0xff00
    orr     lr, lr, r8
    strh    lr, [r0]
.Lblend_next:
    ldr     r8, .Lpitch
    add     r11, r11, r8
    sub     r12, r12, #1
    tst     r12, #255
    bne     .Lblended
.Lpainted:
    ldr     sp, .Lframe
    ldr     pc, [sp]
.Lblend_empty:
    next_line
    msr     cpsr_c, #SYS_REGS
    b       .Lblend_next
@ Written before each strip: the caller's stack and the bytes per row,
@ which double on the distant layer.
.Lframe:
    .word   0
.Lpitch:
    .word   240

@ Fill r2 rows of 120 pixels at the 240-byte pitch. Three STMs beat a
@ fixed-source DMA per row. r0 = first row, r1 = fill.
.global clear_rows
.type clear_rows,%function
clear_rows:
    push    {r4-r9,lr}
    mov     r12, r0
    mov     lr, r2
    mov     r0, r1
    mov     r2, r1
    mov     r3, r1
    mov     r4, r1
    mov     r5, r1
    mov     r6, r1
    mov     r7, r1
    mov     r8, r1
    mov     r9, r1
1:
    stmia   r12!, {r0-r9}
    stmia   r12!, {r0-r9}
    stmia   r12!, {r0-r9}
    add     r12, r12, #120
    subs    lr, lr, #1
    bne     1b
    pop     {r4-r9,lr}
    bx      lr
.size clear_rows,.-clear_rows

@ Paint a prepared strip with a blend table (r0), always on every row.
.global draw_strip
.type draw_strip,%function
draw_strip:
    push    {r4-r11,lr}
    adr     lr, .Lstrip_done
    push    {lr}
    mov     r1, #240
    str     r1, .Lpitch
    msr     cpsr_c, #FIQ_REGS
    ldmia   r0!, {r8-r14}
    msr     cpsr_c, #SYS_REGS
    ldmia   r0!, {r4-r8,r11,r12}
    str     sp, .Lframe
    mov     sp, r8
    b       .Lblended
.Lstrip_done:
    add     sp, sp, #4
    pop     {r4-r11,lr}
    @ Thumb callers in ROM need bx on return.
    bx      lr
.size draw_strip,.-draw_strip

@ Frame of draw_faces. The words from FACE to TURN form struct posed and
@ the ones from STRIP form struct strip, both read by the C helpers.
.equ FACE, 4            @ the 20-byte record
.equ PLACE, 24          @ projected corners, x low and y high
.equ RECIP, 36          @ signed reciprocal of the determinant
.equ TURN, 40           @ and its binary scale
.equ PLANE, 44          @ uy, top y, slope, top u, top v, vy, long x
.equ STRIP, 72
.equ STRIP_DU, 100
.equ STRIP_BLEND, 116
.equ STRIP_CLIPS, 128
.equ ORDER, 144         @ top, middle and bottom corner, flags
.equ FLAGS, 156
.equ INPUTS, 160
.equ LINK, 164
.equ NUMBER, 168
.equ FRAME, 172

@ struct painter in view.c.
.equ PAGES, 16
.equ CLOSE, 28
.equ SHADE, 40
.equ ROWS, 44
.equ COLUMNS, 48
.equ BACK, 52
.equ CAMERA, 56
.equ ACTORS, 60

@ Bits 0-3 say that some corner lies beyond the left, right, top or
@ bottom limit. A clean triangle needs neither trimming nor clamps.
.equ COVERS, 16         @ Opaque face over the player's car.
.equ EXPOSED, 32        @ Bit 15 of the corners marks an open seam.
.equ DISTANT, 64
.equ CLIPS, 128
.equ BLEND, 256
.equ RIGHT, 512         @ The short edges are on the right.
.equ WIDE, 1024         @ Coastline: one-pixel overlap at every corner.
.equ SPARSE, 2048       @ Far layer: four times the seam padding.

@ dst = round(2^20 / n), split like inverse() in view.c.
.macro inverse dst, n
    cmp     \n, #17
    ldrhs   \dst, .Llarge_inv
    ldrlo   \dst, .Lsmall_inv
    addhs   \dst, \dst, \n, lsl #1
    ldrhhs  \dst, [\dst]
    ldrlo   \dst, [\dst, \n, lsl #2]
.endm

@ Direct-mapped lookup. st = flags below the 14-bit index, or a miss.
.macro corner word, shift, st, xy, miss
    mov     lr, \word, lsl #\shift    @ Drop the exposed-edge bit.
    mov     lr, lr, lsr #17
    and     \st, lr, #255
    add     \st, r12, \st, lsl #3
    ldmia   \st, {\st,\xy}
    eor     \st, \st, r11
    cmp     lr, \st, lsr #5
    bne     \miss
.endm
@ Actor vertices were projected with their pose and have no stamp test.
.macro missed st, xy, back
    ldr     \st, [sp,#INPUTS]
    cmp     lr, #12288
    ldrhs   \xy, [\st,#ACTORS]
    addhs   \st, \xy, lr, lsl #3
    ldmiahs \st, {\st,\xy}
    bhs     \back
    push    {r0-r3,r12}
    and     r1, lr, #255
    add     r1, r12, r1, lsl #3
    mov     r0, lr
    ldr     r2, [\st,#CAMERA]
    bl      project_vertex
    eor     \st, r0, r11
    ldr     \xy, [r1,#4]
    pop     {r0-r3,r12}
    b       \back
.endm

@ Draw a bucket: r0 = first link (id+1), r1 = struct painter.
.global draw_faces
.type draw_faces,%function
draw_faces:
    push    {r4-r11,lr}
    sub     sp, sp, #FRAME
    str     r1, [sp,#INPUTS]
    ldr     r2, [r1,#PAGES+4]
    cmp     r2, #0
    mov     r2, #240
    movne   r2, #480
    str     r2, .Lpitch
.Ltriangle:
    ldr     lr, [sp,#INPUTS]
    str     r0, [sp,#NUMBER]
    ldmia   lr, {r10,r11,r12,lr}      @ links, stamp, cache, faces
    add     r10, r10, r0, lsl #1
    add     r0, r0, r0, lsl #2
    ldrh    r10, [r10]
    add     lr, lr, r0, lsl #2
    str     r10, [sp,#LINK]
    ldmia   lr, {r0-r4}
    corner  r0, 17, r5, r6, .Lmiss_a
.Lcorner_b:
    corner  r1, 1, r7, r8, .Lmiss_b
.Lcorner_c:
    corner  r3, 17, r9, r10, .Lmiss_c
.Lcorners:
    @ Skip the face if every corner is beyond the same side.
    and     r11, r5, r7
    and     r11, r11, r9
    tst     r11, #15
    bne     .Lnext
    orr     r12, r5, r7
    orr     r12, r12, r9
    and     r12, r12, #15
    tst     r12, #3
    bne     .Lrange
.Lranged:
    @ All three vertices must clear the car. Keyed surfaces and shade
    @ maps have holes, so their spans cannot safely hide the vehicle.
    tst     r11, #16
    orrne   r12, r12, #COVERS
    cmp     r4, #0x1000000
    bichs   r12, r12, #COVERS
    mov     r5, r6, lsl #16
    rsb     r7, r5, r8, lsl #16
    rsb     r5, r5, r10, lsl #16
    mov     r7, r7, asr #16           @ x1
    mov     r5, r5, asr #16           @ x2
    mov     lr, r6, asr #16
    sub     r9, lr, r8, asr #16       @ -y1
    rsb     lr, lr, r10, asr #16      @ y2
    mul     r11, r7, lr
    mla     r11, r5, r9, r11
    cmp     r11, #0
    bge     .Lback
.Lfront:
    tst     r0, #0x8000
    tsteq   r3, #0x8000
    tsteq   r1, #0x80000000
    bne     .Lexposed
.Lseams:
    stmib   sp, {r0-r4,r6,r8,r10}
    @ The UV plane is antisymmetric in the corners, like the determinant,
    @ so the unsorted ones already give the exact gradients.
    mov     r6, r0, lsr #16
    mov     r8, r1, lsl #16
    mov     r8, r8, lsr #16
    mov     r10, r2, lsl #16
    rsb     r10, r6, r10, lsr #16     @ u1
    rsb     r2, r8, r2, lsr #16       @ v1
    rsb     r3, r6, r3, lsr #16       @ u2
    mov     r4, r4, lsl #16
    rsb     r4, r8, r4, lsr #16       @ v2
    rsb     r5, r5, #0
    mul     r0, r10, lr
    mla     r0, r3, r9, r0            @ u1*y2 - u2*y1
    mul     r1, r2, lr
    mla     r1, r4, r9, r1            @ v1*y2 - v2*y1
    mul     r6, r3, r7
    mla     r6, r10, r5, r6           @ u2*x1 - u1*x2
    mul     r8, r4, r7
    mla     r8, r2, r5, r8            @ v2*x1 - v1*x2
    movs    r10, r11
    rsbmi   r10, r10, #0
    mov     lr, #0
    cmp     r10, #1024
    bhs     .Llarge
    inverse r9, r10
    cmp     r11, #0
    rsblt   r9, r9, #0
    @ The product shifted by 12, with the low byte of U cleared.
    smull   r2, r3, r0, r9
    mov     r2, r2, lsr #12
    orr     r4, r2, r3, lsl #20
    smull   r2, r3, r1, r9
    mov     r4, r4, lsl #8
    mov     r2, r2, lsr #12
    orr     r5, r2, r3, lsl #20
    smull   r2, r3, r6, r9
    mov     r2, r2, lsr #12
    orr     r6, r2, r3, lsl #20
    smull   r2, r3, r8, r9
    mov     r6, r6, lsl #8
    mov     r2, r2, lsr #12
    orr     r7, r2, r3, lsl #20
.Lplane:
    add     r2, sp, #RECIP
    stmia   r2, {r9,lr}
    @ Sort by Y. Equal rows keep the order of the record. Each swap flips
    @ the side of the short edges.
    add     r3, sp, #PLACE
    ldmia   r3, {r0-r2}
    mov     r3, r12
    mov     r8, r0, asr #16
    mov     r9, r1, asr #16
    mov     r10, r2, asr #16
    mov     r12, #FACE
    cmp     r8, r9
    bgt     .Lsecond_top
    cmp     r9, r10
    ble     .Lsorted
    eor     r3, r3, #RIGHT
    mov     lr, r1
    mov     r1, r2
    mov     r2, lr
    cmp     r8, r10
    ble     .Lsorted
    b       .Lthird_top
.Lsecond_top:
    eor     r3, r3, #RIGHT
    mov     lr, r0
    mov     r0, r1
    mov     r1, lr
    mov     r12, #FACE+6
    cmp     r8, r10
    ble     .Lsorted
    eor     r3, r3, #RIGHT
    mov     r1, r2
    mov     r2, lr
    cmp     r9, r10
    ble     .Lsorted
.Lthird_top:
    eor     r3, r3, #RIGHT
    mov     lr, r0
    mov     r0, r1
    mov     r1, lr
    mov     r12, #FACE+12
.Lsorted:
    mov     r8, r0, asr #16
    rsb     r9, r8, r2, asr #16
    cmp     r9, #1024
    bge     .Lnext
    add     lr, sp, #ORDER
    stmia   lr, {r0-r3}
    str     r12, [sp]
    add     r12, sp, r12
    ldrh    r10, [r12,#2]
    ldrh    r11, [r12,#4]
    mov     r1, r0, lsl #18
    mov     r1, r1, asr #18
    mov     r2, r2, lsl #18
    rsb     r2, r1, r2, asr #18
    mul     lr, r4, r1
    rsb     r10, lr, r10, lsl #16     @ U at x=0 on the top row
    mul     lr, r5, r1
    rsb     r11, lr, r11, lsl #8
    inverse r12, r9
    smull   r9, r0, r12, r2
    mov     r9, r9, lsr #8
    orr     r9, r9, r0, lsl #24       @ long edge
    mov     lr, r1, lsl #12
    add     lr, lr, #2048
    mov     r12, r7
    add     r1, sp, #PLANE
    stmia   r1, {r6,r8-r12,lr}
    ldr     r0, [sp,#FACE+16]
    ldr     lr, [sp,#INPUTS]
    add     lr, lr, #PAGES
    ldmia   lr, {r1,r2,r9}            @ pages, layer, roof
    tst     r0, #0x3000000
    bne     .Lkeyed
.Lopaque:
    and     r0, r0, #0xff0000
    cmp     r2, #0
    ldr     r6, [r1,r0,lsr #14]
    bne     .Ldistant
.Lnear:
    cmp     r9, #0
    bne     .Lroof
.Lready:
    tst     r3, #EXPOSED+DISTANT
    bne     .Lseam
.Llong:
    str     r3, [sp,#FLAGS]
    @ Two screen-space halves share the long edge and the texture plane.
    add     r3, sp, #ORDER
    ldmia   r3, {r0-r2}
    bl      .Lhalf
    add     r3, sp, #ORDER
    ldmia   r3, {r2,r3,r12}
    mov     r0, r3
    mov     r1, r12
    bl      .Lhalf
.Lnext:
    ldr     r0, [sp,#LINK]
    cmp     r0, #0
    bne     .Ltriangle
    add     sp, sp, #FRAME
    pop     {r4-r11,lr}
    bx      lr

.Lmiss_a:
    missed  r5, r6, .Lcorner_b
.Lmiss_b:
    missed  r7, r8, .Lcorner_c
.Lmiss_c:
    missed  r9, r10, .Lcorners
.macro in_range xy
    mov     r5, \xy, lsl #16
    add     r5, r5, #0x10000000
    cmp     r5, #0x20000000
    bhi     .Lnext
.endm
.Lrange:
    in_range r6
    in_range r8
    in_range r10
    b       .Lranged
@ Only shade maps are visible from behind.
.Lback:
    beq     .Lnext
    cmp     r4, #0x2000000
    blo     .Lnext
    cmp     r4, #0x3000000
    bhs     .Lnext
    orr     r12, r12, #RIGHT
    b       .Lfront
@ Carry the seam mark in the spare sign bits of each X.
.Lexposed:
    orr     r12, r12, #EXPOSED
    tst     r0, #0x8000
    bic     r6, r6, #0x8000
    orrne   r6, r6, #0x8000
    tst     r1, #0x80000000
    bic     r8, r8, #0x8000
    orrne   r8, r8, #0x8000
    tst     r3, #0x8000
    bic     r10, r10, #0x8000
    orrne   r10, r10, #0x8000
    b       .Lseams
@ Normalize the determinant. The scaled reciprocal then leaves each
@ gradient in the high word of its product.
.Llarge:
    mov     r10, r10, lsr #1
    add     lr, lr, #1
    cmp     r10, #1024
    bhs     .Llarge
    inverse r9, r10
    cmp     r11, #0
    rsblt   r9, r9, #0
    rsb     r2, lr, #20
    mov     r10, r9, lsl r2
    smull   r2, r3, r0, r10
    mov     r4, r3, lsl #8
    smull   r2, r5, r1, r10
    smull   r2, r3, r6, r10
    mov     r6, r3, lsl #8
    smull   r2, r7, r8, r10
    b       .Lplane
.Lkeyed:
    tst     r0, #0x2000000
    ldrne   r12, [lr,#SHADE-PAGES]
    moveq   r12, #1
    str     r12, [sp,#STRIP_BLEND]
    orr     r3, r3, #BLEND
    b       .Lopaque
@ At the transition, give opaque backing a one-pixel overlap at the
@ coastline. Farther away only extend exposed terrain seams.
.Ldistant:
    orr     r3, r3, #DISTANT
    cmp     r2, #1
    orreq   r3, r3, #SPARSE
    beq     1f
    tst     r3, #BLEND
    orreq   r3, r3, #WIDE
1:
    tst     r3, #EXPOSED
    bne     .Lnear
    @ Without open seams bit 15 is still the sign of X.
    add     lr, sp, #ORDER
    ldmia   lr, {r0-r2}
    bic     r0, r0, #0x8000
    bic     r1, r1, #0x8000
    bic     r2, r2, #0x8000
    stmia   lr, {r0-r2}
    b       .Lnear
@ Test the face against the rival masks before the costly setup.
.Lroof:
    ldr     r0, [sp,#FACE+16]
    cmp     r0, #0x2000000
    bhs     .Lready
    ldr     lr, [sp,#INPUTS]
    add     lr, lr, #CLOSE
    ldmia   lr, {r0-r2}               @ bottom, top, height limit
    cmp     r8, r0
    bgt     .Lready
    ldr     r12, [sp,#ORDER+8]
    cmp     r1, r12, asr #16
    bge     .Lready
    ldr     r12, [sp,#NUMBER]
    add     r9, r9, r12, lsl #1
    ldrsh   r12, [r9,#-2]
    cmp     r12, r2
    bge     .Lready
    str     r3, [sp,#FLAGS]
    add     r0, sp, #STRIP
    add     r1, sp, #FACE
    ldr     r2, [sp]
    bl      setup_cover
    str     r0, [sp,#STRIP_CLIPS]
    ldr     r3, [sp,#FLAGS]
    cmp     r0, #0
    orrne   r3, r3, #CLIPS
    b       .Lready
.Lseam:
    ldr     r2, [sp,#ORDER+4]
    bl      .Lpad
    ldr     r0, [sp,#PLANE+24]
    tst     r3, #RIGHT
    addeq   r0, r0, r2
    subne   r0, r0, r2
    str     r0, [sp,#PLANE+24]
    b       .Llong
@ Cover a half pixel at exposed terrain seams, but leave the exact
@ shared edge between two ordinary textured triangles untouched.
.Lpad:
    and     r2, r2, #0x8000
    mov     r2, r2, lsr #4
    tst     r3, #SPARSE
    movne   r2, r2, lsl #2
    tst     r3, #WIDE
    movne   r2, #4096
    bx      lr

@ r0/r1 = upper and lower end of the short edge, r2 = opposite corner.
.Lhalf:
    str     lr, [sp]
    ldr     lr, [sp,#INPUTS]
    mov     r8, r0, asr #16
    mov     r9, r1, asr #16
    ldr     r11, [lr,#ROWS]
    bic     r10, r8, r8, asr #31      @ first line
    cmp     r9, r11
    movlt   r11, r9                   @ end
    cmp     r10, r11
    ldrge   pc, [sp]
    sub     r9, r9, r8                @ dy
    mov     r0, r0, lsl #18
    mov     r0, r0, asr #18
    mov     r3, r1, lsl #18
    rsb     r3, r0, r3, asr #18       @ dx
    ldr     r7, [sp,#FLAGS]
    tst     r7, #DISTANT+3
    bne     .Ltrim
.Ltrimmed:
    inverse r12, r9
    smull   r1, r9, r12, r3
    mov     r1, r1, lsr #8
    orr     r1, r1, r9, lsl #24
    sub     r8, r10, r8
    mov     r0, r0, lsl #12
    mla     r0, r1, r8, r0
    add     r0, r0, #2048
    tst     r7, #EXPOSED+DISTANT
    bne     .Lshort_pad
.Lpadded:
    tst     r7, #RIGHT
    mov     r12, r7
    msr     cpsr_c, #FIQ_REGS
    moveq   r8, r0
    movne   r9, r0
    moveq   r12, r1
    movne   r13, r1
    msr     cpsr_c, #SYS_REGS
    add     lr, sp, #PLANE
    ldmia   lr, {r0-r3,r7-r9}
    sub     r1, r10, r1
    mla     r3, r0, r1, r3
    mla     r7, r8, r1, r7
    mla     r1, r2, r1, r9
    msr     cpsr_c, #FIQ_REGS
    movne   r8, r1
    moveq   r9, r1
    mov     r10, r3
    mov     r11, r7
    movne   r12, r2
    moveq   r13, r2
    mov     r14, r0
    msr     cpsr_c, #SYS_REGS
    mov     r7, r8
    tst     r12, #COVERS+CLIPS
    bne     .Lforeground
.Lmasked:
    ldr     lr, [sp,#INPUTS]
    add     lr, lr, #COLUMNS
    ldmia   lr, {r8,r9}
    sub     r3, r11, r10
    rsb     r10, r10, r10, lsl #4
    add     r11, r9, r10, lsl #4
    str     sp, .Lframe
    tst     r12, #DISTANT
    bne     .Lsparse
.Lpaint_half:
    tst     r12, #BLEND
    bne     .Lpaint_blended
    tst     r12, #EXPOSED+DISTANT+15
    orr     r12, r3, r8, lsl #8
    ldr     sp, .Lpitch
    beq     .Linside
    b       .Lclipped
.Lpaint_blended:
    orr     r12, r3, r8, lsl #8
    ldr     sp, [sp,#STRIP_BLEND]
    b       .Lblended
@ A distant span covers ceil(rows/2) even scanlines. Advance both edges
@ and both UV coordinates twice as far.
.Lsparse:
    mov     r7, r7, lsl #1
    msr     cpsr_c, #FIQ_REGS
    mov     r12, r12, lsl #1
    mov     r13, r13, lsl #1
    mov     r14, r14, lsl #1
    msr     cpsr_c, #SYS_REGS
    add     r3, r3, #1
    mov     r3, r3, lsr #1
    b       .Lpaint_half
.Lshort_pad:
    mov     r3, r7
    bl      .Lpad
    tst     r7, #RIGHT
    subeq   r0, r0, r2
    addne   r0, r0, r2
    b       .Lpadded
.Lforeground:
    add     r0, sp, #STRIP
    msr     cpsr_c, #FIQ_REGS
    stmia   r0!, {r8-r14}
    msr     cpsr_c, #SYS_REGS
    stmia   r0, {r4-r7}
    mov     r8, r12
    tst     r8, #COVERS
    beq     1f
    add     r0, sp, #STRIP
    mov     r1, r10
    mov     r2, r11
    bl      cover_vehicle
1:
    tst     r8, #CLIPS
    beq     2f
    tst     r8, #BLEND
    moveq   r0, #0
    streq   r0, [sp,#STRIP_BLEND]
    add     r0, sp, #STRIP
    mov     r1, r10
    mov     r2, r11
    bl      cover_rivals
2:
    mov     r12, r8
    b       .Lmasked

@ Restrict the short side to the scanlines on which it can enter the
@ viewport. Mirror X for the right limit, so it always enters at zero.
@ The one-line guard leaves final rounding to the Q12 span clipper.
.Ltrim:
    tst     r7, #3
    beq     .Leven
    ldr     r12, [lr,#COLUMNS]
    tst     r7, #RIGHT
    subeq   r1, r12, r0
    rsbeq   r12, r3, #0
    movne   r1, r0
    movne   r12, r3
    cmp     r1, #0
    bge     .Lleaving
    cmn     r1, r12
    ldrmi   pc, [sp]
    cmp     r12, #1024
    bge     .Leven
    rsb     r1, r1, #0
    mul     lr, r1, r9
    inverse r1, r12
    mul     r12, lr, r1
    add     r1, r8, r12, asr #20
    sub     r1, r1, #1
    cmp     r1, r10
    movgt   r10, r1
    b       .Lcut
.Lleaving:
    cmn     r1, r12
    bpl     .Leven
    rsb     r12, r12, #0
    cmp     r12, #1024
    bge     .Leven
    mul     lr, r1, r9
    inverse r1, r12
    mul     r12, lr, r1
    add     r1, r8, r12, asr #20
    add     r1, r1, #2
    cmp     r1, r11
    movlt   r11, r1
.Lcut:
    cmp     r10, r11
    ldrge   pc, [sp]
.Leven:
    tst     r7, #DISTANT
    beq     .Ltrimmed
    @ The distant layer starts on an even row.
    tst     r10, #1
    addne   r10, r10, #1
    cmp     r10, r11
    ldrge   pc, [sp]
    b       .Ltrimmed
.Llarge_inv:
    .word   large_inverse
.Lsmall_inv:
    .word   small_inverse
.size draw_faces,.-draw_faces

@ r0 index, r1 projection slot, r2 pointer to the current camera.
.section .text.project,"ax"
.align 2
.global project_vertex
.type project_vertex,%function
project_vertex:
    push    {r4-r9,lr}
    ldmia   r2!, {r3-r8}             @ camera x,y,z, cosine, sine, distance
    ldr     r9, [r2,#16]
    add     ip, r0, r0, lsl #1
    add     r9, r9, ip, lsl #1
    ldrsh   ip, [r9]
    ldrsh   lr, [r9,#2]
    ldrsh   r9, [r9,#4]
    sub     ip, ip, r3
    sub     lr, lr, r4
    sub     r9, r9, r5
    @ Rotate dx,dz in Q14, rounding both to the nearest world unit.
    mul     r3, r6, ip
    mul     r4, r7, ip
    mla     r3, r7, r9, r3
    rsb     r4, r4, #8192
    mla     r4, r6, r9, r4
    add     r3, r3, #8192
    mov     r3, r3, asr #14
    mov     r4, r4, asr #14
    @ Depth = distance + (cosPitch*y - sinPitch*z) / 256, clamped to 160..4095.
    ldr     r6, [r2,#20]
    ldr     r7, [r2,#24]
    mul     r9, lr, r6
    mla     r9, r4, r7, r9
    add     r8, r8, r9, asr #8
    cmp     r8, #160
    movlt   r8, #160
    cmp     r8, #4096
    movge   r8, #4096
    subge   r8, r8, #1
    ldmia   r2, {r2,r5,r9,ip}      @ width, height, stamp, scale
    ldr     r8, [ip,r8,lsl #2]
    orr     r0, r9, r0, lsl #5
    cmn     lr, #80
    orrlt   r0, r0, #16
    rsb     r7, r7, #0
    mul     ip, r4, r6
    mla     ip, lr, r7, ip
    @ Carry from the discarded bits supplies round-to-nearest in ADC.
    smull   r6, r7, r8, r3
    movs    r6, r6, lsr #20
    orr     r6, r6, r7, lsl #12
    adc     r6, r6, r2, lsr #1
    smull   r3, r4, r8, ip
    movs    r3, r3, lsr #28
    orr     r3, r3, r4, lsl #4
    adc     r3, r3, r5, lsr #1
    @ Compare the signed halfwords in the high 16 bits, then store
    @ the stamp and the packed pair (x low, y high) in a single STM.
    mov     r6, r6, lsl #16
    movs    r3, r3, lsl #16
    orrmi   r0, r0, #4
    orr     r9, r3, r6, lsr #16
    orr     r0, r0, r6, lsr #31
    cmp     r6, r2, lsl #16
    orrge   r0, r0, #2
    cmp     r3, r5, lsl #16
    orrge   r0, r0, #8
    stmia   r1, {r0,r9}
    pop     {r4-r9,lr}
    bx      lr
.size project_vertex,.-project_vertex

@ Cull 16-byte visibility records in their original order. Each record
@ starts with three pairs of signed halfwords, read in one burst.
@ r4,r5 = camera X,Z; r6,r7 = cos,sin (Q14); r8-r10 = front,rear,side.
@ r0=x|z, r1=front|back, r2=side|limit. On success lr holds rotated Z.
.macro test_bounds skip
    mov     r3, r0, lsl #16
    rsb     r3, r4, r3, asr #16
    rsb     r0, r5, r0, asr #16
    mul     lr, r7, r3
    rsb     lr, lr, #0
    mla     lr, r6, r0, lr
    mov     lr, lr, asr #14
    @ Compare front - Z and back + Z in 32 bits to avoid signed wrap.
    mov     r1, r1, ror #16
    sub     r8, r8, lr
    cmp     r8, r1, asr #16
    add     r8, r8, lr
    movle   r1, r1, lsl #16
    addle   r1, lr, r1, asr #16
    cmple   r1, r9
    bgt     \skip
    mul     r1, r6, r3
    mla     r1, r7, r0, r1
    movs    r1, r1, asr #14
    rsbmi   r1, r1, #0
    @ Accept if abs(X)*256 <= camera.side + box.side*32 - 62*Z.
    mov     r0, r2, lsl #16
    add     r0, r10, r0, asr #11
    sub     r3, lr, lr, lsl #5
    add     r0, r0, r3, lsl #1
    cmp     r0, r1, lsl #8
    blt     \skip
.endm

@ r0..r1 delimit the cell's group indices. Keep the sort_inputs pointer
@ on the stack and the first seven values in r4-r10 across both loops.
.global sort_visible
.type sort_visible,%function
sort_visible:
    push    {r4-r11,lr}
    push    {r1,r2}
    mov     r11, r0
    ldr     ip, [r2,#32]          @ Keep the group base for rejected blocks.
    ldmia   r2, {r4-r10}
    cmp     r11, r1
    bhs     .Lfinished
.Lblock:
    ldrh    r0, [r11], #2
    add     r3, ip, r0, lsl #4
    ldmia   r3, {r0-r2}
    test_bounds .Lnext_block
    @ Save the outer iterator and group base. In the inner loop ip is
    @ sort_inputs and [sp] is the end of the current group.
    ldrh    r0, [r11,#-2]
    push    {r11,ip}
    add     r1, ip, r0, lsl #4
    ldr     ip, [sp,#12]
    ldr     r3, [r1,#12]
    ldr     r11, [ip,#36]
    add     r11, r11, r3, lsl #4
    mov     r2, r2, asr #16
    add     r2, r11, r2, lsl #4
    sub     sp, sp, #8
    str     r2, [sp]
.Lface:
    ldmia   r11!, {r0-r2}
    test_bounds .Lnext_face
    @ depth = origin - 154*Z. Each of the 512 buckets spans 8 world units.
    ldr     r0, [ip,#28]
    mov     r1, #154
    mul     r1, lr, r1
    sub     r0, r0, r1
    ldr     r3, [r11]
    cmp     r3, #0x800000
    beq     .Lbacking
    add     r3, r3, r0
    movs    r3, r3, asr #11
    movmi   r3, #0
    cmp     r3, #512
    movge   r3, #512
    subge   r3, r3, #1
    mov     r2, r2, asr #16
    add     r0, r0, r2, lsl #5
    cmp     r0, #40960
    blt     .Lnear_test
.Lsubmit:
    @ r11 points at the last word of the record, r3 is the clamped key.
    @ Prepend this face and update first, last and submitted together.
    add     lr, ip, #36
    ldmia   lr, {r0-r2}           @ bounds, head, chain
    sub     r0, r11, r0
    mov     r0, r0, lsr #4
    add     r2, r2, r0, lsl #1
    add     r0, r0, #1
    add     r1, r1, r3, lsl #1
    ldrh    lr, [r1]
    strh    r0, [r1]
    strh    lr, [r2]
    add     lr, ip, #48
    ldmia   lr, {r0-r2}
    cmp     r3, r0
    movlt   r0, r3
    cmp     r3, r1
    movgt   r1, r3
    add     r2, r2, #1
    stmia   lr, {r0-r2}
.Lnext_face:
    ldr     r1, [sp]
    add     r11, r11, #4
    cmp     r11, r1
    blo     .Lface
    add     sp, sp, #8
    pop     {r11,ip}
.Lnext_block:
    ldr     r1, [sp]
    cmp     r11, r1
    blo     .Lblock
.Lfinished:
    add     sp, sp, #8
    pop     {r4-r11,lr}
    bx      lr
.Lbacking:
    @ Seam repairs draw behind all ordinary buckets. Exclude them from
    @ the count and depth range used by the adaptive sea pass.
    ldr     r1, [ip,#36]
    sub     r1, r11, r1
    mov     r1, r1, lsr #4
    ldr     r2, [ip,#44]
    add     r2, r2, r1, lsl #1
    add     r1, r1, #1
    ldr     r0, [ip,#60]
    str     r1, [ip,#60]
    strh    r0, [r2]
    b       .Lnext_face
.Lnear_test:
    @ sort_near(id, key, origin) returns -1 to discard a hidden shadow.
    ldr     r1, [ip,#36]
    sub     r1, r11, r1
    mov     r0, r1, lsr #4
    mov     r1, r3
    ldr     r2, [ip,#28]
    bl      sort_near
    ldr     ip, [sp,#20]
    movs    r3, r0
    bmi     .Lnext_face
    b       .Lsubmit
.size sort_visible,.-sort_visible

@ Sparse PC sprite on the active Mode 4 background. r0 stream, r1/r2
@ anchor minus 128, r3 page. Stack: original SHD table, width, height.
@ Clip *both* axes before reading a halfword (pages may share VRAM).
.section .text.fx,"ax"
.align 2
.global draw_fx
.type draw_fx,%function
draw_fx:
    push    {r4-r11,lr}
    add     ip, sp, #36
    ldmia   ip, {r4-r6}
    mov     r7, #240
.Lparticle:
    ldr     r8, [r0], #4
    cmp     r8, #0
    popeq   {r4-r11,pc}
    and     r9, r8, #255
    add     r9, r9, r1
    cmp     r9, r5
    bhs     .Lparticle
    add     r10, r2, r8, lsr #16
    cmp     r10, r6
    bhs     .Lparticle
    bic     r11, r9, #1
    mla     r11, r7, r10, r11
    ldrh    ip, [r3,r11]
    tst     r9, #1
    andeq   r10, ip, #255
    movne   r10, ip, lsr #8
    ands    r8, r8, #0xff00
    mov     lr, #251
    orrne   r10, r8, r10
    ldrbne  lr, [r4,r10]
    tst     r9, #1
    biceq   ip, ip, #255
    bicne   ip, ip, #0xff00
    orreq   ip, ip, lr
    orrne   ip, ip, lr, lsl #8
    strh    ip, [r3,r11]
    b       .Lparticle
.size draw_fx,.-draw_fx

@ Add one 16.16 PCM voice to signed FIFO A bytes. Aligned pairs halve
@ EWRAM transfers. Use a single byte for odd starts and final samples.
@ r0 output, r1 count, r2 PCM, r3 phase, stack step/end/gain (0..256).
@ Put the signed sample in bits 31..24 and retain the fractional gain
@ in bits 23..16. V signals clipping, with the wrapped sign reversed.
.section .text.overlay_pcm,"ax"
.align 2
.global overlay_pcm
.type overlay_pcm,%function
.macro pcm_add shift
    mov     ip,r3,lsr #16
    ldrsb   ip,[r2,ip]
    mul     ip,r6,ip
    add     r3,r3,r4
    cmp     r3,r5
    subhs   r3,r3,r5
    mov     ip,ip,lsl #16
    adds    ip,ip,r7,lsl #\shift
    eorvs   ip,r8,ip,asr #31
.endm
overlay_pcm:
    push    {r4-r10,lr}
    add     ip,sp,#32
    ldm     ip,{r4-r6}
    mov     r8,#0x80000000
    cmp     r1,#0
    beq     .Lpcm_done
    tst     r0,#1
    bne     .Lpcm_single
.Lpcm_begin:
    subs    r1,r1,#2
    blo     .Lpcm_tail
.Lpcm_pair:
    ldrh    r7,[r0]
    pcm_add 24
    mov     r10,ip,lsr #24
    bic     r7,r7,#255     @ low byte must not bias the fractional product
    pcm_add 16
    mov     ip,ip,lsr #24
    orr     r10,r10,ip,lsl #8
    strh    r10,[r0],#2
    subs    r1,r1,#2
    bhs     .Lpcm_pair
.Lpcm_tail:
    adds    r1,r1,#2
    beq     .Lpcm_done
.Lpcm_single:
    ldrb    r7,[r0]
    pcm_add 24
    mov     ip,ip,lsr #24
    strb    ip,[r0],#1
    subs    r1,r1,#1
    bne     .Lpcm_begin
.Lpcm_done:
    mov     r0,r3
    pop     {r4-r10,lr}
    bx      lr
.size overlay_pcm,.-overlay_pcm

@ Road and scenery together. Keep the rounded, saturated road byte
@ before adding the scenery sample, including at the PCM loop boundary.
.section .text.overlay_both,"ax"
.align 2
.global overlay_both
.type overlay_both,%function
overlay_both:
    push    {r4-r11,lr}
    add     ip,sp,#36
    ldm     ip,{r4-r6,r9-r11,lr}
    mov     r8,#0x80000000
    cmp     r1,#0
    beq     .Lboth_done
.Lboth_next:
    ldrb    r7,[r0]
    pcm_add 24
    mov     ip,ip,lsr #24
    ldrsb   r7,[r9],#1
    mul     r7,lr,r7
    mov     r7,r7,lsl #16
    adds    ip,r7,ip,lsl #24
    eorvs   ip,r8,ip,asr #31
    mov     ip,ip,lsr #24
    strb    ip,[r0],#1
    cmp     r9,r10
    moveq   r9,r11
    subs    r1,r1,#1
    bne     .Lboth_next
.Lboth_done:
    mov     r0,r3
    pop     {r4-r11,lr}
    bx      lr
.size overlay_both,.-overlay_both
