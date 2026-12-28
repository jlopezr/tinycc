; MiniABI 64-bit division and remainder. All scratch registers are caller-saved.
; R1:R2 and R3:R4 hold the low:high halves of the two operands.
.text
.globl __udivdi3
.globl __umoddi3
.globl __divdi3
.globl __moddi3
__udivdi3:
    MOVI R12, 0
    BRA __mini_div_unsigned
__umoddi3:
    MOVI R12, 1
    BRA __mini_div_unsigned
__divdi3:
    MOVI R12, 0
    BRA __mini_div_signed
__moddi3:
    MOVI R12, 1
__mini_div_signed:
    SLT R13, R2, R0
    BEQ R13, R0, __mini_div_pos_a
    SLTU R14, R0, R1
    SUB R1, R0, R1
    SUB R2, R0, R2
    SUB R2, R2, R14
__mini_div_pos_a:
    BGE R4, R0, __mini_div_nonzero
    BNE R12, R0, __mini_div_neg_b
    XORI R13, R13, 1
__mini_div_neg_b:
    SLTU R14, R0, R3
    SUB R3, R0, R3
    SUB R4, R0, R4
    SUB R4, R4, R14
    BRA __mini_div_nonzero
__mini_div_unsigned:
    MOVI R13, 0
__mini_div_nonzero:
    OR R14, R3, R4
    BNE R14, R0, __mini_div_fast
    DIVU R1, R1, R0
    JR R31
__mini_div_fast:
    OR R14, R2, R4
    BNE R14, R0, __mini_div_wide
    BNE R12, R0, __mini_div_fast_rem
    DIVU R1, R1, R3
    BRA __mini_div_sign
__mini_div_fast_rem:
    REMU R1, R1, R3
    BRA __mini_div_sign
__mini_div_wide:
    ; Dividing by one is exact without running the long-division loop.
    MOVI R14, 1
    BNE R3, R14, __mini_div_setup
    BNE R4, R0, __mini_div_setup
    BEQ R12, R0, __mini_div_sign
    MOVI R1, 0
    MOVI R2, 0
    BRA __mini_div_sign
__mini_div_setup:
    SHRI R7, R1, 1
    SHLI R14, R2, 31
    OR R7, R7, R14
    SHRI R8, R2, 1
    MOVI R9, 0
    MOVI R10, 0
    MOVI R11, 0
__mini_div_align:
    BLTU R8, R4, __mini_div_step
    BNE R8, R4, __mini_div_double
    BLTU R7, R3, __mini_div_step
__mini_div_double:
    SHRI R14, R3, 31
    SHLI R3, R3, 1
    SHLI R4, R4, 1
    OR R4, R4, R14
    ADDI R11, R11, 1
    BRA __mini_div_align
__mini_div_step:
    SHRI R14, R9, 31
    SHLI R9, R9, 1
    SHLI R10, R10, 1
    OR R10, R10, R14
    BLTU R2, R4, __mini_div_next
    BNE R2, R4, __mini_div_sub
    BLTU R1, R3, __mini_div_next
__mini_div_sub:
    SLTU R14, R1, R3
    SUB R1, R1, R3
    SUB R2, R2, R4
    SUB R2, R2, R14
    ORI R9, R9, 1
__mini_div_next:
    BEQ R11, R0, __mini_div_result
    SHLI R14, R4, 31
    SHRI R4, R4, 1
    SHRI R3, R3, 1
    OR R3, R3, R14
    ADDI R11, R11, -1
    BRA __mini_div_step
__mini_div_result:
    BNE R12, R0, __mini_div_sign
    ADD R1, R9, R0
    ADD R2, R10, R0
__mini_div_sign:
    BEQ R13, R0, __mini_div_return
    SLTU R14, R0, R1
    SUB R1, R0, R1
    SUB R2, R0, R2
    SUB R2, R2, R14
__mini_div_return:
    JR R31
