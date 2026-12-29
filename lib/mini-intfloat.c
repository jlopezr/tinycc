/* Unsigned 64-bit conversions for MiniISA's binary64 runtime. */
typedef unsigned long long U64;

double __floatundidf(U64 value)
{
    unsigned hi = value >> 32;
    unsigned lo = (unsigned)value;
    return (double)hi * 4294967296.0 + (double)lo;
}

U64 __fixunsdfdi(double value)
{
    union {
        double value;
        U64 bits;
    } input;
    U64 fraction;
    int exp;

    input.value = value;
    exp = (int)((input.bits >> 52) & 0x7ff) - 1023;
    if (exp < 0 || (input.bits >> 63)) return 0;
    if (exp >= 64) return (U64)-1;
    fraction = (input.bits & (((U64)1 << 52) - 1)) | ((U64)1 << 52);
    if (exp < 52) return fraction >> (52 - exp);
    return fraction << (exp - 52);
}
