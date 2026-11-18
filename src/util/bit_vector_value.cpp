#include "util/bit_vector_value.h"
#include "util/source_loc.h"
#include "util/word_ops.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace mate {

BitVectorValue::BitVectorValue(int width, bool is_signed)
    : width_(std::max(width, 0)),
      signed_(is_signed),
      words_(wordCount(width_))
{
}

size_t BitVectorValue::wordCount(int width) {
    return wordops::wordCount(width);
}

BitVectorValue BitVectorValue::zero(int width, bool is_signed) {
    return BitVectorValue(width, is_signed);
}

BitVectorValue BitVectorValue::ones(int width, bool is_signed) {
    BitVectorValue value(width, is_signed);
    wordops::fillOnes(value.words_.data(), value.words_.size(), value.width_);
    return value;
}

BitVectorValue BitVectorValue::fromU64(uint64_t raw, int width, bool is_signed) {
    BitVectorValue value(width, is_signed);
    if (!value.words_.empty()) {
        value.words_[0] = raw;
    }
    value.maskTopWord();
    return value;
}

BitVectorValue BitVectorValue::fromI64(int64_t raw, int width, bool is_signed) {
    return fromU64(static_cast<uint64_t>(raw), width, is_signed);
}

BitVectorValue BitVectorValue::fromDecimalString(const std::string& text, int width, bool is_signed) {
    size_t pos = 0;
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) pos++;

    bool negative = false;
    if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
        negative = text[pos] == '-';
        pos++;
    }

    BitVectorValue value = zero(width, is_signed);
    bool saw_digit = false;
    for (; pos < text.size(); pos++) {
        unsigned char c = static_cast<unsigned char>(text[pos]);
        if (std::isspace(c)) {
            while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) pos++;
            if (pos != text.size()) throw std::invalid_argument("trailing characters");
            break;
        }
        if (!std::isdigit(c)) throw std::invalid_argument("not a decimal digit");
        saw_digit = true;
        value.mulAddSmall(10, static_cast<uint32_t>(text[pos] - '0'));
    }
    if (!saw_digit) throw std::invalid_argument("no digits");

    if (negative) {
        value = value.negated().resized(width, is_signed);
    }
    return value.resized(width, is_signed);
}

BitVectorValue BitVectorValue::fromHexString(const std::string& text, int width, bool is_signed) {
    size_t pos = 0;
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) pos++;

    if (pos + 2 > text.size() || text[pos] != '0' ||
        (text[pos + 1] != 'x' && text[pos + 1] != 'X')) {
        throw std::invalid_argument("missing 0x prefix");
    }
    pos += 2;

    BitVectorValue value = zero(width, is_signed);
    bool saw_digit = false;
    for (; pos < text.size(); pos++) {
        unsigned char c = static_cast<unsigned char>(text[pos]);
        if (std::isspace(c)) {
            while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) pos++;
            if (pos != text.size()) throw std::invalid_argument("trailing characters");
            break;
        }

        uint32_t digit = 0;
        if (c >= '0' && c <= '9') digit = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') digit = static_cast<uint32_t>(10 + c - 'a');
        else if (c >= 'A' && c <= 'F') digit = static_cast<uint32_t>(10 + c - 'A');
        else throw std::invalid_argument("not a hex digit");

        saw_digit = true;
        value.mulAddSmall(16, digit);
    }

    if (!saw_digit) throw std::invalid_argument("no digits");
    return value.resized(width, is_signed);
}

BitVectorValue BitVectorValue::random(int width, bool is_signed, std::mt19937_64& rng) {
    BitVectorValue value(width, is_signed);
    for (auto& word : value.words_) {
        word = rng();
    }
    value.maskTopWord();
    return value;
}

BitVectorValue BitVectorValue::concat(std::span<const BitVectorValue> parts) {
    int total_width = 0;
    for (const auto& part : parts) total_width += part.width();

    BitVectorValue result(total_width, false);
    int dst = total_width;
    for (const auto& part : parts) {
        dst -= part.width();
        result.copyBitsFrom(part, 0, dst, part.width());
    }
    result.maskTopWord();
    return result;
}

BitVectorValue BitVectorValue::aggregate(std::vector<BitVectorValue> elements) {
    BitVectorValue value;
    value.aggregate_ = true;
    value.elements_ = std::move(elements);
    return value;
}

const BitVectorValue& BitVectorValue::element(size_t index) const {
    if (!aggregate_) throw std::runtime_error("BitVectorValue is not an aggregate");
    if (index >= elements_.size()) throw std::out_of_range("aggregate element index");
    return elements_[index];
}

void BitVectorValue::maskTopWord() {
    wordops::maskTopWord(words_.data(), words_.size(), width_);
}

bool BitVectorValue::isZero() const {
    if (aggregate_) {
        return std::all_of(elements_.begin(), elements_.end(),
            [](const BitVectorValue& element) { return element.isZero(); });
    }
    return wordops::isZero(words_.data(), words_.size(), width_);
}

uint64_t BitVectorValue::lowU64() const {
    if (aggregate_) return elements_.empty() ? 0 : elements_.front().lowU64();
    return words_.empty() ? 0 : words_[0];
}

int64_t BitVectorValue::toInt64(std::string_view context) const {
    if (aggregate_) {
        throw CompilerError(std::string(context) + ": aggregate value is not an integer");
    }
    for (int bit = 64; bit < width_; ++bit) {
        if (getBit(bit)) {
            throw CompilerError(std::string(context) + ": value 'h" + toHexString() +
                                " does not fit in 64 bits");
        }
    }
    uint64_t raw = lowU64();
    if (signed_ && width_ > 0 && width_ < 64 && getBit(width_ - 1)) {
        raw |= ~uint64_t{0} << width_;
    }
    return static_cast<int64_t>(raw);
}

bool BitVectorValue::getBit(int bit) const {
    return wordops::getBit(words_.data(), words_.size(), width_, bit);
}

void BitVectorValue::setBit(int bit, bool value) {
    wordops::setBit(words_.data(), words_.size(), width_, bit, value);
}

BitVectorValue BitVectorValue::resized(int width, bool is_signed) const {
    if (width == width_) {
        BitVectorValue result = *this;
        result.signed_ = is_signed;
        return result;
    }
    BitVectorValue result(width, is_signed);
    wordops::resize(result.words_.data(), result.words_.size(), result.width_,
                    words_.data(), words_.size(), width_, is_signed);
    return result;
}

BitVectorValue BitVectorValue::slice(int high, int low) const {
    if (high < low) return zero(0);
    BitVectorValue result(high - low + 1, false);
    wordops::slice(result.words_.data(), result.words_.size(), result.width_,
                   words_.data(), words_.size(), width_, low);
    return result;
}

BitVectorValue BitVectorValue::shl(uint64_t amount) const {
    BitVectorValue result(width_, signed_);
    wordops::shiftLeft(result.words_.data(), words_.data(), words_.size(), width_, amount);
    return result;
}

BitVectorValue BitVectorValue::shr(uint64_t amount, bool arithmetic) const {
    BitVectorValue result(width_, signed_);
    wordops::shiftRight(result.words_.data(), words_.data(), words_.size(), width_,
                        amount, arithmetic, signed_);
    return result;
}

BitVectorValue BitVectorValue::negated() const {
    BitVectorValue result(width_, signed_);
    wordops::negate(result.words_.data(), words_.data(), words_.size(), width_);
    return result;
}

BitVectorValue BitVectorValue::bitwiseNot() const {
    BitVectorValue result(width_, signed_);
    wordops::bitwiseNot(result.words_.data(), words_.data(), words_.size(), width_);
    return result;
}

BitVectorValue BitVectorValue::bitwiseAnd(const BitVectorValue& rhs) const {
    if (width_ == rhs.width_) {
        BitVectorValue result(width_, signed_ && rhs.signed_);
        wordops::bitwiseAnd(result.words_.data(), words_.data(), rhs.words_.data(),
                            result.words_.size(), result.width_);
        return result;
    }
    int width = std::max(width_, rhs.width_);
    BitVectorValue a = resized(width, signed_);
    BitVectorValue b = rhs.resized(width, rhs.signed_);
    BitVectorValue result(width, signed_ && rhs.signed_);
    wordops::bitwiseAnd(result.words_.data(), a.words_.data(), b.words_.data(),
                        result.words_.size(), result.width_);
    return result;
}

BitVectorValue BitVectorValue::bitwiseOr(const BitVectorValue& rhs) const {
    if (width_ == rhs.width_) {
        BitVectorValue result(width_, signed_ && rhs.signed_);
        wordops::bitwiseOr(result.words_.data(), words_.data(), rhs.words_.data(),
                           result.words_.size(), result.width_);
        return result;
    }
    int width = std::max(width_, rhs.width_);
    BitVectorValue a = resized(width, signed_);
    BitVectorValue b = rhs.resized(width, rhs.signed_);
    BitVectorValue result(width, signed_ && rhs.signed_);
    wordops::bitwiseOr(result.words_.data(), a.words_.data(), b.words_.data(),
                       result.words_.size(), result.width_);
    return result;
}

BitVectorValue BitVectorValue::bitwiseXor(const BitVectorValue& rhs) const {
    if (width_ == rhs.width_) {
        BitVectorValue result(width_, signed_ && rhs.signed_);
        wordops::bitwiseXor(result.words_.data(), words_.data(), rhs.words_.data(),
                            result.words_.size(), result.width_);
        return result;
    }
    int width = std::max(width_, rhs.width_);
    BitVectorValue a = resized(width, signed_);
    BitVectorValue b = rhs.resized(width, rhs.signed_);
    BitVectorValue result(width, signed_ && rhs.signed_);
    wordops::bitwiseXor(result.words_.data(), a.words_.data(), b.words_.data(),
                        result.words_.size(), result.width_);
    return result;
}

BitVectorValue BitVectorValue::bitwiseXnor(const BitVectorValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    BitVectorValue a = resized(width, signed_);
    BitVectorValue b = rhs.resized(width, rhs.signed_);
    BitVectorValue result(width, signed_ && rhs.signed_);
    wordops::bitwiseXnor(result.words_.data(), a.words_.data(), b.words_.data(),
                         result.words_.size(), result.width_);
    return result;
}

BitVectorValue BitVectorValue::add(const BitVectorValue& rhs) const {
    if (width_ == rhs.width_) {
        BitVectorValue result(width_, signed_ && rhs.signed_);
        wordops::add(result.words_.data(), words_.data(), rhs.words_.data(),
                     result.words_.size(), result.width_);
        return result;
    }
    int width = std::max(width_, rhs.width_);
    BitVectorValue a = resized(width, signed_);
    BitVectorValue b = rhs.resized(width, rhs.signed_);
    BitVectorValue result(width, signed_ && rhs.signed_);
    wordops::add(result.words_.data(), a.words_.data(), b.words_.data(),
                 result.words_.size(), result.width_);
    return result;
}

BitVectorValue BitVectorValue::sub(const BitVectorValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    BitVectorValue a = resized(width, signed_);
    BitVectorValue b = rhs.resized(width, rhs.signed_);
    BitVectorValue result(width, signed_ && rhs.signed_);
    wordops::sub(result.words_.data(), a.words_.data(), b.words_.data(),
                 result.words_.size(), result.width_);
    return result;
}

BitVectorValue BitVectorValue::mul(const BitVectorValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    BitVectorValue a = resized(width, false);
    BitVectorValue b = rhs.resized(width, false);
    BitVectorValue result(width, signed_ && rhs.signed_);
    wordops::mul(result.words_.data(), a.words_.data(), b.words_.data(),
                 result.words_.size(), result.width_);
    return result;
}

namespace {

// Unsigned quotient and remainder of two values of the same width.
void unsignedDivMod(const BitVectorValue& n, const BitVectorValue& d,
                    BitVectorValue& q, BitVectorValue& r) {
    const int width = n.width();
    if (d.isZero()) throw std::domain_error("division by zero");
    if (width <= 64) {
        const uint64_t a = n.lowU64();
        const uint64_t b = d.lowU64();
        q = BitVectorValue::fromU64(a / b, width, false);
        r = BitVectorValue::fromU64(a % b, width, false);
        return;
    }
    // Restoring long division; the running remainder is one bit wider so that 2r + 1 fits.
    BitVectorValue rem = BitVectorValue::zero(width + 1, false);
    const BitVectorValue div = d.resized(width + 1, false);
    BitVectorValue quo = BitVectorValue::zero(width, false);
    for (int bit = width - 1; bit >= 0; --bit) {
        rem = rem.shl(1);
        rem.setBit(0, n.getBit(bit));
        if (!rem.unsignedLt(div)) {
            rem = rem.sub(div);
            quo.setBit(bit, true);
        }
    }
    q = quo;
    r = rem.resized(width, false);
}

// The two operands of a division at the wider width, each extended by its own sign.
std::pair<BitVectorValue, BitVectorValue> divisionOperands(const BitVectorValue& a,
                                                           const BitVectorValue& b) {
    const int width = std::max(a.width(), b.width());
    return {a.resized(width, a.isSigned()), b.resized(width, b.isSigned())};
}

bool isNegative(const BitVectorValue& value) {
    return value.width() > 0 && value.getBit(value.width() - 1);
}

// Signed quotient and remainder of two values of the same width (two's complement).
void signedDivMod(const BitVectorValue& n, const BitVectorValue& d,
                  BitVectorValue& q, BitVectorValue& r) {
    const bool nNeg = isNegative(n);
    const bool dNeg = isNegative(d);
    // The magnitude of the most negative value is its own bit pattern read unsigned.
    const BitVectorValue nMag = (nNeg ? n.negated() : n).resized(n.width(), false);
    const BitVectorValue dMag = (dNeg ? d.negated() : d).resized(d.width(), false);
    BitVectorValue uq;
    BitVectorValue ur;
    unsignedDivMod(nMag, dMag, uq, ur);
    q = (nNeg != dNeg ? uq.negated() : uq).resized(n.width(), true);
    r = (nNeg ? ur.negated() : ur).resized(n.width(), true);
}

}  // namespace

BitVectorValue BitVectorValue::udiv(const BitVectorValue& rhs) const {
    auto [a, b] = divisionOperands(*this, rhs);
    BitVectorValue q;
    BitVectorValue r;
    unsignedDivMod(a.resized(a.width(), false), b.resized(b.width(), false), q, r);
    return q;
}

BitVectorValue BitVectorValue::sdiv(const BitVectorValue& rhs) const {
    auto [a, b] = divisionOperands(*this, rhs);
    BitVectorValue q;
    BitVectorValue r;
    signedDivMod(a, b, q, r);
    return q;
}

BitVectorValue BitVectorValue::umod(const BitVectorValue& rhs) const {
    auto [a, b] = divisionOperands(*this, rhs);
    BitVectorValue q;
    BitVectorValue r;
    unsignedDivMod(a.resized(a.width(), false), b.resized(b.width(), false), q, r);
    return r;
}

BitVectorValue BitVectorValue::smod(const BitVectorValue& rhs) const {
    auto [a, b] = divisionOperands(*this, rhs);
    BitVectorValue q;
    BitVectorValue r;
    signedDivMod(a, b, q, r);
    return r;
}

BitVectorValue BitVectorValue::pow(const BitVectorValue& exponent) const {
    const BitVectorValue one = fromU64(1, width_, signed_);
    if (exponent.isZero()) return one;
    if (exponent.isSigned() && isNegative(exponent)) {
        if (isZero()) throw std::domain_error("zero raised to a negative power");
        if (eq(one)) return one;
        if (signed_ && bitwiseNot().isZero()) {  // -1
            return exponent.getBit(0) ? ones(width_, signed_) : one;
        }
        return zero(width_, signed_);
    }
    // Square and multiply over the exponent's bits, modulo 2^width.
    BitVectorValue result = one;
    BitVectorValue base = resized(width_, false);
    const int expWidth = exponent.width();
    int top = expWidth - 1;
    while (top > 0 && !exponent.getBit(top)) --top;
    for (int bit = 0; bit <= top; ++bit) {
        if (exponent.getBit(bit)) result = result.mul(base);
        if (bit < top) base = base.mul(base);
    }
    return result.resized(width_, signed_);
}

bool BitVectorValue::eq(const BitVectorValue& rhs) const {
    if (width_ == rhs.width_) {
        return wordops::eq(words_.data(), rhs.words_.data(), words_.size(), width_);
    }
    int width = std::max(width_, rhs.width_);
    BitVectorValue a = resized(width, signed_);
    BitVectorValue b = rhs.resized(width, rhs.signed_);
    return wordops::eq(a.words_.data(), b.words_.data(), a.words_.size(), width);
}

bool BitVectorValue::unsignedLt(const BitVectorValue& rhs) const {
    if (width_ == rhs.width_) {
        return wordops::unsignedLt(words_.data(), rhs.words_.data(), words_.size(), width_);
    }
    int width = std::max(width_, rhs.width_);
    BitVectorValue a = resized(width, false);
    BitVectorValue b = rhs.resized(width, false);
    return wordops::unsignedLt(a.words_.data(), b.words_.data(), a.words_.size(), width);
}

bool BitVectorValue::signedLt(const BitVectorValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    BitVectorValue a = resized(width, true);
    BitVectorValue b = rhs.resized(width, true);
    return wordops::signedLt(a.words_.data(), b.words_.data(), a.words_.size(), width);
}

bool BitVectorValue::reductionAnd() const {
    return wordops::reductionAnd(words_.data(), words_.size(), width_);
}

bool BitVectorValue::reductionOr() const {
    if (aggregate_) return !isZero();
    return wordops::reductionOr(words_.data(), words_.size(), width_);
}

bool BitVectorValue::reductionXor() const {
    return wordops::reductionXor(words_.data(), words_.size(), width_);
}

std::string BitVectorValue::toDecimalString() const {
    if (aggregate_) {
        throw CompilerError("toDecimalString: aggregate value");
    }
    const bool negative = signed_ && width_ > 0 && getBit(width_ - 1);
    // The magnitude as unsigned words (the most negative value's negation is itself, which
    // read unsigned is its magnitude).
    const BitVectorValue magnitude = negative ? negated() : *this;
    std::vector<uint64_t> words(magnitude.words().begin(), magnitude.words().end());
    constexpr uint64_t kChunk = 10000000000000000000ULL;  // 10^19
    std::vector<uint64_t> chunks;  // base-10^19 digits, least significant first
    const auto isZero = [&] {
        return std::all_of(words.begin(), words.end(), [](uint64_t w) { return w == 0; });
    };
    do {
        unsigned __int128 rem = 0;
        for (size_t i = words.size(); i-- > 0;) {
            const unsigned __int128 cur = (rem << 64) | words[i];
            words[i] = static_cast<uint64_t>(cur / kChunk);
            rem = cur % kChunk;
        }
        chunks.push_back(static_cast<uint64_t>(rem));
    } while (!isZero());
    std::string result = negative ? "-" : "";
    result += std::to_string(chunks.back());
    for (size_t i = chunks.size() - 1; i-- > 0;) {
        const std::string digits = std::to_string(chunks[i]);
        result += std::string(19 - digits.size(), '0') + digits;
    }
    return result;
}

std::string BitVectorValue::toHexString() const {
    if (aggregate_) {
        throw CompilerError("toHexString: aggregate value");
    }
    std::string result;
    for (int low = ((width_ - 1) / 4) * 4; low >= 0; low -= 4) {
        int digit = 0;
        for (int i = 3; i >= 0; --i) {
            const int bit = low + i;
            digit = (digit << 1) | (bit < width_ && getBit(bit) ? 1 : 0);
        }
        if (result.empty() && digit == 0 && low > 0) continue;
        result.push_back("0123456789abcdef"[digit]);
    }
    return result.empty() ? "0" : result;
}

std::string BitVectorValue::toBinaryString() const {
    if (aggregate_) {
        std::string result;
        for (const auto& element : elements_) {
            result += element.toBinaryString();
        }
        return result.empty() ? "0" : result;
    }
    if (width_ <= 0) return "0";
    std::string result;
    result.reserve(static_cast<size_t>(width_));
    for (int bit = width_ - 1; bit >= 0; bit--) {
        result.push_back(getBit(bit) ? '1' : '0');
    }
    return result;
}

void BitVectorValue::mulAddSmall(uint32_t mul, uint32_t add) {
    wordops::mulAddSmall(words_.data(), words_.size(), width_, mul, add);
}

void BitVectorValue::copyBitsFrom(const BitVectorValue& src, int src_start, int dst_start, int count) {
    wordops::copyBits(words_.data(), words_.size(), width_, dst_start,
                      src.words_.data(), src.words_.size(), src.width_, src_start, count);
}

} // namespace mate
