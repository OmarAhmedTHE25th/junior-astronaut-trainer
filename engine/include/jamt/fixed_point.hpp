#pragma once

#include <algorithm>
#include <cstdint>

namespace jamt {

// ============================================================================
// Deterministic Q32.32 Fixed-Point Arithmetic (int64_t)
// Guarantees bit-identical simulation results across x86_64, ARM64, and WASM.
// ============================================================================
using Q32 = int64_t;
__extension__ using I128 = __int128;
__extension__ using U128 = unsigned __int128;

inline constexpr int     kQ32Shift = 32;
inline constexpr Q32     kQ32One   = (static_cast<Q32>(1) << kQ32Shift);
inline constexpr Q32     kQ32Zero  = 0;
inline constexpr Q32     kQ32Hundred = static_cast<Q32>(100) << kQ32Shift;

constexpr Q32 q32_from_int(int32_t v) noexcept {
    return static_cast<Q32>(v) << kQ32Shift;
}

constexpr Q32 q32_from_ratio(int64_t num, int64_t den) noexcept {
    return static_cast<Q32>((static_cast<I128>(num) << kQ32Shift) / den);
}

constexpr Q32 q32_mul(Q32 a, Q32 b) noexcept {
    return static_cast<Q32>((static_cast<I128>(a) * static_cast<I128>(b)) >> kQ32Shift);
}

constexpr Q32 q32_div(Q32 a, Q32 b) noexcept {
    return static_cast<Q32>((static_cast<I128>(a) << kQ32Shift) / b);
}

constexpr Q32 q32_clamp(Q32 v, Q32 lo, Q32 hi) noexcept {
    return std::clamp(v, lo, hi);
}

// Convert Q32.32 to Q16.16 for compact 32-bit wire transport in 64-byte frames
constexpr int32_t q32_to_q16(Q32 v) noexcept {
    return static_cast<int32_t>(v >> 16);
}

constexpr int32_t q32_to_int_round(Q32 v) noexcept {
    constexpr Q32 kHalf = kQ32One >> 1;
    return static_cast<int32_t>((v >= 0 ? (v + kHalf) : (v - kHalf)) >> kQ32Shift);
}

// Integer square root for deterministic Q32.32 distance math
constexpr Q32 q32_sqrt(Q32 x) noexcept {
    if (x <= 0) return 0;
    U128 val = static_cast<U128>(x) << kQ32Shift;
    U128 res = 0;
    U128 bit = static_cast<U128>(1) << 126;
    while (bit > val) bit >>= 2;
    while (bit != 0) {
        if (val >= res + bit) {
            val -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return static_cast<Q32>(res);
}

} // namespace jamt
