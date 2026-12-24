// Fixed-point numbers for the deterministic simulation.
//
// Every gameplay quantity that is not a whole number (positions, speeds, ranges)
// is a Fixed: a signed 64-bit integer with 16 fractional bits (Q47.16). Integer
// arithmetic gives the same result on every platform and compiler, which is what
// lets a match hosted on macOS re-simulate bit-identically on a Linux server
// (docs/tech-stack-decision.html#consequences-and-risks).
//
// Range: products are computed in 64 bits, so operands of a multiplication must
// stay below about 2^23 (8 million) in magnitude. World coordinates are small
// (tens to hundreds of units), so this is far beyond what the sim needs.
#pragma once

#include <cstdint>

namespace onward {

struct Fixed {
    static constexpr int kFracBits = 16;
    static constexpr std::int64_t kOne = std::int64_t{1} << kFracBits;

    std::int64_t raw = 0;

    static constexpr Fixed from_raw(std::int64_t r) { Fixed f; f.raw = r; return f; }
    static constexpr Fixed from_int(std::int64_t v) { return from_raw(v * kOne); }
    // num / den, rounded toward zero. Used to convert integer inputs such as
    // thousandths ("milli" units from the C API) without touching floats.
    static constexpr Fixed from_ratio(std::int64_t num, std::int64_t den) {
        return from_raw((num * kOne) / den);
    }
    static constexpr Fixed from_milli(std::int64_t milli) { return from_ratio(milli, 1000); }

    // Rounded toward zero. Only for output (C API, telemetry); never feed back into the sim.
    constexpr std::int64_t to_milli() const { return (raw * 1000) / kOne; }
    constexpr std::int64_t to_int() const { return raw / kOne; }
    // Display only. Never use a double as a simulation input.
    constexpr double to_double() const { return static_cast<double>(raw) / static_cast<double>(kOne); }

    friend constexpr Fixed operator+(Fixed a, Fixed b) { return from_raw(a.raw + b.raw); }
    friend constexpr Fixed operator-(Fixed a, Fixed b) { return from_raw(a.raw - b.raw); }
    friend constexpr Fixed operator-(Fixed a) { return from_raw(-a.raw); }
    friend constexpr Fixed operator*(Fixed a, Fixed b) { return from_raw((a.raw * b.raw) / kOne); }
    friend constexpr Fixed operator/(Fixed a, Fixed b) { return from_raw((a.raw * kOne) / b.raw); }
    friend constexpr Fixed operator*(Fixed a, std::int64_t k) { return from_raw(a.raw * k); }
    friend constexpr Fixed operator/(Fixed a, std::int64_t k) { return from_raw(a.raw / k); }

    Fixed& operator+=(Fixed b) { raw += b.raw; return *this; }
    Fixed& operator-=(Fixed b) { raw -= b.raw; return *this; }

    friend constexpr bool operator==(Fixed a, Fixed b) { return a.raw == b.raw; }
    friend constexpr bool operator!=(Fixed a, Fixed b) { return a.raw != b.raw; }
    friend constexpr bool operator<(Fixed a, Fixed b) { return a.raw < b.raw; }
    friend constexpr bool operator<=(Fixed a, Fixed b) { return a.raw <= b.raw; }
    friend constexpr bool operator>(Fixed a, Fixed b) { return a.raw > b.raw; }
    friend constexpr bool operator>=(Fixed a, Fixed b) { return a.raw >= b.raw; }
};

// Integer square root (floor) of a non-negative 64-bit value. Bit-by-bit, no floats.
constexpr std::uint64_t isqrt_u64(std::uint64_t n) {
    std::uint64_t result = 0;
    std::uint64_t bit = std::uint64_t{1} << 62;
    while (bit > n) bit >>= 2;
    while (bit != 0) {
        if (n >= result + bit) {
            n -= result + bit;
            result = (result >> 1) + bit;
        } else {
            result >>= 1;
        }
        bit >>= 2;
    }
    return result;
}

// sqrt(x) for x >= 0. sqrt(raw / 2^16) * 2^16 == sqrt(raw * 2^16).
constexpr Fixed fsqrt(Fixed x) {
    if (x.raw <= 0) return Fixed{};
    return Fixed::from_raw(static_cast<std::int64_t>(isqrt_u64(static_cast<std::uint64_t>(x.raw) << Fixed::kFracBits)));
}

struct Vec2 {
    Fixed x;
    Fixed y;

    friend constexpr Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
    friend constexpr Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
    friend constexpr Vec2 operator*(Vec2 a, Fixed k) { return {a.x * k, a.y * k}; }
    friend constexpr bool operator==(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }
    Vec2& operator+=(Vec2 b) { x += b.x; y += b.y; return *this; }
};

constexpr Fixed length_sq(Vec2 v) { return v.x * v.x + v.y * v.y; }
constexpr Fixed length(Vec2 v) { return fsqrt(length_sq(v)); }

// Moves `from` toward `to` by at most `max_step`. Returns `to` exactly when within reach,
// so arrival checks can compare positions for equality.
constexpr Vec2 step_toward(Vec2 from, Vec2 to, Fixed max_step) {
    Vec2 d = to - from;
    Fixed dist = length(d);
    if (dist <= max_step || dist.raw == 0) return to;
    return {from.x + d.x * max_step / dist, from.y + d.y * max_step / dist};
}

}  // namespace onward
