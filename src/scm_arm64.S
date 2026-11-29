// ARM64 SMCCC, Gunyah-safe Single-Instruction MMIO, and D-Cache Clean primitives
.text
.align 4

.global QcomSmcCall
QcomSmcCall:
    stp     x19, lr, [sp, #-16]!
    mov     x19, x0
    ldp     x0, x1, [x19, #0]
    ldp     x2, x3, [x19, #16]
    ldp     x4, x5, [x19, #32]
    ldp     x6, x7, [x19, #48]
    smc     #0
    stp     x0, x1, [x19, #0]
    stp     x2, x3, [x19, #16]
    stp     x4, x5, [x19, #32]
    stp     x6, x7, [x19, #48]
    ldp     x19, lr, [sp], #16
    ret

.global QcomMmioRd32
QcomMmioRd32:
    dmb     sy
    ldr     w0, [x0]
    dmb     sy
    ret

.global QcomMmioWr32
QcomMmioWr32:
    dmb     sy
    str     w1, [x0]
    dmb     sy
    ret

.global QcomMmioWr64
QcomMmioWr64:
    dmb     sy
    str     x1, [x0]
    dmb     sy
    ret

.global QcomCleanCacheRange
QcomCleanCacheRange:
    cbz     x1, 2f
    add     x1, x0, x1
    bic     x0, x0, #63
1:
    dc      cvac, x0
    add     x0, x0, #64
    cmp     x0, x1
    blo     1b
2:
    dsb     sy
    ret
