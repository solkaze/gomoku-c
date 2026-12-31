#ifndef UINT256_H
#define UINT256_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __AVX2__
#include <immintrin.h>
#endif

// 符号なし256bit整数 (limb[0]が最下位)
// AVX2が有効ならSIMD命令、無効なら64bit×4の通常演算を使う
typedef struct {
    _Alignas(32) uint64_t limb[4];
} UInt256;

static inline bool u256Test(const UInt256* a, int index) {
    return (a->limb[index >> 6] >> (index & 63)) & 1;
}

static inline void u256Set(UInt256* a, int index) {
    a->limb[index >> 6] |= 1ULL << (index & 63);
}

static inline void u256Reset(UInt256* a, int index) {
    a->limb[index >> 6] &= ~(1ULL << (index & 63));
}

static inline bool u256IsZero(UInt256 a) {
    return (a.limb[0] | a.limb[1] | a.limb[2] | a.limb[3]) == 0;
}

// 立っているビットの数
static inline int u256Count(UInt256 a) {
    return __builtin_popcountll(a.limb[0]) + __builtin_popcountll(a.limb[1]) + __builtin_popcountll(a.limb[2]) +
           __builtin_popcountll(a.limb[3]);
}

#ifdef __AVX2__

static inline __m256i u256Load(const UInt256* a) {
    return _mm256_load_si256((const __m256i*)a->limb);
}

static inline UInt256 u256Store(__m256i v) {
    UInt256 r;
    _mm256_store_si256((__m256i*)r.limb, v);
    return r;
}

static inline UInt256 u256And(UInt256 a, UInt256 b) {
    return u256Store(_mm256_and_si256(u256Load(&a), u256Load(&b)));
}

static inline UInt256 u256Or(UInt256 a, UInt256 b) {
    return u256Store(_mm256_or_si256(u256Load(&a), u256Load(&b)));
}

static inline UInt256 u256Xor(UInt256 a, UInt256 b) {
    return u256Store(_mm256_xor_si256(u256Load(&a), u256Load(&b)));
}

// a & ~b
static inline UInt256 u256AndNot(UInt256 a, UInt256 b) {
    return u256Store(_mm256_andnot_si256(u256Load(&b), u256Load(&a)));
}

// 256bit全体の左シフト (0 < n < 64)
static inline UInt256 u256ShiftLeft(UInt256 a, int n) {
    const __m256i v = u256Load(&a);
    // 1つ下位の64bitからあふれるビットを繰り上げる
    const __m256i lower = _mm256_blend_epi32(_mm256_permute4x64_epi64(v, 0x90), _mm256_setzero_si256(), 0x03);
    return u256Store(_mm256_or_si256(_mm256_slli_epi64(v, n), _mm256_srli_epi64(lower, 64 - n)));
}

// 256bit全体の右シフト (0 < n < 64)
static inline UInt256 u256ShiftRight(UInt256 a, int n) {
    const __m256i v = u256Load(&a);
    // 1つ上位の64bitからあふれるビットを繰り下げる
    const __m256i upper = _mm256_blend_epi32(_mm256_permute4x64_epi64(v, 0x39), _mm256_setzero_si256(), 0xC0);
    return u256Store(_mm256_or_si256(_mm256_srli_epi64(v, n), _mm256_slli_epi64(upper, 64 - n)));
}

#else

static inline UInt256 u256And(UInt256 a, UInt256 b) {
    for (int i = 0; i < 4; ++i) a.limb[i] &= b.limb[i];
    return a;
}

static inline UInt256 u256Or(UInt256 a, UInt256 b) {
    for (int i = 0; i < 4; ++i) a.limb[i] |= b.limb[i];
    return a;
}

static inline UInt256 u256Xor(UInt256 a, UInt256 b) {
    for (int i = 0; i < 4; ++i) a.limb[i] ^= b.limb[i];
    return a;
}

// a & ~b
static inline UInt256 u256AndNot(UInt256 a, UInt256 b) {
    for (int i = 0; i < 4; ++i) a.limb[i] &= ~b.limb[i];
    return a;
}

// 256bit全体の左シフト (0 < n < 64)
static inline UInt256 u256ShiftLeft(UInt256 a, int n) {
    for (int i = 3; i > 0; --i) a.limb[i] = (a.limb[i] << n) | (a.limb[i - 1] >> (64 - n));
    a.limb[0] <<= n;
    return a;
}

// 256bit全体の右シフト (0 < n < 64)
static inline UInt256 u256ShiftRight(UInt256 a, int n) {
    for (int i = 0; i < 3; ++i) a.limb[i] = (a.limb[i] >> n) | (a.limb[i + 1] << (64 - n));
    a.limb[3] >>= n;
    return a;
}

#endif

#endif
