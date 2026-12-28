.text
.globl __mini_min
.globl __mini_max
.globl __mini_minu
.globl __mini_maxu
.globl __mini_clz
.globl __mini_ropoff
.globl __mini_ropsize
.globl __mini_ropz
.globl __mini_ropspan
__mini_min:
    MIN R1, R1, R2
    JR R31
__mini_max:
    MAX R1, R1, R2
    JR R31
__mini_minu:
    MINU R1, R1, R2
    JR R31
__mini_maxu:
    MAXU R1, R1, R2
    JR R31
__mini_clz:
    CLZ R1, R1
    JR R31
__mini_ropoff:
    ROPSET P0, R1, P1, R2
    JR R31
__mini_ropsize:
    ROPSET P2, R1, P3, R2
    JR R31
__mini_ropz:
    ROPSET P5, R1, PMODE, R2
    JR R31
__mini_ropspan:
    ROPSUBMIT SPAN
    JR R31
