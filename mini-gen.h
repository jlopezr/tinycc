#ifndef MINI_GEN_H
#define MINI_GEN_H

#include <stdint.h>

enum MiniOpcode {
    MINI_ADD = 0x01,
    MINI_SUB = 0x02,
    MINI_AND = 0x04,
    MINI_OR = 0x05,
    MINI_XOR = 0x06,
    MINI_SHL = 0x07,
    MINI_SHR = 0x08,
    MINI_SAR = 0x09,
    MINI_MUL = 0x0a,
    MINI_MULHI = 0x0b,
    MINI_DIV = 0x0c,
    MINI_DIVU = 0x0d,
    MINI_REM = 0x0e,
    MINI_REMU = 0x0f,
    MINI_MOVI = 0x10,
    MINI_ADDI = 0x11,
    MINI_ANDI = 0x12,
    MINI_ORI = 0x13,
    MINI_XORI = 0x14,
    MINI_LOAD = 0x15,
    MINI_STORE = 0x16,
    MINI_MOVHI = 0x17,
    MINI_LOADB = 0x18,
    MINI_LOADUB = 0x19,
    MINI_STOREB = 0x1a,
    MINI_LOADH = 0x1b,
    MINI_LOADUH = 0x1c,
    MINI_STOREH = 0x1d,
    MINI_BEQ = 0x20,
    MINI_BNE = 0x21,
    MINI_BLT = 0x22,
    MINI_BGE = 0x23,
    MINI_BLTU = 0x24,
    MINI_BGEU = 0x25,
    MINI_SLT = 0x26,
    MINI_SLTU = 0x27,
    MINI_JAL = 0x2c,
    MINI_JALR = 0x2d,
    MINI_JR = 0x2e,
};

uint32_t mini_encode_add(unsigned rd, unsigned ra, unsigned rb);
uint32_t mini_encode_imm(enum MiniOpcode op, unsigned x, unsigned y, int imm);
void mini_write_word(unsigned char *dst, uint32_t word);

/* Patch a JAL at pc. Return 0 and leave the instruction intact on failure. */
int mini_relocate_jal(unsigned char *insn, uint32_t pc, uint32_t target);

#endif
