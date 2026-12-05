// Unit tests for BitVectorValue division, remainder and power (udiv/sdiv/umod/smod/pow).
//
// Narrow cases check against C++ integer semantics (truncating division, the remainder takes
// the dividend's sign, IEEE 1800-2023 Table 11-4 for **); wide cases (> 64 bits) check the
// division identities and agree with the native 64-bit path on zero-extended operands.

#include "util/bit_vector_value.h"

#include <cstdint>
#include <exception>
#include <functional>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mate;

namespace {

struct TestFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void require(bool condition, const std::string& message) {
    if (!condition) throw TestFailure(message);
}

BitVectorValue s8(int64_t v) { return BitVectorValue::fromI64(v, 8, true); }
BitVectorValue u8(uint64_t v) { return BitVectorValue::fromU64(v, 8, false); }

int64_t asSigned(const BitVectorValue& v) { return v.toInt64("test"); }

template <typename F>
bool throwsDomainError(F&& f) {
    try {
        f();
    } catch (const std::domain_error&) {
        return true;
    }
    return false;
}

void unsignedNarrow() {
    for (uint64_t a = 0; a < 256; a += 7) {
        for (uint64_t b = 1; b < 256; b += 5) {
            require(u8(a).udiv(u8(b)).lowU64() == a / b, "udiv " + std::to_string(a) + "/" + std::to_string(b));
            require(u8(a).umod(u8(b)).lowU64() == a % b, "umod " + std::to_string(a) + "%" + std::to_string(b));
        }
    }
    require(!u8(7).udiv(u8(2)).isSigned(), "udiv result is unsigned");
}

void signedNarrow() {
    for (int64_t a = -128; a < 128; a += 3) {
        for (int64_t b = -128; b < 128; b += 7) {
            if (b == 0) continue;
            int64_t q = a / b;
            int64_t r = a % b;
            q = static_cast<int8_t>(static_cast<uint8_t>(q));  // -128 / -1 wraps
            const BitVectorValue gotQ = s8(a).sdiv(s8(b));
            const BitVectorValue gotR = s8(a).smod(s8(b));
            require(gotQ.isSigned() && gotR.isSigned(), "sdiv/smod results are signed");
            require(asSigned(gotQ) == q,
                    "sdiv " + std::to_string(a) + "/" + std::to_string(b) + " = " +
                        std::to_string(asSigned(gotQ)));
            require(asSigned(gotR) == r, "smod " + std::to_string(a) + "%" + std::to_string(b));
        }
    }
    require(asSigned(s8(-128).sdiv(s8(-1))) == -128, "most negative / -1 wraps");
    require(asSigned(s8(-128).smod(s8(-1))) == 0, "most negative % -1 is 0");
    require(asSigned(s8(-7).smod(s8(2))) == -1, "-7 % 2 is -1");
    require(asSigned(s8(7).smod(s8(-2))) == 1, "7 % -2 is 1");
}

void mixedWidthsExtendByOwnSign() {
    // -1 (4-bit signed) extends to 8'hFF; 2 (8-bit unsigned).
    const BitVectorValue a = BitVectorValue::fromI64(-1, 4, true);
    require(a.udiv(u8(2)).lowU64() == 0x7F, "udiv extends a signed operand by its sign");
    require(a.udiv(u8(2)).width() == 8, "udiv width is the wider operand's");
}

void divideByZero() {
    require(throwsDomainError([] { (void)u8(5).udiv(u8(0)); }), "udiv by zero");
    require(throwsDomainError([] { (void)u8(5).umod(u8(0)); }), "umod by zero");
    require(throwsDomainError([] { (void)s8(-5).sdiv(s8(0)); }), "sdiv by zero");
    require(throwsDomainError([] { (void)s8(-5).smod(s8(0)); }), "smod by zero");
    const BitVectorValue wide = BitVectorValue::ones(130, false);
    require(throwsDomainError([&] { (void)wide.udiv(BitVectorValue::zero(130, false)); }),
            "wide udiv by zero");
}

void wideUnsignedIdentities() {
    std::mt19937_64 rng(1234);
    for (int width : {65, 100, 128, 130, 200}) {
        for (int i = 0; i < 50; ++i) {
            const BitVectorValue n = BitVectorValue::random(width, false, rng);
            BitVectorValue d = BitVectorValue::random(width, false, rng);
            if (i % 3 == 0) d = d.shr(static_cast<uint64_t>(rng() % width), false);
            if (d.isZero()) d = BitVectorValue::fromU64(3, width, false);
            const BitVectorValue q = n.udiv(d);
            const BitVectorValue r = n.umod(d);
            require(r.unsignedLt(d), "wide umod is below the divisor");
            require(q.mul(d).add(r).eq(n), "wide q*d + r == n at width " + std::to_string(width));
        }
    }
}

void wideMatchesNative() {
    std::mt19937_64 rng(99);
    for (int i = 0; i < 200; ++i) {
        const uint64_t a = rng();
        uint64_t b = rng() >> (rng() % 64);
        if (b == 0) b = 1;
        const BitVectorValue wa = BitVectorValue::fromU64(a, 100, false);
        const BitVectorValue wb = BitVectorValue::fromU64(b, 100, false);
        require(wa.udiv(wb).lowU64() == a / b, "wide udiv matches native");
        require(wa.umod(wb).lowU64() == a % b, "wide umod matches native");
        const BitVectorValue na = BitVectorValue::fromU64(a, 64, false);
        const BitVectorValue nb = BitVectorValue::fromU64(b, 64, false);
        require(na.udiv(nb).lowU64() == a / b, "64-bit udiv");
    }
}

void wideSigned() {
    std::mt19937_64 rng(7);
    for (int i = 0; i < 100; ++i) {
        const int64_t a = static_cast<int64_t>(rng());
        int64_t b = static_cast<int64_t>(rng()) >> (rng() % 63);
        if (b == 0) b = -3;
        if (a == INT64_MIN && b == -1) continue;
        const BitVectorValue wa = BitVectorValue::fromI64(a, 64, true).resized(96, true);
        const BitVectorValue wb = BitVectorValue::fromI64(b, 64, true).resized(96, true);
        require(wa.sdiv(wb).resized(64, true).toInt64("q") == a / b, "wide sdiv");
        require(wa.smod(wb).resized(64, true).toInt64("r") == a % b, "wide smod");
        require(wa.sdiv(wb).getBit(95) == (a / b < 0), "wide sdiv sign bit");
    }
    // The most negative 96-bit value divided by -1 wraps to itself.
    BitVectorValue minValue = BitVectorValue::zero(96, true);
    minValue.setBit(95, true);
    require(minValue.sdiv(BitVectorValue::ones(96, true)).eq(minValue), "wide min / -1 wraps");
}

void power() {
    require(u8(3).pow(BitVectorValue::fromU64(4, 32, false)).lowU64() == 81, "3**4");
    require(u8(2).pow(BitVectorValue::fromU64(10, 32, false)).isZero(), "2**10 wraps at 8 bits");
    require(u8(0).pow(BitVectorValue::zero(32, true)).lowU64() == 1, "0**0 is 1");
    require(asSigned(s8(-1).pow(BitVectorValue::fromI64(3, 32, true))) == -1, "(-1)**3");
    require(asSigned(s8(-1).pow(BitVectorValue::fromI64(-3, 32, true))) == -1, "(-1)**-3");
    require(asSigned(s8(-1).pow(BitVectorValue::fromI64(-4, 32, true))) == 1, "(-1)**-4");
    require(asSigned(s8(1).pow(BitVectorValue::fromI64(-5, 32, true))) == 1, "1**-5");
    require(s8(2).pow(BitVectorValue::fromI64(-1, 32, true)).isZero(), "2**-1 is 0");
    require(asSigned(s8(-2).pow(BitVectorValue::fromI64(3, 32, true))) == -8, "(-2)**3");
    // An unsigned all-ones base is 255, not -1; an unsigned exponent is never negative.
    require(u8(0xFF).pow(BitVectorValue::fromI64(-1, 32, true)).isZero(), "8'hFF ** -1 is 0");
    require(u8(0xFF).pow(BitVectorValue::fromU64(0xFFFFFFFF, 32, false)).lowU64() == 0xFF,
            "8'hFF ** 32'hFFFFFFFF");
    require(throwsDomainError([] { (void)s8(0).pow(BitVectorValue::fromI64(-1, 32, true)); }),
            "0 ** -1 is x");
    require(s8(-3).pow(BitVectorValue::fromU64(2, 8, false)).isSigned(), "pow keeps base sign");
    // Wide: 3**100 mod 2^130 equals 100 repeated multiplications.
    const BitVectorValue three = BitVectorValue::fromU64(3, 130, false);
    BitVectorValue expected = BitVectorValue::fromU64(1, 130, false);
    for (int i = 0; i < 100; ++i) expected = expected.mul(three);
    require(three.pow(BitVectorValue::fromU64(100, 32, false)).eq(expected), "wide 3**100");
    const BitVectorValue wideOne = BitVectorValue::fromU64(1, 128, false).shl(100);
    require(BitVectorValue::fromU64(2, 128, false).pow(BitVectorValue::fromU64(100, 32, false)).eq(wideOne),
            "2**100 at 128 bits");
}

void decimalString() {
    require(u8(0).toDecimalString() == "0", "0");
    require(u8(255).toDecimalString() == "255", "8'd255");
    require(s8(-1).toDecimalString() == "-1", "8'sd-1");
    require(s8(-128).toDecimalString() == "-128", "most negative 8-bit");
    require(BitVectorValue::ones(64, false).toDecimalString() == "18446744073709551615", "2^64-1");
    require(BitVectorValue::fromU64(1, 71, false).shl(70).toDecimalString() ==
                "1180591620717411303424", "2^70");
    require(BitVectorValue::fromU64(1, 128, false).shl(127).resized(128, true).toDecimalString() ==
                "-170141183460469231731687303715884105728", "most negative 128-bit");
}

}  // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"unsigned_narrow", unsignedNarrow},
        {"signed_narrow", signedNarrow},
        {"mixed_widths_extend_by_own_sign", mixedWidthsExtendByOwnSign},
        {"divide_by_zero", divideByZero},
        {"wide_unsigned_identities", wideUnsignedIdentities},
        {"wide_matches_native", wideMatchesNative},
        {"wide_signed", wideSigned},
        {"power", power},
        {"decimal_string", decimalString},
    };
    int failures = 0;
    for (const auto& [name, fn] : tests) {
        try {
            fn();
            std::cout << "PASS " << name << "\n";
        } catch (const std::exception& e) {
            ++failures;
            std::cout << "FAIL " << name << ": " << e.what() << "\n";
        }
    }
    std::cout << (tests.size() - failures) << "/" << tests.size()
              << " bit_vector_value tests passed\n";
    return failures == 0 ? 0 : 1;
}
