#include <doctest/doctest.h>

#include "onward/fixed.hpp"

using onward::Fixed;
using onward::Vec2;

TEST_CASE("integer square root is exact floor") {
    CHECK(onward::isqrt_u64(0) == 0);
    CHECK(onward::isqrt_u64(1) == 1);
    CHECK(onward::isqrt_u64(15) == 3);
    CHECK(onward::isqrt_u64(16) == 4);
    CHECK(onward::isqrt_u64(1ull << 62) == (1ull << 31));
    for (std::uint64_t n = 0; n < 5000; ++n) {
        const std::uint64_t r = onward::isqrt_u64(n);
        CHECK(r * r <= n);
        CHECK((r + 1) * (r + 1) > n);
    }
}

TEST_CASE("fixed-point arithmetic") {
    CHECK(Fixed::from_int(3) * Fixed::from_int(4) == Fixed::from_int(12));
    CHECK(Fixed::from_int(12) / Fixed::from_int(4) == Fixed::from_int(3));
    CHECK(Fixed::from_milli(1500).to_milli() == 1500);
    CHECK(Fixed::from_milli(-250).to_milli() == -250);
    CHECK(onward::fsqrt(Fixed::from_int(9)) == Fixed::from_int(3));
    CHECK(onward::fsqrt(Fixed::from_ratio(1, 4)) == Fixed::from_ratio(1, 2));
    CHECK(onward::length(Vec2{Fixed::from_int(3), Fixed::from_int(4)}) == Fixed::from_int(5));
}

TEST_CASE("step_toward arrives exactly and never overshoots") {
    const Vec2 from{Fixed::from_int(0), Fixed::from_int(0)};
    const Vec2 to{Fixed::from_int(3), Fixed::from_int(4)};
    const Vec2 partial = onward::step_toward(from, to, Fixed::from_int(1));
    CHECK(onward::length(partial - from) <= Fixed::from_int(1));
    CHECK(onward::step_toward(from, to, Fixed::from_int(5)) == to);
    CHECK(onward::step_toward(from, to, Fixed::from_int(50)) == to);
}
