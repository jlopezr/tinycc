#ifdef TARGET_DEFS_ONLY
#define EM_TCC_TARGET 0x4d47
#define R_DATA_32 1
#define R_DATA_PTR R_DATA_32
#define R_MINI_JAL 2
#define R_JMP_SLOT 3
#define R_GLOB_DAT 4
#define R_COPY 5
#define R_RELATIVE 6
#define R_MINI_ADDR32 7
#define ELF_START_ADDR 0
#define ELF_PAGE_SIZE 4096
#define PCRELATIVE_DLLPLT 0
#define RELOCATE_DLLPLT 0
#elif defined(TCC_TARGET_MINI)

#include "mini-gen.h"
#include "tcc.h"

/* Patch a JAL at pc. Return 0 and leave the instruction intact on failure. */
static int mini_relocate_jal(unsigned char *insn, uint32_t pc, uint32_t target)
{
    int64_t delta = (int64_t)target - ((int64_t)pc + 4);
    int64_t words = delta / 4;

    if ((insn[3] >> 2) != MINI_JAL || ((pc | target) & 3)
        || words < INT16_MIN || words > INT16_MAX)
        return 0;

    insn[0] = (unsigned char)words;
    insn[1] = (unsigned char)((uint16_t)words >> 8);
    return 1;
}

ST_FUNC int code_reloc(int type)
{
    return type == R_MINI_JAL || type == R_MINI_ADDR32 ? 1 : type == R_DATA_32 ? 0 : -1;
}

ST_FUNC int gotplt_entry_type(int type) { return NO_GOTPLT_ENTRY; }
ST_FUNC unsigned create_plt_entry(TCCState *s1, unsigned offset, struct sym_attr *attr)
{ tcc_error_noabort("MiniISA: PLT is unsupported"); return 0; }
ST_FUNC void relocate_plt(TCCState *s1)
{
    if (s1->plt && s1->plt->data_offset)
        tcc_error_noabort("MiniISA: PLT is unsupported");
}

ST_FUNC void relocate(TCCState *s1, ElfW_Rel *rel, int type,
                      unsigned char *ptr, addr_t addr, addr_t val)
{
    if (type == R_DATA_32)
        write32le(ptr, read32le(ptr) + val);
    else if (type == R_MINI_ADDR32) {
        uint32_t hi = read32le(ptr), lo = read32le(ptr + 4);
        unsigned reg = (hi >> 21) & 31;
        uint32_t value = ((hi & 0xffffu) << 16) | (lo & 0xffffu);
        if (hi >> 26 != MINI_MOVHI || ((hi >> 16) & 31) ||
            lo >> 26 != MINI_ORI || ((lo >> 21) & 31) != reg || ((lo >> 16) & 31) != reg) {
            tcc_error_noabort("MiniISA: invalid MOVHI/ORI relocation pair");
            return;
        }
        value += val;
        write32le(ptr, (hi & 0xffff0000u) | (value >> 16));
        write32le(ptr + 4, (lo & 0xffff0000u) | (value & 0xffffu));
    }
    else if (type != R_MINI_JAL || !mini_relocate_jal(ptr, addr, val))
        tcc_error_noabort("MiniISA: unsupported or out-of-range relocation %d", type);
}
#endif
