#pragma once

#include "util/word_ops.h"

#ifdef MATE_FIXED_VALUE_ENABLE_BIT_VECTOR_VALUE_INTEROP
#include "util/bit_vector_value.h"
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <type_traits>

namespace mate {

// Inlining note (measured on ibex_core generated chunks at -O1, July 2026):
// fromWords/copyToWords must stay small enough for -O1's inliner to pick up
// on its own — with a null-check throw edge in their bodies they were left
// out-of-line (16k+ calls in a single chunk object, ~20% slower sim), and
// forcing them inline via always_inline instead cost 1.5-4.7x generated
// compile time. Keep these bodies branch-free; validate buffers at the ABI
// boundary, not here.
//
// The same -O1 inliner constraint motivates the `if constexpr` single-word
// fast paths below: the generic wordops:: helpers take runtime word counts
// and loop, so they stay out-of-line and every 1-bit AND became a function
// call. For kWords == 1 instantiations (the overwhelming majority of
// generated ops) each fast-path body is one or two branch-free expressions,
// which -O1 inlines on its own. Values keep the invariant that bits above
// Width in the top word are zero; fast paths preserve it.

constexpr uint64_t constLowMask(int bits) {
    if (bits <= 0) return 0;
    if (bits >= 64) return ~uint64_t{0};
    return (uint64_t{1} << bits) - 1;
}

// One OR-term of a single-word bit gather (FixedValue::gatherTerms), a
// compile-time constant chosen by the codegen. A shift term contributes
// ((src >> rsh) << lsh) & mask (one of rsh/lsh is zero): every output bit in
// mask reads the source bit at the same distance. A broadcast term
// contributes (0 - ((src >> rsh) & 1)) & mask: one source bit replicated over
// mask (sign extension, {N{x[k]}}). Fields are plain values so the fold in
// gatherTerms constant-folds to shift/and/or instructions.
struct GatherTerm {
    bool broadcast = false;
    int rsh = 0;
    int lsh = 0;
    uint64_t mask = 0;
};

// Output bits in mask read source bit (bit - shift); shift may be negative.
constexpr GatherTerm gatherShift(int shift, uint64_t mask) {
    return GatherTerm{false, shift > 0 ? shift : 0, shift < 0 ? -shift : 0, mask};
}

// Output bits in mask all read source bit src_bit.
constexpr GatherTerm gatherBroadcast(int src_bit, uint64_t mask) {
    return GatherTerm{true, src_bit, 0, mask};
}

// One segment of a multi-word bit gather (FixedValue::gatherSegments): output
// bits [dst, dst+len) read source bits [src, src+len) (run), or all read source
// bit src (broadcast).
struct GatherSegment {
    bool broadcast = false;
    int src = 0;
    int dst = 0;
    int len = 0;
};

constexpr GatherSegment gatherRun(int src, int dst, int len) {
    return GatherSegment{false, src, dst, len};
}

constexpr GatherSegment gatherRepeat(int src_bit, int dst, int len) {
    return GatherSegment{true, src_bit, dst, len};
}

template <int Width, bool Signed = false>
struct FixedValue {
    static_assert(Width > 0, "FixedValue width must be positive");

    static constexpr int width = Width;
    static constexpr bool is_signed = Signed;
    static constexpr size_t kWords = wordops::wordCount(Width);
    // Mask of the valid bits in the top (or only) word.
    static constexpr uint64_t kTopWordMask =
        constLowMask(Width - 64 * (static_cast<int>(kWords) - 1));

    uint64_t w[kWords] = {};

    static FixedValue zero() {
        return FixedValue{};
    }

    static FixedValue ones() {
        FixedValue result;
        wordops::fillOnes(result.w, kWords, Width);
        return result;
    }

    static FixedValue fromU64(uint64_t value) {
        FixedValue result;
        result.w[0] = value;
        result.maskTopWord();
        return result;
    }

    static FixedValue fromI64(int64_t value) {
        return fromU64(static_cast<uint64_t>(value));
    }

    // Precondition (not checked here): `words` points at `nwords` valid
    // words. The generated model calls this on every operand access with
    // pointers the ABI layer built from storage it owns; a per-access check
    // would put a throw edge on every inlined copy.
    static FixedValue fromWords(const uint64_t* words, size_t nwords) {
        FixedValue result;
        const size_t copied = std::min(kWords, nwords);
        for (size_t i = 0; i < copied; ++i) result.w[i] = words[i];
        result.maskTopWord();
        return result;
    }

    // Same unchecked precondition as fromWords.
    void copyToWords(uint64_t* words, size_t nwords) const {
        for (size_t i = 0; i < nwords; ++i) {
            words[i] = i < kWords ? w[i] : 0;
        }
    }

#ifdef MATE_FIXED_VALUE_ENABLE_BIT_VECTOR_VALUE_INTEROP
    static FixedValue fromBitVectorValue(const BitVectorValue& value) {
        if (value.isAggregate()) {
            throw std::invalid_argument("FixedValue cannot convert aggregate BitVectorValue");
        }
        if (value.width() != Width) {
            throw std::invalid_argument("FixedValue BitVectorValue width mismatch");
        }
        FixedValue result;
        for (int bit = 0; bit < Width; ++bit) {
            result.setBit(bit, value.getBit(bit));
        }
        return result;
    }

    BitVectorValue toBitVectorValue() const {
        BitVectorValue result = BitVectorValue::zero(Width, Signed);
        for (int bit = 0; bit < Width; ++bit) {
            if (getBit(bit)) result.setBit(bit, true);
        }
        return result;
    }
#endif

    uint64_t lowU64() const {
        return w[0];
    }

    bool getBit(int bit) const {
        return wordops::getBit(w, kWords, Width, bit);
    }

    void setBit(int bit, bool value) {
        wordops::setBit(w, kWords, Width, bit, value);
    }

    // Direct and branch-free (no wordops::requireBuffer throw edge): the buffer is the
    // fixed member array, and a call here keeps -O1 from inlining fromU64/fromWords.
    void maskTopWord() {
        w[kWords - 1] &= kTopWordMask;
    }

    template <int NewWidth, bool NewSigned = Signed>
    FixedValue<NewWidth, NewSigned> resized() const {
        using Result = FixedValue<NewWidth, NewSigned>;
        Result result;
        if constexpr (NewWidth == Width) {
            for (size_t i = 0; i < kWords; ++i) result.w[i] = w[i];
        } else if constexpr (kWords == 1 && Result::kWords == 1) {
            uint64_t v = w[0];
            // Mirror wordops::resize: extend with the source's top bit only
            // when widening into a signed destination.
            if constexpr (NewSigned && NewWidth > Width) {
                constexpr uint64_t sign_bit = uint64_t{1} << (Width - 1);
                v = (v ^ sign_bit) - sign_bit;
            }
            result.w[0] = v & Result::kTopWordMask;
        } else {
            wordops::resize(result.w, Result::kWords, NewWidth, w, kWords, Width, NewSigned);
        }
        return result;
    }

    // Strided lane gather: lane i, bit j reads source bit Offset+Stride*i+j.
    // All parameters are compile-time constants so the loop unrolls/optimizes.
    template <int64_t Offset, int64_t Stride, int64_t LaneWidth, int64_t LaneCount>
    FixedValue<static_cast<int>(LaneWidth * LaneCount), false> gatherAffine() const {
        using Result = FixedValue<static_cast<int>(LaneWidth * LaneCount), false>;
        Result result;
        if constexpr (kWords == 1 && Result::kWords == 1) {
            constexpr uint64_t lane_mask = constLowMask(static_cast<int>(LaneWidth));
            uint64_t out = 0;
            for (int64_t i = 0; i < LaneCount; ++i) {
                out |= ((w[0] >> (Offset + Stride * i)) & lane_mask) << (LaneWidth * i);
            }
            result.w[0] = out;
        } else {
            for (int64_t i = 0; i < LaneCount; ++i) {
                wordops::copyBits(result.w, Result::kWords, Result::width,
                                  static_cast<int>(LaneWidth * i),
                                  w, kWords, Width,
                                  static_cast<int>(Offset + Stride * i),
                                  static_cast<int>(LaneWidth));
            }
        }
        return result;
    }

    // Single-word bit gather as an OR of constant shift/broadcast terms (see
    // GatherTerm). One branch-free expression, so -O1 inlines and folds it.
    template <int OutWidth, GatherTerm... Terms>
    FixedValue<OutWidth, false> gatherTerms() const {
        using Result = FixedValue<OutWidth, false>;
        static_assert(kWords == 1 && Result::kWords == 1,
                      "gatherTerms: single-word source and result only");
        static_assert(((Terms.rsh >= 0 && Terms.rsh < 64 && Terms.lsh >= 0 && Terms.lsh < 64 &&
                        (Terms.mask & ~Result::kTopWordMask) == 0) && ...),
                      "gatherTerms: term out of range");
        const uint64_t v = w[0];
        Result result;
        result.w[0] = (((Terms.broadcast ? (0 - ((v >> Terms.rsh) & 1))
                                         : ((v >> Terms.rsh) << Terms.lsh)) &
                        Terms.mask) |
                       ... | uint64_t{0});
        return result;
    }

    // Multi-word bit gather by segments (see GatherSegment); correct across
    // word boundaries via wordops, not a fast path.
    template <int OutWidth, GatherSegment... Segs>
    FixedValue<OutWidth, false> gatherSegments() const {
        using Result = FixedValue<OutWidth, false>;
        // Array loops, not folds: clang caps fold expressions at 256 arguments.
        static constexpr GatherSegment kSegs[] = {Segs...};
        static_assert(
            [] {
                for (const GatherSegment& seg : kSegs) {
                    if (!(seg.len > 0 && seg.src >= 0 && seg.dst >= 0 &&
                          seg.dst + seg.len <= OutWidth &&
                          (seg.broadcast ? seg.src < Width : seg.src + seg.len <= Width))) {
                        return false;
                    }
                }
                return true;
            }(),
            "gatherSegments: segment out of range");
        Result result;
        for (const GatherSegment& seg : kSegs) {
            if (seg.broadcast) {
                if (getBit(seg.src)) {
                    wordops::setRangeOnes(result.w, Result::kWords, OutWidth, seg.dst,
                                          seg.dst + seg.len);
                }
            } else {
                wordops::copyBits(result.w, Result::kWords, OutWidth, seg.dst, w, kWords,
                                  Width, seg.src, seg.len);
            }
        }
        return result;
    }

    // Arbitrary bit gather: result bit j = source bit Indices[j].
    template <int OutWidth, int... Indices>
    FixedValue<OutWidth, false> gatherBits() const {
        static_assert(static_cast<size_t>(OutWidth) == sizeof...(Indices),
                      "gatherBits: output width must equal index count");
        static constexpr int kIndices[] = {Indices...};
        // Array loop, not a fold: clang caps fold expressions at 256 arguments.
        static_assert(
            [] {
                for (const int index : kIndices) {
                    if (index < 0 || index >= Width) return false;
                }
                return true;
            }(),
            "gatherBits: index outside source width");
        FixedValue<OutWidth, false> result;
        for (size_t j = 0; j < sizeof...(Indices); ++j) {
            const size_t bit = static_cast<size_t>(kIndices[j]);
            const uint64_t value = (w[bit / 64] >> (bit % 64)) & 1;
            result.w[j / 64] |= value << (j % 64);
        }
        return result;
    }

    template <int High, int Low>
    FixedValue<High - Low + 1, false> slice() const {
        static_assert(High >= Low, "FixedValue slice high must be >= low");
        using Result = FixedValue<High - Low + 1, false>;
        Result result;
        if constexpr (Result::kWords == 1 && High < 64 * static_cast<int>(kWords)) {
            constexpr int low_word = Low / 64;
            constexpr int high_word = High / 64;
            constexpr int shift = Low % 64;
            if constexpr (low_word == high_word) {
                result.w[0] = (w[low_word] >> shift) & Result::kTopWordMask;
            } else {
                result.w[0] = ((w[low_word] >> shift) | (w[high_word] << (64 - shift))) &
                              Result::kTopWordMask;
            }
        } else {
            wordops::slice(result.w, Result::kWords, Result::width, w, kWords, Width, Low);
        }
        return result;
    }

    FixedValue shl(uint64_t amount) const {
        FixedValue result;
        if constexpr (kWords == 1) {
            result.w[0] = amount >= 64 ? 0 : (w[0] << amount) & kTopWordMask;
        } else {
            wordops::shiftLeft(result.w, w, kWords, Width, amount);
        }
        return result;
    }

    FixedValue shr(uint64_t amount, bool arithmetic) const {
        FixedValue result;
        if constexpr (kWords == 1) {
            if (arithmetic) {
                // Sign-extend to 64 bits, arithmetic-shift, re-mask. Clamp the
                // amount to 63: the sign already fills every bit by then, and
                // shifting an int64 by >= 64 is undefined.
                constexpr uint64_t sign_bit = uint64_t{1} << (Width - 1);
                const int64_t extended = static_cast<int64_t>((w[0] ^ sign_bit) - sign_bit);
                result.w[0] =
                    static_cast<uint64_t>(extended >> (amount >= 63 ? 63 : amount)) &
                    kTopWordMask;
            } else {
                result.w[0] = amount >= 64 ? 0 : w[0] >> amount;
            }
        } else {
            wordops::shiftRight(result.w, w, kWords, Width, amount, arithmetic);
        }
        return result;
    }

    FixedValue negated() const {
        FixedValue result;
        if constexpr (kWords == 1) {
            result.w[0] = (0 - w[0]) & kTopWordMask;
        } else {
            wordops::negate(result.w, w, kWords, Width);
        }
        return result;
    }

    FixedValue bitwiseNot() const {
        FixedValue result;
        if constexpr (kWords == 1) {
            result.w[0] = ~w[0] & kTopWordMask;
        } else {
            wordops::bitwiseNot(result.w, w, kWords, Width);
        }
        return result;
    }

    // Binary ops require equal operand widths (the DFG equal-width contract);
    // nothing is extended here, so signedness never changes the result bits.
    template <int RWidth, bool RSigned>
    FixedValue<Width, Signed && RSigned>
    bitwiseAnd(const FixedValue<RWidth, RSigned>& rhs) const {
        static_assert(RWidth == Width, "FixedValue binary ops require equal widths");
        FixedValue<Width, Signed && RSigned> result;
        if constexpr (kWords == 1) {
            result.w[0] = w[0] & rhs.w[0];
        } else {
            wordops::bitwiseAnd(result.w, w, rhs.w, kWords, Width);
        }
        return result;
    }

    template <int RWidth, bool RSigned>
    FixedValue<Width, Signed && RSigned>
    bitwiseOr(const FixedValue<RWidth, RSigned>& rhs) const {
        static_assert(RWidth == Width, "FixedValue binary ops require equal widths");
        FixedValue<Width, Signed && RSigned> result;
        if constexpr (kWords == 1) {
            result.w[0] = w[0] | rhs.w[0];
        } else {
            wordops::bitwiseOr(result.w, w, rhs.w, kWords, Width);
        }
        return result;
    }

    template <int RWidth, bool RSigned>
    FixedValue<Width, Signed && RSigned>
    bitwiseXor(const FixedValue<RWidth, RSigned>& rhs) const {
        static_assert(RWidth == Width, "FixedValue binary ops require equal widths");
        FixedValue<Width, Signed && RSigned> result;
        if constexpr (kWords == 1) {
            result.w[0] = w[0] ^ rhs.w[0];
        } else {
            wordops::bitwiseXor(result.w, w, rhs.w, kWords, Width);
        }
        return result;
    }

    template <int RWidth, bool RSigned>
    FixedValue<Width, Signed && RSigned>
    bitwiseXnor(const FixedValue<RWidth, RSigned>& rhs) const {
        static_assert(RWidth == Width, "FixedValue binary ops require equal widths");
        FixedValue<Width, Signed && RSigned> result;
        if constexpr (kWords == 1) {
            result.w[0] = ~(w[0] ^ rhs.w[0]) & kTopWordMask;
        } else {
            wordops::bitwiseXnor(result.w, w, rhs.w, kWords, Width);
        }
        return result;
    }

    template <int RWidth, bool RSigned>
    FixedValue<Width, Signed && RSigned>
    add(const FixedValue<RWidth, RSigned>& rhs) const {
        static_assert(RWidth == Width, "FixedValue binary ops require equal widths");
        FixedValue<Width, Signed && RSigned> result;
        if constexpr (kWords == 1) {
            result.w[0] = (w[0] + rhs.w[0]) & kTopWordMask;
        } else {
            wordops::add(result.w, w, rhs.w, kWords, Width);
        }
        return result;
    }

    template <int RWidth, bool RSigned>
    FixedValue<Width, Signed && RSigned>
    sub(const FixedValue<RWidth, RSigned>& rhs) const {
        static_assert(RWidth == Width, "FixedValue binary ops require equal widths");
        FixedValue<Width, Signed && RSigned> result;
        if constexpr (kWords == 1) {
            result.w[0] = (w[0] - rhs.w[0]) & kTopWordMask;
        } else {
            wordops::sub(result.w, w, rhs.w, kWords, Width);
        }
        return result;
    }

    template <int RWidth, bool RSigned>
    FixedValue<Width, Signed && RSigned>
    mul(const FixedValue<RWidth, RSigned>& rhs) const {
        static_assert(RWidth == Width, "FixedValue binary ops require equal widths");
        FixedValue<Width, Signed && RSigned> result;
        if constexpr (kWords == 1) {
            result.w[0] = (w[0] * rhs.w[0]) & kTopWordMask;
        } else {
            wordops::mul(result.w, w, rhs.w, kWords, Width);
        }
        return result;
    }

    template <int RWidth, bool RSigned>
    bool eq(const FixedValue<RWidth, RSigned>& rhs) const {
        static_assert(RWidth == Width, "FixedValue binary ops require equal widths");
        if constexpr (kWords == 1) {
            return w[0] == rhs.w[0];
        } else {
            return wordops::eq(w, rhs.w, kWords, Width);
        }
    }

    template <int RWidth, bool RSigned>
    bool unsignedLt(const FixedValue<RWidth, RSigned>& rhs) const {
        static_assert(RWidth == Width, "FixedValue binary ops require equal widths");
        if constexpr (kWords == 1) {
            return w[0] < rhs.w[0];
        } else {
            return wordops::unsignedLt(w, rhs.w, kWords, Width);
        }
    }

    template <int RWidth, bool RSigned>
    bool signedLt(const FixedValue<RWidth, RSigned>& rhs) const {
        static_assert(RWidth == Width, "FixedValue binary ops require equal widths");
        if constexpr (kWords == 1) {
            constexpr uint64_t sign_bit = uint64_t{1} << (Width - 1);
            return static_cast<int64_t>((w[0] ^ sign_bit) - sign_bit) <
                   static_cast<int64_t>((rhs.w[0] ^ sign_bit) - sign_bit);
        } else {
            return wordops::signedLt(w, rhs.w, kWords, Width);
        }
    }

    bool reductionAnd() const {
        if constexpr (kWords == 1) {
            return w[0] == kTopWordMask;
        } else {
            return wordops::reductionAnd(w, kWords, Width);
        }
    }

    bool reductionOr() const {
        if constexpr (kWords == 1) {
            return w[0] != 0;
        } else {
            return wordops::reductionOr(w, kWords, Width);
        }
    }

    bool reductionXor() const {
        if constexpr (kWords == 1) {
            return (std::popcount(w[0]) & 1) != 0;
        } else {
            return wordops::reductionXor(w, kWords, Width);
        }
    }

    // A two-way MUX (generated for a MUX with one case-label group plus a default).
    // Single-word values select branch-free with a mask; both arms are already
    // evaluated (generated arms are eager), so nothing is lost by reading both.
    static FixedValue select(bool cond, const FixedValue& if_true, const FixedValue& if_false) {
        if constexpr (kWords == 1) {
            const uint64_t pick = uint64_t{0} - static_cast<uint64_t>(cond);
            FixedValue result;
            result.w[0] = (if_true.w[0] & pick) | (if_false.w[0] & ~pick);
            return result;
        } else {
            return cond ? if_true : if_false;
        }
    }

    template <int TotalWidth, typename Part>
    static void appendConcatPart(FixedValue<TotalWidth, false>& result,
                                 int& dst,
                                 const Part& part) {
        dst -= Part::width;
        if constexpr (FixedValue<TotalWidth, false>::kWords == 1) {
            // dst < 64 here, and the part's bits above its width are zero.
            result.w[0] |= part.w[0] << dst;
        } else {
            wordops::copyBits(result.w, result.kWords, TotalWidth, dst,
                              part.w, Part::kWords, Part::width, 0, Part::width);
        }
    }

    template <typename... Parts>
    static auto concat(const Parts&... parts) {
        static_assert(sizeof...(Parts) > 0, "FixedValue concat requires at least one part");
        static_assert((std::is_trivially_copyable_v<Parts> && ...),
                      "FixedValue concat parts must be value types");
        constexpr int TotalWidth = (Parts::width + ...);
        FixedValue<TotalWidth, false> result;
        int dst = TotalWidth;
        (appendConcatPart<TotalWidth>(result, dst, parts), ...);
        result.maskTopWord();
        return result;
    }
};

static_assert(std::is_trivially_copyable_v<FixedValue<1>>);
static_assert(std::is_trivially_copyable_v<FixedValue<129, true>>);

} // namespace mate
