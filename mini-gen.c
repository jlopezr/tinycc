#ifdef TARGET_DEFS_ONLY
#define NB_REGS 7
/* The last register is reserved for explicit promotion across calls. */
#define TCC_ALLOCATABLE_REGS 6
#define RC_INT 1
#define RC_FLOAT 2
#define RC_IRET 4
#define RC_IRE2 8
#define RC_FRET RC_IRET
#define REG_IRET 0
#define REG_IRE2 1
#define REG_FRET REG_IRET
#define PTR_SIZE 4
#define LDOUBLE_SIZE 8
#define LDOUBLE_ALIGN 4
#define MAX_ALIGN 4
#define TCC_TARGET_NATIVE_STRUCT_COPY
ST_FUNC void gen_struct_copy(int size);
ST_FUNC void mini_zero_local(int offset, int size);
ST_FUNC void mini_row_barrier(void);
#else

#include "mini-gen.h"

#include <assert.h>

static uint32_t mini_prefix(enum MiniOpcode op, unsigned x, unsigned y)
{
    assert(x < 32 && y < 32);
    return ((uint32_t)op << 26) | ((uint32_t)x << 21) | ((uint32_t)y << 16);
}

static uint32_t mini_encode_reg(enum MiniOpcode op, unsigned rd, unsigned ra, unsigned rb)
{
    assert(rb < 32);
    return mini_prefix(op, rd, ra) | ((uint32_t)rb << 11);
}

uint32_t mini_encode_add(unsigned rd, unsigned ra, unsigned rb)
{
    return mini_encode_reg(MINI_ADD, rd, ra, rb);
}

uint32_t mini_encode_imm(enum MiniOpcode op, unsigned x, unsigned y, int imm)
{
    assert(imm >= INT16_MIN && imm <= INT16_MAX);
    return mini_prefix(op, x, y) | (uint16_t)imm;
}

void mini_write_word(unsigned char *dst, uint32_t word)
{
    dst[0] = (unsigned char)word;
    dst[1] = (unsigned char)(word >> 8);
    dst[2] = (unsigned char)(word >> 16);
    dst[3] = (unsigned char)(word >> 24);
}

#ifdef TCC_TARGET_MINI
#define USING_GLOBALS
#include "tcc.h"

ST_DATA const char * const target_machine_defs = "__MINIGPU__\0";
ST_DATA const int reg_classes[NB_REGS] = {
    RC_INT | RC_FLOAT | RC_IRET, RC_INT | RC_FLOAT | RC_IRE2,
    RC_INT | RC_FLOAT, RC_INT | RC_FLOAT, RC_INT | RC_FLOAT, RC_INT | RC_FLOAT,
    RC_INT
};

enum { MINI_SAVED = 6, MINI_SAVED_HW = 28 };

static unsigned mini_hw(int reg)
{
    return reg == MINI_SAVED ? MINI_SAVED_HW : reg + 1;
}

static int mini_saved_used;
static int mini_frame_start;
static int mini_has_calls;
static int mini_has_volatile_access;
static int mini_row_start;

ST_FUNC void mini_row_barrier(void)
{
    mini_row_start = ind;
}

static void mini_require_word(int type)
{
    int bt = type & VT_BTYPE;
    if (bt != VT_INT && bt != VT_PTR && bt != VT_FLOAT &&
        bt != VT_BOOL && bt != VT_BYTE && bt != VT_SHORT)
        tcc_error("MiniISA: only word values are supported");
}

static int mini_wide(int type)
{
    int bt = type & VT_BTYPE;
    return bt == VT_LLONG || bt == VT_DOUBLE || bt == VT_LDOUBLE;
}

static int mini_arg_size(CType *type)
{
    int align, size;
    if (mini_wide(type->t))
        return 8;
    if ((type->t & VT_BTYPE) != VT_STRUCT) {
        mini_require_word(type->t);
        return 4;
    }
    size = type_size(type, &align);
    if (size <= 0)
        tcc_error("MiniISA: empty aggregate argument");
    return (size + 3) & -4;
}

static int mini_arg_offset(CType *type, int offset)
{
    return mini_wide(type->t) && offset == 12 ? 16 : offset;
}

static int mini_memory_size(int type)
{
    switch (type & VT_BTYPE) {
    case VT_BOOL: case VT_BYTE: return 1;
    case VT_SHORT: return 2;
    case VT_LLONG: case VT_DOUBLE: case VT_LDOUBLE: return 4;
    default: mini_require_word(type); return 4;
    }
}

ST_FUNC void o(unsigned int word)
{
    if (nocode_wanted)
        return;
    if (ind + 4 > cur_text_section->data_allocated)
        section_realloc(cur_text_section, ind + 4);
    mini_write_word(cur_text_section->data + ind, word);
    ind += 4;
}

static void mini_imm(enum MiniOpcode op, unsigned x, unsigned y, int value)
{
    if (value < INT16_MIN || value > INT16_MAX)
        tcc_error("MiniISA: immediate out of range");
    o(mini_encode_imm(op, x, y, value));
}

static void mini_constant(unsigned r, uint32_t value)
{
    int32_t signed_value = (int32_t)value;
    if (signed_value >= INT16_MIN && signed_value <= INT16_MAX)
        mini_imm(MINI_MOVI, r, 0, signed_value);
    else if (value <= UINT16_MAX)
        o(mini_encode_imm(MINI_ORI, r, 0, (int16_t)value));
    else {
        o(mini_encode_imm(MINI_MOVHI, r, 0, (int16_t)(value >> 16)));
        o(mini_encode_imm(MINI_ORI, r, r, (int16_t)value));
    }
}

ST_FUNC void mini_zero_local(int offset, int size)
{
    while (size > 0) {
        int width = size >= 4 && !(offset & 3) ? 4 : 1;
        mini_imm(width == 4 ? MINI_STORE : MINI_STOREB, 0, 29, offset);
        offset += width;
        size -= width;
    }
}

static void mini_symbol_address(unsigned r, SValue *sv)
{
    uint32_t addend = sv->c.i;
    if (nocode_wanted)
        return;
    greloc(cur_text_section, sv->sym, ind, R_MINI_ADDR32);
    o(mini_encode_imm(MINI_MOVHI, r, 0, (int16_t)(addend >> 16)));
    o(mini_encode_imm(MINI_ORI, r, r, (int16_t)addend));
}

static unsigned mini_memory_base(SValue *sv, int *offset)
{
    unsigned kind = sv->r & VT_VALMASK;
    *offset = 0;
    if (sv->r & VT_SYM) {
        mini_symbol_address(15, sv);
        return 15;
    }
    if (kind == VT_LOCAL) {
        *offset = sv->c.i;
        return 29;
    }
    if (kind == VT_LLOCAL) {
        mini_imm(MINI_LOAD, 15, 29, sv->c.i);
        return 15;
    }
    if (kind == VT_CONST) {
        uint32_t address = (uint32_t)sv->c.i;
        *offset = address & 3u;
        mini_constant(15, address - *offset);
        return 15;
    }
    if (kind < NB_REGS)
        return mini_hw(kind);
    tcc_error("MiniISA: unsupported memory operand");
    return 0;
}

static void mini_compare(unsigned rd, unsigned a, unsigned b, int op)
{
    int invert;
    enum MiniOpcode slt;
    switch (op) {
    case TOK_EQ: case TOK_NE:
        if (a && b) {
            o(mini_encode_reg(MINI_XOR, rd, a, b));
            a = rd;
            b = 0;
        }
        o(mini_encode_reg(MINI_SLTU, rd, 0, a ? a : b));
        invert = op == TOK_EQ;
        break;
    case TOK_LT: case TOK_GE: case TOK_LE: case TOK_GT:
    case TOK_ULT: case TOK_UGE: case TOK_ULE: case TOK_UGT:
        slt = op >= TOK_LT ? MINI_SLT : MINI_SLTU;
        if (op == TOK_LE || op == TOK_GT || op == TOK_ULE || op == TOK_UGT)
            o(mini_encode_reg(slt, rd, b, a));
        else
            o(mini_encode_reg(slt, rd, a, b));
        invert = op == TOK_GE || op == TOK_LE || op == TOK_UGE || op == TOK_ULE;
        break;
    default:
        tcc_error("MiniISA: unsupported comparison");
        return;
    }
    if (invert)
        mini_imm(MINI_XORI, rd, rd, 1);
}

ST_FUNC void load(int r, SValue *sv)
{
    unsigned kind = sv->r & (VT_VALMASK | VT_LVAL | VT_SYM);
    if (kind & VT_LVAL) {
        int size = mini_memory_size(sv->type.t);
        int offset;
        unsigned base = mini_memory_base(sv, &offset);
        int uns = sv->type.t & VT_UNSIGNED;
        enum MiniOpcode op = size == 4 ? MINI_LOAD :
            size == 2 ? (uns ? MINI_LOADUH : MINI_LOADH) : (uns ? MINI_LOADUB : MINI_LOADB);
        if (!nocode_wanted && (sv->type.t & VT_VOLATILE))
            mini_has_volatile_access = 1;
        if (size > 1 && ((sv->r & VT_UNALIGNED) || (offset & (size - 1)))) {
            int i;
            /* Keep the base intact even when the allocator uses it as dst. */
            o(mini_encode_add(15, base, 0));
            mini_imm(MINI_LOADUB, mini_hw(r), 15, offset);
            for (i = 1; i < size; ++i) {
                mini_imm(i == size - 1 && !uns ? MINI_LOADB : MINI_LOADUB,
                         13, 15, offset + i);
                o(mini_encode_reg(MINI_SHL, 13, 13, 8 * i) | (1u << 10));
                o(mini_encode_reg(MINI_OR, mini_hw(r), mini_hw(r), 13));
            }
        } else {
            mini_imm(op, mini_hw(r), base, offset);
        }
    } else if (kind == VT_CMP)
        mini_compare(mini_hw(r), sv->cmp_r & 255, (sv->cmp_r >> 8) & 255, sv->cmp_op);
    else if (kind == VT_JMP || kind == VT_JMPI) {
        int value = kind - VT_JMP;
        mini_imm(MINI_MOVI, mini_hw(r), 0, value);
        gjmp_addr(ind + 8);
        gsym(sv->c.i);
        mini_imm(MINI_MOVI, mini_hw(r), 0, value ^ 1);
    } else if (kind == (VT_CONST | VT_SYM))
        mini_symbol_address(mini_hw(r), sv);
    else if (kind == VT_CONST) {
        /* gv loads the low word before the high word. */
        if ((sv->type.t & VT_BTYPE) != VT_LLONG)
            mini_memory_size(sv->type.t);
        mini_constant(mini_hw(r), sv->c.i);
    } else if (kind == VT_LOCAL)
        mini_imm(MINI_ADDI, mini_hw(r), 29, sv->c.i);
    else if (kind < NB_REGS)
        o(mini_encode_add(mini_hw(r), mini_hw(kind), 0));
    else
        tcc_error("MiniISA: unsupported load");
}

ST_FUNC void store(int r, SValue *sv)
{
    int offset, size;
    unsigned base;
    if (!(sv->r & VT_LVAL))
        tcc_error("MiniISA: unsupported store");
    if (!nocode_wanted && (sv->type.t & VT_VOLATILE))
        mini_has_volatile_access = 1;
    size = mini_memory_size(sv->type.t);
    base = mini_memory_base(sv, &offset);
    if (size > 1 && ((sv->r & VT_UNALIGNED) || (offset & (size - 1)))) {
        int i;
        mini_imm(MINI_STOREB, mini_hw(r), base, offset);
        for (i = 1; i < size; ++i) {
            o(mini_encode_reg(MINI_SHR, 13, mini_hw(r), 8 * i) | (1u << 10));
            mini_imm(MINI_STOREB, 13, base, offset + i);
        }
    } else {
        mini_imm(size == 4 ? MINI_STORE : size == 2 ? MINI_STOREH : MINI_STOREB,
                 mini_hw(r), base, offset);
    }
}

ST_FUNC void gfunc_prolog(Sym *func_sym)
{
    Sym *param;
    int incoming = 0;
    int ret_type = func_vt.t & VT_BTYPE;
    if (ret_type != VT_VOID && ret_type != VT_STRUCT && !mini_wide(ret_type))
        mini_require_word(func_vt.t);
    mini_frame_start = ind;
    mini_row_barrier();
    tcc_state->mini_jump_count = 0;
    mini_has_calls = 0;
    mini_saved_used = 0;
    mini_has_volatile_access = 0;
    mini_imm(MINI_ADDI, 30, 30, 0);
    mini_imm(MINI_STORE, 29, 30, 16);
    mini_imm(MINI_STORE, 31, 30, 20);
    mini_imm(MINI_ADDI, 29, 30, 0);
    /* This slot is removed at function end if no value crossed a call. */
    mini_imm(MINI_STORE, MINI_SAVED_HW, 30, 24);
    loc = 0;
    if (func_var) {
        int i;
        for (i = 0; i < 4; ++i)
            mini_imm(MINI_STORE, i + 1, 29, i * 4);
    }
    if (ret_type == VT_STRUCT) {
        loc -= 4;
        func_vc = loc;
        mini_imm(MINI_STORE, 1, 29, loc);
        incoming = 4;
    }
    for (param = func_sym->type.ref->next; param; param = param->next) {
        int size = mini_arg_size(&param->type);
        int offset;
        incoming = mini_arg_offset(&param->type, incoming);
        if (func_var) {
            gfunc_set_param(param, incoming, 0);
            incoming += size;
            continue;
        }
        loc -= size;
        gfunc_set_param(param, loc, 0);
        for (offset = 0; offset < size; offset += 4, incoming += 4) {
            unsigned reg = incoming / 4 + 1;
            if (incoming >= 16) {
                reg = 15;
                mini_imm(MINI_LOAD, reg, 29, incoming);
            }
            mini_imm(MINI_STORE, reg, 29, loc + offset);
        }
    }
}

static void mini_remove_prologue_bytes(int offset, int size)
{
    int from = offset + size;
    unsigned char *code = cur_text_section->data;
    Section *reloc = cur_text_section->reloc;
    /* Local branches stay valid because both endpoints move together. */
    memmove(code + offset, code + from, ind - from);
    if (reloc) {
        ElfW_Rel *entry = (ElfW_Rel *)reloc->data;
        size_t i = reloc->data_offset / sizeof(*entry);
        while (i && entry[i - 1].r_offset >= (unsigned)from)
            entry[--i].r_offset -= size;
    }
    ind -= size;
}

typedef struct MiniLeafInsn {
    uint32_t word, live;
    int target, output, entry;
} MiniLeafInsn;

/* Return the instruction fields that read a register. */
static uint32_t mini_read_fields(uint32_t word)
{
    unsigned op = word >> 26;
    if (op >= MINI_BEQ && op <= MINI_BGEU)
        return (1u << 21) | (1u << 16);
    if ((op >= MINI_ADD && op <= MINI_REMU) || op == MINI_SLT || op == MINI_SLTU) {
        if (op >= MINI_SHL && op <= MINI_SAR && (word & (1u << 10)))
            return 1u << 16;
        return (1u << 16) | (1u << 11);
    }
    if (op >= MINI_ADDI && op <= MINI_XORI)
        return 1u << 16;
    return 0;
}

static int mini_leaf_copy(uint32_t word)
{
    return (word >> 26) == MINI_ADD && !(word & 0xffff);
}

static uint32_t mini_leaf_liveness(MiniLeafInsn *insns, int i)
{
    MiniLeafInsn *insn = &insns[i];
    uint32_t word = insn->word;
    uint32_t live = (word >> 26) == MINI_JAL ? 0 : insns[i + 1].live;
    if (insn->target >= 0)
        live |= insns[insn->target].live;
    return live;
}

static int mini_fold_leaf_copy(MiniLeafInsn *insns, int count)
{
    int i, changed;
    for (i = 0; i < count; ++i)
        insns[i].live = 0;
    do {
        changed = 0;
        for (i = count - 1; i >= 0; --i) {
            uint32_t word = insns[i].word;
            uint32_t fields = mini_read_fields(word);
            uint32_t live = mini_leaf_liveness(insns, i);
            int field;
            if (insns[i].target < 0 && word)
                live &= ~(1u << ((word >> 21) & 31));
            for (field = 11; field <= 21; field += 5)
                if (fields & (1u << field))
                    live |= 1u << ((word >> field) & 31);
            if (insns[i].live != live) {
                insns[i].live = live;
                changed = 1;
            }
        }
    } while (changed);

    for (i = 0; i < count; ++i) {
        uint32_t word = insns[i].word;
        unsigned src = (word >> 16) & 31, dst = (word >> 21) & 31;
        int j, k;
        if (!mini_leaf_copy(word) || !dst)
            continue;
        if (src == dst) {
            insns[i].word = 0;
            return 1;
        }

        /* Retarget the preceding producer if its original result is dead. */
        for (j = i - 1; j >= 0 && !insns[j].word && !insns[j + 1].entry; --j)
            ;
        if (j >= 0 && !insns[j + 1].entry && insns[j].word && insns[j].target < 0 &&
            ((insns[j].word >> 21) & 31) == src && src &&
            !(insns[i + 1].live & (1u << src))) {
            insns[j].word = (insns[j].word & ~(31u << 21)) | (dst << 21);
            insns[i].word = 0;
            return 1;
        }

        /* Propagate through independent copies, up to the first consumer. */
        for (j = i + 1; j < count && !insns[j].entry; ++j) {
            uint32_t next = insns[j].word;
            uint32_t fields = mini_read_fields(next), matches = 0;
            unsigned written = (next >> 21) & 31;
            if (!next)
                continue;
            for (k = 11; k <= 21; k += 5)
                if ((fields & (1u << k)) && ((next >> k) & 31) == dst)
                    matches |= 1u << k;
            if (matches && ((insns[j].target < 0 && written == dst) ||
                            !(mini_leaf_liveness(insns, j) & (1u << dst)))) {
                for (k = 11; k <= 21; k += 5)
                    if (matches & (1u << k))
                        next = (next & ~(31u << k)) | (src << k);
                insns[j].word = next;
                insns[i].word = 0;
                return 1;
            }
            if (matches || !mini_leaf_copy(next) || written == src || written == dst)
                break;
        }
    }
    return 0;
}

static void mini_compact_leaf_copies(int body)
{
    int count = (ind - body) / 4;
    int i, next = 0;
    unsigned char *code = cur_text_section->data + body;
    MiniLeafInsn *insns = tcc_mallocz((count + 1) * sizeof(*insns));
    insns[count].live = 1u << 1;  /* scalar return register */
    if (mini_wide(func_vt.t))
        insns[count].live |= 1u << 2;
    for (i = 0; i < count; ++i) {
        uint32_t word = read32le(code + 4 * i);
        unsigned op = word >> 26;
        insns[i].word = word;
        insns[i].target = -1;
        if ((op >= MINI_BEQ && op <= MINI_BGEU) || op == MINI_JAL) {
            int target = i + 1 + (int16_t)word;
            if (target < 0 || target > count || (op == MINI_JAL && ((word >> 21) & 31)))
                goto done;
            insns[i].target = target;
            insns[target].entry = 1;
        } else if (word && !mini_read_fields(word) && op != MINI_MOVI && op != MINI_MOVHI) {
            goto done;
        }
    }

    while (mini_fold_leaf_copy(insns, count))
        ;
    for (i = 0; i <= count; ++i) {
        insns[i].output = next;
        next += insns[i].word != 0;
    }
    for (i = 0; i < count; ++i) {
        uint32_t word = insns[i].word;
        int output = insns[i].output;
        if (!word)
            continue;
        if (insns[i].target >= 0) {
            int delta = insns[insns[i].target].output - output - 1;
            word = (word & 0xffff0000u) | (uint16_t)delta;
        }
        mini_write_word(code + output * 4, word);
    }
    ind = body + next * 4;
done:
    tcc_free(insns);
}

static int mini_has_body_relocations(int body)
{
    Section *reloc = cur_text_section->reloc;
    if (reloc && reloc->data_offset) {
        ElfW_Rel *entries = (ElfW_Rel *)reloc->data;
        size_t last = reloc->data_offset / sizeof(*entries) - 1;
        return entries[last].r_offset >= (unsigned)body;
    }
    return 0;
}

static int mini_promote_leaf_slots(void)
{
    /* R7–R13 are caller-saved and outside the expression allocator. Each
       promoted slot owns one register for the entire leaf function. */
    enum { FIRST_REG = 7, SLOT_COUNT = 7 };
    int slots[SLOT_COUNT];
    int count = 0, pos, i;
    int body = mini_frame_start + 16;
    unsigned char *code = cur_text_section->data;
    /* A relocation can identify an inline data word rather than code. */
    if (mini_has_body_relocations(body))
        return 0;

    for (pos = body; pos < ind; pos += 4) {
        uint32_t word = read32le(code + pos);
        unsigned op = word >> 26;
        unsigned base = (word >> 16) & 31;
        int offset = (int16_t)word;
        if (op == MINI_LOAD || op == MINI_STORE) {
            if (base != 29 || offset >= 0 || offset < loc || (offset & 3))
                return 0;
            for (i = 0; i < count && slots[i] != offset; ++i)
                ;
            if (i == count) {
                if (count == SLOT_COUNT)
                    return 0;
                slots[count++] = offset;
            }
        } else if (base == 29 || (op >= MINI_LOADB && op <= MINI_STOREH)) {
            /* A frame address escapes or a narrower access can alias a slot. */
            return 0;
        }
    }

    for (pos = body; pos < ind; pos += 4) {
        uint32_t word = read32le(code + pos);
        unsigned op = word >> 26;
        unsigned reg = (word >> 21) & 31;
        int offset = (int16_t)word;
        if (op != MINI_LOAD && op != MINI_STORE)
            continue;
        for (i = 0; slots[i] != offset; ++i)
            ;
        write32le(code + pos, op == MINI_LOAD
                  ? mini_encode_add(reg, FIRST_REG + i, 0)
                  : mini_encode_add(FIRST_REG + i, reg, 0));
    }
    mini_compact_leaf_copies(body);
    return 1;
}

static int mini_use_sp_for_leaf(int frame)
{
    unsigned char *code = cur_text_section->data;
    int body = mini_frame_start + 16;
    int pos;
    if (frame > INT16_MAX || mini_has_body_relocations(body))
        return 0;
    /* With no calls or dynamic allocation, SP is fixed throughout the body.
       Only the actual frame-relative instructions need to change. */
    for (pos = body; pos < ind; pos += 4) {
        uint32_t word = read32le(code + pos);
        unsigned op = word >> 26;
        if (((word >> 16) & 31) != 29)
            continue;
        if (op != MINI_ADDI && op != MINI_LOAD && op != MINI_STORE &&
            !(op >= MINI_LOADB && op <= MINI_STOREH))
            return 0;
        if ((int16_t)word + frame > INT16_MAX)
            return 0;
    }
    for (pos = body; pos < ind; pos += 4) {
        uint32_t word = read32le(code + pos);
        if (((word >> 16) & 31) == 29) {
            uint32_t offset = (uint16_t)((int16_t)word + frame);
            write32le(code + pos, (word & 0xffe00000u) | (30u << 16) | offset);
        }
    }
    mini_write_word(code + mini_frame_start, mini_encode_imm(MINI_ADDI, 30, 30, -frame));
    mini_remove_prologue_bytes(mini_frame_start + 4, 12);
    mini_imm(MINI_ADDI, 30, 30, frame);
    mini_imm(MINI_JR, 0, 31, 0);
    return 1;
}

ST_FUNC void gfunc_epilog(void)
{
    int frame = (24 + 4 * mini_saved_used - loc + 15) & -16;
    unsigned char *start = cur_text_section->data + mini_frame_start;
    int keep_link_save = mini_has_calls || tcc_state->do_debug ||
        tcc_state->do_backtrace || tcc_state->test_coverage;

    if (!mini_saved_used)
        mini_remove_prologue_bytes(mini_frame_start + 16, 4);
    if (!func_var && !keep_link_save &&
        (!loc || (tcc_state->mini_postopt && !mini_has_volatile_access &&
                  mini_promote_leaf_slots()))) {
        mini_remove_prologue_bytes(mini_frame_start, 16);
        mini_imm(MINI_JR, 0, 31, 0);
        return;
    }
    if (!func_var && !keep_link_save && !mini_has_volatile_access &&
        mini_use_sp_for_leaf((-loc + 15) & -16))
        return;
    if (frame > INT16_MAX)
        tcc_error("MiniISA: stack frame too large");
    mini_write_word(start, mini_encode_imm(MINI_ADDI, 30, 30, -frame));
    mini_write_word(start + 12, mini_encode_imm(MINI_ADDI, 29, 30, frame));
    if (keep_link_save)
        mini_imm(MINI_LOAD, 31, 30, 20);
    else
        mini_remove_prologue_bytes(mini_frame_start + 8, 4);
    if (mini_saved_used)
        mini_imm(MINI_LOAD, MINI_SAVED_HW, 30, 24);
    mini_imm(MINI_LOAD, 29, 30, 16);
    mini_imm(MINI_ADDI, 30, 30, frame);
    mini_imm(MINI_JR, 0, 31, 0);
}

static int mini_direct_args(int n)
{
    SValue words[4];
    int count = 0, i;
    unsigned pending;
    if (n > 4)
        return 0;
    for (i = 0; i < n; ++i) {
        SValue *arg = &vtop[1 - n + i];
        unsigned kind = arg->r & (VT_VALMASK | VT_LVAL | VT_SYM);
        int bt = arg->type.t & VT_BTYPE;
        int wide = mini_wide(bt);
        if (bt == VT_STRUCT || count + 1 + wide > 4)
            return 0;
        if (kind >= NB_REGS && kind != VT_CONST && kind != (VT_CONST | VT_SYM) &&
            kind != VT_LOCAL && kind != (VT_LOCAL | VT_LVAL))
            return 0;
        words[count] = *arg;
        if (wide) {
            SValue *high = &words[count + 1];
            uint64_t bits;
            *high = *arg;
            words[count].type.t = high->type.t = VT_INT;
            if (kind < NB_REGS && arg->r2 < NB_REGS) {
                high->r = arg->r2;
            } else if (kind == (VT_LOCAL | VT_LVAL)) {
                high->c.i += 4;
            } else if (kind == VT_CONST) {
                if (bt == VT_LLONG) {
                    bits = arg->c.i;
                } else {
                    double value = bt == VT_DOUBLE ? arg->c.d : (double)arg->c.ld;
                    memcpy(&bits, &value, sizeof bits);
                }
                words[count].c.i = (uint32_t)bits;
                high->c.i = bits >> 32;
            } else {
                return 0;
            }
        } else if (bt == VT_FLOAT && kind == VT_CONST) {
            uint32_t bits;
            memcpy(&bits, &arg->c.f, sizeof bits);
            words[count].type.t = VT_INT;
            words[count].c.i = bits;
        }
        count += 1 + wide;
    }
    pending = (1u << count) - 1;
    while (pending) {
        unsigned sources = 0, ready;
        for (i = 0; i < count; ++i) {
            if (!(pending & (1u << i)))
                continue;
            if (words[i].r == i)
                pending &= ~(1u << i);
            else if (words[i].r < 4)
                sources |= 1u << words[i].r;
        }
        if (!pending)
            break;
        ready = pending & ~sources;
        if (ready) {
            for (i = 0; i < count; ++i) {
                if (!(ready & (1u << i)))
                    continue;
                if (words[i].r == NB_REGS)
                    o(mini_encode_add(i + 1, 7, 0));
                else
                    load(i, &words[i]);
                pending &= ~(1u << i);
            }
        } else {
            /* Break a register cycle. R7 is outside the expression allocator. */
            int saved;
            for (saved = 0; !(pending & (1u << saved)); ++saved)
                ;
            o(mini_encode_add(7, mini_hw(saved), 0));
            for (i = 0; i < count; ++i)
                if ((pending & (1u << i)) && words[i].r == saved)
                    words[i].r = NB_REGS;
        }
    }
    return 1;
}

static void mini_direct_call(SValue *callee)
{
    if (!nocode_wanted)
        greloc(cur_text_section, callee->sym, ind, R_MINI_JAL);
    mini_imm(MINI_JAL, 31, 0, 0);
}

static int mini_use_copy_helper(int size, int word_aligned)
{
    /* A bytewise copy of 20 bytes is already larger than the shared
       routine plus the setup for one call. */
    return !word_aligned && size >= 20;
}

static void mini_copy_call(unsigned dst, int offset, unsigned src, int size)
{
    Sym *helper;
    const char name[] = "__mini_tcc_copy";
    if (nocode_wanted)
        return;
    mini_has_calls = 1;
    helper = external_helper_sym(tok_alloc(name, sizeof(name) - 1)->tok);
    if (offset)
        mini_imm(MINI_ADDI, 7, dst, offset);
    else
        o(mini_encode_add(7, dst, 0));
    o(mini_encode_add(8, src, 0));
    mini_constant(9, size);
    greloc(cur_text_section, helper, ind, R_MINI_JAL);
    mini_imm(MINI_JAL, 31, 0, 0);
}

ST_FUNC void gfunc_call(int n)
{
    int i, size = 0, area, offset, target = 0;
    int *offsets;
    int direct = (vtop[-n].r & (VT_VALMASK | VT_SYM | VT_LVAL)) == (VT_CONST | VT_SYM);
    if (!nocode_wanted)
        mini_has_calls = 1;
    if (direct && vtop[-n].c.i)
        tcc_error("MiniISA: direct call with nonzero addend");
    /* The value just below the arguments is live across this call. */
    if (!nocode_wanted && direct && vtop - n > vstack) {
        SValue *p, *candidate = vtop - n - 1;
        if (candidate->r < MINI_SAVED &&
            (candidate->type.t & VT_BTYPE) == VT_INT) {
            for (p = vstack; p <= vtop; ++p)
                if ((p != candidate && (p->r & VT_VALMASK) == candidate->r) ||
                    (p->r & VT_VALMASK) == MINI_SAVED || p->r2 == MINI_SAVED ||
                    p->r2 == candidate->r)
                    break;
            if (p > vtop) {
                o(mini_encode_add(MINI_SAVED_HW, mini_hw(candidate->r), 0));
                candidate->r = MINI_SAVED;
                mini_saved_used = 1;
            }
        }
    }
    {
        SValue *p;
        for (p = vstack; p < vtop - n; ++p)
            if ((p->r & VT_VALMASK) != MINI_SAVED)
                save_reg(p->r);
    }
    if (direct && mini_direct_args(n)) {
        /* The frame already reserves the four argument home slots. */
        vtop -= n;
        mini_direct_call(vtop);
        vpop();
        return;
    }
    offsets = n ? tcc_malloc(n * sizeof(*offsets)) : NULL;
    for (i = 0; i < n; ++i) {
        CType *type = &vtop[1 - n + i].type;
        offsets[i] = mini_arg_offset(type, size);
        size = offsets[i] + mini_arg_size(type);
    }
    area = (size + 15) & -16;
    if (area > 16)
        mini_imm(MINI_ADDI, 30, 30, -area);
    for (i = n - 1; i >= 0; --i) {
        int arg_size = mini_arg_size(&vtop->type);
        int r, word;
        offset = offsets[i];
        if ((vtop->type.t & VT_BTYPE) == VT_STRUCT) {
            int align, bytes = type_size(&vtop->type, &align);
            int unaligned = vtop->r & VT_UNALIGNED;
            vtop->type.t = VT_PTR;
            gaddrof();
            r = mini_hw(gv(RC_INT));
            word = 0;
            if (mini_use_copy_helper(bytes, align >= 4 && !unaligned)) {
                mini_copy_call(30, offset, r, bytes);
                word = bytes;
            } else if (align >= 4 && !unaligned) {
                for (; bytes - word >= 4; word += 4) {
                    mini_imm(MINI_LOAD, 15, r, word);
                    mini_imm(MINI_STORE, 15, 30, offset + word);
                }
            }
            for (; word < bytes; ++word) {
                mini_imm(MINI_LOADUB, 15, r, word);
                mini_imm(MINI_STOREB, 15, 30, offset + word);
            }
            for (; word < arg_size; ++word)
                mini_imm(MINI_STOREB, 0, 30, offset + word);
        } else {
            r = mini_hw(gv(RC_INT));
            mini_imm(MINI_STORE, r, 30, offset);
            if (arg_size == 8)
                mini_imm(MINI_STORE, mini_hw(vtop->r2), 30, offset + 4);
        }
        vpop();
    }
    tcc_free(offsets);
    if (!direct) {
        int r;
        vtop->type.t = VT_PTR;
        r = mini_hw(gv(RC_INT));
        target = 15;
        o(mini_encode_add(target, r, 0));
    }
    for (i = 0; i < size && i < 16; i += 4)
        mini_imm(MINI_LOAD, i / 4 + 1, 30, i);
    if (direct)
        mini_direct_call(vtop);
    else
        mini_imm(MINI_JALR, 31, target, 0);
    if (area > 16)
        mini_imm(MINI_ADDI, 30, 30, area);
    vpop();
}

static int mini_is_int_constant(SValue *value)
{
    return (value->r & (VT_VALMASK | VT_LVAL | VT_SYM)) == VT_CONST;
}

static int mini_immediate_op(int op)
{
    enum MiniOpcode imm_op = 0, shift = 0;
    uint32_t value = vtop->c.i;
    int64_t addend = (int32_t)value;
    int a, dst;
    int compare = (op >= TOK_ULT && op <= TOK_UGT) || (op >= TOK_LT && op <= TOK_GT);

    switch (op) {
    case '-': addend = -addend; /* fall through */
    case '+':
        if (addend < INT16_MIN || addend > INT16_MAX)
            return 0;
        imm_op = MINI_ADDI;
        value = (uint32_t)addend;
        break;
    case '&': imm_op = MINI_ANDI; break;
    case '|': imm_op = MINI_ORI; break;
    case '^': imm_op = MINI_XORI; break;
    case TOK_SHL: shift = MINI_SHL; break;
    case TOK_SHR: shift = MINI_SHR; break;
    case TOK_SAR: shift = MINI_SAR; break;
    default:
        if (!compare || (value && (op != TOK_EQ && op != TOK_NE)))
            return 0;
        if (value)
            imm_op = MINI_XORI;
        break;
    }
    if ((imm_op && imm_op != MINI_ADDI && value > UINT16_MAX) || (shift && value > 31))
        return 0;

    --vtop; /* the constant has no register or pending jumps */
    a = mini_hw(gv(RC_INT));
    dst = a;
    if (imm_op || shift) {
        /* The left operand can share its register with another live value,
           such as the selector used for later cases of a switch. */
        --vtop;
        dst = get_reg(RC_INT) + 1;
        ++vtop;
        vtop->r = dst - 1;
    }
    if (imm_op)
        o(mini_encode_imm(imm_op, dst, a, (int16_t)value));
    else if (shift)
        o(mini_encode_reg(shift, dst, a, value) | (1u << 10));
    if (compare) {
        vset_VT_CMP(op);
        vtop->cmp_r = dst; /* Compare the register with R0. */
    }
    return 1;
}

static uint32_t mini_word_at(int pc)
{
    const unsigned char *p = cur_text_section->data + pc;
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* A frame-resident index scaled for an array of rows. The symbol pair
   overwrites the stride register immediately after this sequence. */
static int mini_row_index(int end, unsigned index, unsigned scale,
                          uint16_t *slot, uint32_t *stride)
{
    uint32_t word;
    int start;
    if (end - 8 < mini_row_start)
        return -1;
    word = mini_word_at(end - 4);
    if ((word & ~(31u << 11)) == (mini_encode_reg(MINI_SHL, index, index, 0) | (1u << 10))) {
        *stride = 1u << ((word >> 11) & 31);
        start = end - 8;
    } else {
        if (end - 12 < mini_row_start ||
            word != mini_encode_reg(MINI_MUL, index, index, scale))
            return -1;
        word = mini_word_at(end - 8);
        if ((word & 0xffff0000u) != mini_prefix(MINI_MOVI, scale, 0))
            return -1;
        *stride = (uint32_t)(int32_t)(int16_t)word;
        start = end - 12;
    }
    word = mini_word_at(start);
    if ((word & 0xffff0000u) != mini_prefix(MINI_LOAD, index, 29))
        return -1;
    *slot = word;
    return start;
}

/* Fold adjacent calculations of symbol + index * stride in the emitter.
   The first address must still be live, possibly with a member offset.
   Nothing between the two calculations can store, call, or be a jump target. */
static int mini_reuse_row(unsigned dst, unsigned scaled, unsigned symbol)
{
    Section *reloc = cur_text_section->reloc;
    ElfW_Rel *rel;
    SValue *p;
    uint32_t hi, lo, word, old_stride, new_stride;
    uint16_t old_slot, new_slot;
    unsigned first, first_symbol, first_index, base;
    int second, first_pair, adjust = 0;
    if (nocode_wanted || debug_modes || mini_has_volatile_access || !reloc ||
        reloc->data_offset < 2 * sizeof(*rel) || ind - 8 < mini_row_start)
        return 0;
    rel = (ElfW_Rel *)(reloc->data + reloc->data_offset) - 2;
    if (rel[1].r_offset != ind - 8 || rel[0].r_info != rel[1].r_info ||
        ELFW(R_TYPE)(rel[1].r_info) != R_MINI_ADDR32)
        return 0;
    hi = mini_word_at(ind - 8);
    lo = mini_word_at(ind - 4);
    if ((hi & 0xffff0000u) != mini_prefix(MINI_MOVHI, symbol, 0) ||
        (lo & 0xffff0000u) != mini_prefix(MINI_ORI, symbol, symbol))
        return 0;
    second = mini_row_index(ind - 8, scaled, symbol, &new_slot, &new_stride);
    first_pair = rel[0].r_offset;
    if (second < 0 || first_pair < mini_row_start ||
        (second != first_pair + 12 && second != first_pair + 16))
        return 0;
    word = mini_word_at(first_pair + 8);
    first = (word >> 21) & 31;
    first_symbol = (word >> 16) & 31;
    first_index = (word >> 11) & 31;
    if (word != mini_encode_add(first, first_symbol, first_index) ||
        mini_word_at(first_pair) != (mini_prefix(MINI_MOVHI, first_symbol, 0) | (uint16_t)hi) ||
        mini_word_at(first_pair + 4) !=
            (mini_prefix(MINI_ORI, first_symbol, first_symbol) | (uint16_t)lo) ||
        mini_row_index(first_pair, first_index, first_symbol, &old_slot, &old_stride) < 0 ||
        old_slot != new_slot || old_stride != new_stride)
        return 0;
    base = first;
    if (second == first_pair + 16) {
        word = mini_word_at(first_pair + 12);
        base = (word >> 21) & 31;
        if ((word & 0xffff0000u) != mini_prefix(MINI_ADDI, base, first))
            return 0;
        adjust = -(int16_t)word;
        if (adjust > INT16_MAX)
            return 0;
    }
    if (!base || base == scaled || base == symbol)
        return 0;
    /* Except for the two consumed operands, none of the expression stack
       may depend on the registers whose definitions we are about to drop. */
    for (p = vstack; p < vtop; ++p) {
        unsigned reg = p->r & VT_VALMASK;
        if ((reg < NB_REGS && (mini_hw(reg) == scaled || mini_hw(reg) == symbol)) ||
            (p->r2 < NB_REGS && (mini_hw(p->r2) == scaled || mini_hw(p->r2) == symbol)))
            return 0;
    }
    ind = second;
    reloc->data_offset -= sizeof(*rel);
    if (adjust)
        mini_imm(MINI_ADDI, dst, base, adjust);
    else if (dst != base)
        o(mini_encode_add(dst, base, 0));
    return 1;
}

ST_FUNC void gen_opi(int op)
{
    unsigned a, b, dst;
    enum MiniOpcode arithmetic = 0;
    if (mini_is_int_constant(vtop) && mini_immediate_op(op))
        return;
    switch (op) {
    case '+': arithmetic = MINI_ADD; break;
    case '-': arithmetic = MINI_SUB; break;
    case '*': arithmetic = MINI_MUL; break;
    case '/': case TOK_PDIV: arithmetic = MINI_DIV; break;
    case TOK_UDIV: arithmetic = MINI_DIVU; break;
    case '%': arithmetic = MINI_REM; break;
    case TOK_UMOD: arithmetic = MINI_REMU; break;
    case '&': arithmetic = MINI_AND; break;
    case '|': arithmetic = MINI_OR; break;
    case '^': arithmetic = MINI_XOR; break;
    case TOK_SHL: arithmetic = MINI_SHL; break;
    case TOK_SHR: arithmetic = MINI_SHR; break;
    case TOK_SAR: arithmetic = MINI_SAR; break;
    case TOK_ADDC1: case TOK_ADDC2: arithmetic = MINI_ADD; break;
    case TOK_SUBC1: case TOK_SUBC2: arithmetic = MINI_SUB; break;
    case TOK_UMULL: arithmetic = MINI_MUL; break;
    }
    if (!arithmetic &&
        !(op >= TOK_ULT && op <= TOK_UGT) && !(op >= TOK_LT && op <= TOK_GT))
        tcc_error("MiniISA: unsupported integer operation");
    gv2(RC_INT, RC_INT);
    a = mini_hw(vtop[-1].r);
    b = mini_hw(vtop->r);
    if (arithmetic) {
        vtop -= 2;
        /* Keep a running bit mask in its preserved register when possible. */
        if (arithmetic == MINI_OR && a == MINI_SAVED_HW) {
            SValue *p;
            for (p = vstack; p <= vtop; ++p)
                if ((p->r & VT_VALMASK) == MINI_SAVED || p->r2 == MINI_SAVED)
                    break;
            dst = p > vtop ? MINI_SAVED_HW : get_reg(RC_INT) + 1;
        } else {
            dst = get_reg(RC_INT) + 1;
        }
        ++vtop;
        vtop->r = dst == MINI_SAVED_HW ? MINI_SAVED : dst - 1;
        if (op == TOK_UMULL) {
            /* Signed MULHI plus both corrections yields unsigned MULHI. */
            o(mini_encode_reg(MINI_MULHI, 14, a, b));
            o(mini_encode_reg(MINI_SAR, 15, a, 31) | (1u << 10));
            o(mini_encode_reg(MINI_AND, 15, 15, b));
            o(mini_encode_reg(MINI_ADD, 14, 14, 15));
            o(mini_encode_reg(MINI_SAR, 15, b, 31) | (1u << 10));
            o(mini_encode_reg(MINI_AND, 15, 15, a));
            o(mini_encode_reg(MINI_ADD, 14, 14, 15));
            o(mini_encode_reg(MINI_MUL, dst, a, b));
            vtop->r2 = get_reg(RC_INT);
            o(mini_encode_add(mini_hw(vtop->r2), 14, 0));
        } else if (op == TOK_ADDC1) {
            o(mini_encode_reg(MINI_ADD, 15, a, b));
            o(mini_encode_reg(MINI_SLTU, 14, 15, a));
            o(mini_encode_add(dst, 15, 0));
        } else {
            if (op == TOK_SUBC1)
                o(mini_encode_reg(MINI_SLTU, 14, a, b));
            if (op != '+' || !mini_reuse_row(dst, b, a))
                o(mini_encode_reg(arithmetic, dst, a, b));
            if (op == TOK_ADDC2 || op == TOK_SUBC2)
                o(mini_encode_reg(arithmetic, dst, dst, 14));
        }
    } else {
        --vtop;
        vset_VT_CMP(op);
        vtop->cmp_r = a | (b << 8);
    }
}

/* Jump lists use one-based indices, with zero denoting an empty list.
   The pending branch word retains its opcode and registers until patched. */
struct MiniJump {
    uint32_t instruction;
    int pc, next;
};

ST_FUNC void gsym_addr(int t, int a)
{
    if (t && a >= mini_row_start && a <= ind)
        mini_row_start = ind;
    while (t) {
        struct MiniJump *jump = &tcc_state->mini_jumps[t - 1];
        int64_t delta = (int64_t)a - jump->pc - 4;
        int64_t words = delta / 4;
        if (delta % 4 || words < INT16_MIN || words > INT16_MAX)
            tcc_error("MiniISA: jump out of range");
        mini_write_word(cur_text_section->data + jump->pc, jump->instruction | (uint16_t)words);
        t = jump->next;
    }
}

static int mini_pending_jump(uint32_t instruction, int next)
{
    TCCState *s = tcc_state;
    struct MiniJump *jump;
    if (nocode_wanted)
        return next;
    if (s->mini_jump_count == s->mini_jump_capacity) {
        s->mini_jump_capacity = s->mini_jump_capacity ? s->mini_jump_capacity * 2 : 32;
        s->mini_jumps = tcc_realloc(s->mini_jumps, s->mini_jump_capacity * sizeof(*jump));
    }
    jump = &s->mini_jumps[s->mini_jump_count++];
    jump->instruction = instruction;
    jump->next = next;
    jump->pc = ind;
    o(instruction);
    return s->mini_jump_count;
}

ST_FUNC int gjmp(int t) { return mini_pending_jump(mini_prefix(MINI_JAL, 0, 0), t); }
ST_FUNC void gjmp_addr(int a) { gsym_addr(gjmp(0), a); }
ST_FUNC int gjmp_append(int n, int t)
{
    int p = n;
    if (!p)
        return t;
    while (tcc_state->mini_jumps[p - 1].next)
        p = tcc_state->mini_jumps[p - 1].next;
    tcc_state->mini_jumps[p - 1].next = t;
    return n;
}
ST_FUNC void gen_fill_nops(int bytes)
{
    while (bytes >= 4) {
        o(mini_encode_add(0, 0, 0));
        bytes -= 4;
    }
}
ST_FUNC int gjmp_cond(int op, int t)
{
    unsigned a = vtop->cmp_r & 255;
    unsigned b = (vtop->cmp_r >> 8) & 255;
    enum MiniOpcode branch;
    switch (op) {
    case TOK_EQ: branch = MINI_BEQ; break;
    case TOK_NE: branch = MINI_BNE; break;
    case TOK_LT: branch = MINI_BLT; break;
    case TOK_GE: branch = MINI_BGE; break;
    case TOK_LE: branch = MINI_BGE; goto swap;
    case TOK_GT: branch = MINI_BLT; goto swap;
    case TOK_ULT: branch = MINI_BLTU; break;
    case TOK_UGE: branch = MINI_BGEU; break;
    case TOK_ULE: branch = MINI_BGEU; goto swap;
    case TOK_UGT: branch = MINI_BLTU; goto swap;
    default: tcc_error("MiniISA: unsupported branch comparison"); return t;
    }
    return mini_pending_jump(mini_prefix(branch, a, b), t);
swap:
    return mini_pending_jump(mini_prefix(branch, b, a), t);
}
ST_FUNC int gfunc_sret(CType *vt, int variadic, CType *ret, int *align, int *regsize)
{
    return 0; /* caller supplies a hidden pointer in the first argument slot */
}

ST_FUNC void gen_struct_copy(int size)
{
    unsigned dst, src;
    int offset = 0;
    /* R29 is word-aligned. Check actual stack offsets, since a nested
       member of a packed struct can have a weaker alignment than its type. */
    int word_aligned =
        (vtop[-1].r & (VT_VALMASK | VT_LVAL | VT_SYM)) == VT_LOCAL &&
        (vtop->r & (VT_VALMASK | VT_LVAL | VT_SYM)) == VT_LOCAL &&
        !((vtop[-1].c.i | vtop->c.i) & 3);
    gv2(RC_INT, RC_INT);
    dst = mini_hw(vtop[-1].r);
    src = mini_hw(vtop->r);
    if (mini_use_copy_helper(size, word_aligned)) {
        mini_copy_call(dst, 0, src, size);
        offset = size;
    } else if (word_aligned) {
        for (; size - offset >= 4; offset += 4) {
            mini_imm(MINI_LOAD, 15, src, offset);
            mini_imm(MINI_STORE, 15, dst, offset);
        }
    }
    for (; offset < size; ++offset) {
        mini_imm(MINI_LOADUB, 15, src, offset);
        mini_imm(MINI_STOREB, 15, dst, offset);
    }
    vpop();
    vpop();
}
static void mini_soft_call(const char *name, int args, int result)
{
    vpush_helper_func(tok_alloc(name, strlen(name))->tok);
    vrott(args + 1);
    gfunc_call(args);
    vpushi(0);
    vtop->type.t = result;
    vtop->r = REG_IRET;
    if (mini_wide(result))
        vtop->r2 = REG_IRE2;
}

ST_FUNC void gen_opf(int op)
{
    int result = vtop->type.t & VT_BTYPE;
    int single = result == VT_FLOAT;
    const char *name;
    if (op == TOK_NEG) {
        int r = gv(RC_FLOAT);
        if (!single)
            r = vtop->r2;
        save_reg_upstack(r, 1);
        mini_constant(15, 0x80000000u);
        o(mini_encode_reg(MINI_XOR, mini_hw(r), mini_hw(r), 15));
        return;
    }
    switch (op) {
    case '+': name = single ? "__addsf3" : "__adddf3"; break;
    case '-': name = single ? "__subsf3" : "__subdf3"; break;
    case '*': name = single ? "__mulsf3" : "__muldf3"; break;
    case '/': name = single ? "__divsf3" : "__divdf3"; break;
    case TOK_EQ: name = single ? "__eqsf2" : "__eqdf2"; break;
    case TOK_NE: name = single ? "__nesf2" : "__nedf2"; break;
    case TOK_LT: name = single ? "__ltsf2" : "__ltdf2"; break;
    case TOK_LE: name = single ? "__lesf2" : "__ledf2"; break;
    case TOK_GT: name = single ? "__gtsf2" : "__gtdf2"; break;
    case TOK_GE: name = single ? "__gesf2" : "__gedf2"; break;
    default: tcc_error("MiniISA: unsupported floating operation"); return;
    }
    if (op >= TOK_EQ && op <= TOK_GT) {
        mini_soft_call(name, 2, VT_INT);
        vset_VT_CMP(op);
        vtop->cmp_r = 1;
    } else {
        mini_soft_call(name, 2, result);
    }
}

ST_FUNC void gen_cvt_ftoi(int t)
{
    int single = (vtop->type.t & VT_BTYPE) == VT_FLOAT;
    int wide = (t & VT_BTYPE) == VT_LLONG;
    int unsigned_word = !wide && (t & VT_UNSIGNED);
    const char *name = (wide || unsigned_word)
        ? (single ? "__fixsfdi" : "__fixdfdi")
        : (single ? "__fixsfsi" : "__fixdfsi");
    mini_soft_call(name, 1, wide ? VT_LLONG : VT_INT);
    vtop->type.t = t;
}

ST_FUNC void gen_cvt_itof(int t)
{
    int source = vtop->type.t;
    int single = (t & VT_BTYPE) == VT_FLOAT;
    int wide = (source & VT_BTYPE) == VT_LLONG;
    if (!wide && (source & VT_UNSIGNED) && (source & VT_BTYPE) == VT_INT) {
        gv(RC_INT);
        vtop->r2 = get_reg(RC_INT);
        mini_imm(MINI_MOVI, mini_hw(vtop->r2), 0, 0);
        wide = 1;
    } else if (!wide && (source & VT_BTYPE) != VT_INT) {
        gv(RC_INT);
    }
    vtop->type.t = wide ? VT_LLONG : VT_INT;
    mini_soft_call(wide ? (single ? "__floatdisf" : "__floatdidf")
                        : (single ? "__floatsisf" : "__floatsidf"), 1, t);
}

ST_FUNC void gen_cvt_ftof(int t)
{
    int src_single = (vtop->type.t & VT_BTYPE) == VT_FLOAT;
    int dst_single = (t & VT_BTYPE) == VT_FLOAT;
    if (src_single != dst_single)
        mini_soft_call(src_single ? "__extendsfdf2" : "__truncdfsf2", 1, t);
    else
        vtop->type.t = t;
}
ST_FUNC void ggoto(void) { tcc_error("MiniISA: computed goto"); }
ST_FUNC void gen_vla_sp_save(int addr) { tcc_error("MiniISA: variable length array"); }
ST_FUNC void gen_vla_sp_restore(int addr) { tcc_error("MiniISA: variable length array"); }
ST_FUNC void gen_vla_alloc(CType *type, int align) { tcc_error("MiniISA: variable length array"); }
#endif
#endif
