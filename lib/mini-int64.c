/* Freestanding helpers used by TinyCC's 32-bit MiniISA target. */
typedef unsigned long long U64;
typedef unsigned int U32;

typedef union {
    U64 value;
    struct {
        U32 lo, hi;
    } word;
} Words;

long long __ashldi3(long long value, int shift)
{
    Words w;
    w.value = value;
    if (shift >= 32) {
        w.word.hi = w.word.lo << (shift - 32);
        w.word.lo = 0;
    } else if (shift) {
        w.word.hi = (w.word.hi << shift) | (w.word.lo >> (32 - shift));
        w.word.lo <<= shift;
    }
    return w.value;
}

U64 __lshrdi3(U64 value, int shift)
{
    Words w;
    w.value = value;
    if (shift >= 32) {
        w.word.lo = w.word.hi >> (shift - 32);
        w.word.hi = 0;
    } else if (shift) {
        w.word.lo = (w.word.lo >> shift) | (w.word.hi << (32 - shift));
        w.word.hi >>= shift;
    }
    return w.value;
}

long long __ashrdi3(long long value, int shift)
{
    Words w;
    w.value = value;
    if (shift >= 32) {
        w.word.lo = (int)w.word.hi >> (shift - 32);
        w.word.hi = (int)w.word.hi >> 31;
    } else if (shift) {
        w.word.lo = (w.word.lo >> shift) | (w.word.hi << (32 - shift));
        w.word.hi = (int)w.word.hi >> shift;
    }
    return w.value;
}

