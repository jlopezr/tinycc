; Private copy convention: R7 destination, R8 source, R9 byte count.
; Uses only R7–R12, so prepared arguments in R1–R4 and live expression
; registers R1–R6 survive. Source and destination need not be aligned.
.text
.globl __mini_tcc_copy
__mini_tcc_copy:
    XOR R10, R7, R8
    ANDI R10, R10, 3
    BNE R10, R0, __mini_tcc_copy_tail
__mini_tcc_copy_head:
    ANDI R10, R7, 3
    BEQ R10, R0, __mini_tcc_copy_words
    BEQ R9, R0, __mini_tcc_copy_done
    LOADUB R11, R8, 0
    STOREB R11, R7, 0
    ADDI R8, R8, 1
    ADDI R7, R7, 1
    ADDI R9, R9, -1
    BRA __mini_tcc_copy_head
__mini_tcc_copy_words:
    MOVI R12, 4
__mini_tcc_copy_next_word:
    BLTU R9, R12, __mini_tcc_copy_tail
    LOAD R11, R8, 0
    STORE R11, R7, 0
    ADDI R8, R8, 4
    ADDI R7, R7, 4
    ADDI R9, R9, -4
    BRA __mini_tcc_copy_next_word
__mini_tcc_copy_tail:
    BEQ R9, R0, __mini_tcc_copy_done
    LOADUB R11, R8, 0
    STOREB R11, R7, 0
    ADDI R8, R8, 1
    ADDI R7, R7, 1
    ADDI R9, R9, -1
    BRA __mini_tcc_copy_tail
__mini_tcc_copy_done:
    JR R31
