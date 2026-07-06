#include "sim/sim_value.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <stdexcept>

namespace mate {

SimValue::SimValue(int width, bool is_signed)
    : width_(std::max(width, 0)),
      signed_(is_signed),
      words_(width_ > 64 ? wordCount(width_) : 0)
{
}

size_t SimValue::wordCount(int width) {
    return width <= 0 ? 0 : static_cast<size_t>((width + 63) / 64);
}

SimValue SimValue::zero(int width, bool is_signed) {
    return SimValue(width, is_signed);
}

SimValue SimValue::ones(int width, bool is_signed) {
    SimValue value(width, is_signed);
    for (size_t i = 0; i < value.storageWordCount(); ++i) {
        value.wordRef(i) = ~0ULL;
    }
    value.maskTopWord();
    return value;
}

SimValue SimValue::fromU64(uint64_t raw, int width, bool is_signed) {
    SimValue value(width, is_signed);
    if (value.storageWordCount() > 0) {
        value.wordRef(0) = raw;
    }
    value.maskTopWord();
    return value;
}

SimValue SimValue::fromI64(int64_t raw, int width, bool is_signed) {
    return fromU64(static_cast<uint64_t>(raw), width, is_signed);
}

SimValue SimValue::fromDecimalString(const std::string& text, int width, bool is_signed) {
    size_t pos = 0;
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) pos++;

    bool negative = false;
    if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
        negative = text[pos] == '-';
        pos++;
    }

    SimValue value = zero(width, is_signed);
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

SimValue SimValue::fromHexString(const std::string& text, int width, bool is_signed) {
    size_t pos = 0;
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) pos++;

    if (pos + 2 > text.size() || text[pos] != '0' ||
        (text[pos + 1] != 'x' && text[pos + 1] != 'X')) {
        throw std::invalid_argument("missing 0x prefix");
    }
    pos += 2;

    SimValue value = zero(width, is_signed);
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

SimValue SimValue::random(int width, bool is_signed, std::mt19937_64& rng) {
    SimValue value(width, is_signed);
    for (size_t i = 0; i < value.storageWordCount(); ++i) {
        value.wordRef(i) = rng();
    }
    value.maskTopWord();
    return value;
}

SimValue SimValue::concat(std::span<const SimValue> parts) {
    int total_width = 0;
    for (const auto& part : parts) total_width += part.width();

    SimValue result(total_width, false);
    int dst = total_width;
    for (const auto& part : parts) {
        dst -= part.width();
        result.copyBitsFrom(part, 0, dst, part.width());
    }
    result.maskTopWord();
    return result;
}

SimValue SimValue::aggregate(std::vector<SimValue> elements) {
    SimValue value;
    value.aggregate_ = true;
    value.elements_ = std::move(elements);
    return value;
}

const SimValue& SimValue::element(size_t index) const {
    if (!aggregate_) throw std::runtime_error("SimValue is not an aggregate");
    if (index >= elements_.size()) throw std::out_of_range("aggregate element index");
    return elements_[index];
}

bool SimValue::usesSmallStorage() const {
    return !aggregate_ && width_ > 0 && width_ <= 64;
}

size_t SimValue::storageWordCount() const {
    if (aggregate_ || width_ <= 0) return 0;
    return usesSmallStorage() ? 1 : words_.size();
}

uint64_t SimValue::wordAt(size_t index) const {
    return usesSmallStorage() ? (index == 0 ? small_word_ : 0) : words_.at(index);
}

uint64_t& SimValue::wordRef(size_t index) {
    if (usesSmallStorage()) {
        if (index != 0) throw std::out_of_range("small SimValue word index");
        return small_word_;
    }
    return words_.at(index);
}

void SimValue::maskTopWord() {
    if (storageWordCount() == 0) return;
    int used = width_ % 64;
    if (used == 0) return;
    uint64_t mask = (1ULL << used) - 1ULL;
    wordRef(storageWordCount() - 1) &= mask;
}

bool SimValue::isZero() const {
    if (aggregate_) {
        return std::all_of(elements_.begin(), elements_.end(),
            [](const SimValue& element) { return element.isZero(); });
    }
    for (size_t i = 0; i < storageWordCount(); ++i) {
        if (wordAt(i) != 0) return false;
    }
    return true;
}

uint64_t SimValue::lowU64() const {
    if (aggregate_) return elements_.empty() ? 0 : elements_.front().lowU64();
    return storageWordCount() == 0 ? 0 : wordAt(0);
}

bool SimValue::getBit(int bit) const {
    if (bit < 0 || bit >= width_) return false;
    return (wordAt(static_cast<size_t>(bit / 64)) >> (bit % 64)) & 1ULL;
}

void SimValue::setBit(int bit, bool value) {
    if (bit < 0 || bit >= width_) return;
    uint64_t mask = 1ULL << (bit % 64);
    auto& word = wordRef(static_cast<size_t>(bit / 64));
    if (value) word |= mask;
    else word &= ~mask;
}

SimValue SimValue::resized(int width, bool is_signed) const {
    SimValue result(width, is_signed);
    int copied = std::min(width_, result.width_);
    result.copyBitsFrom(*this, 0, 0, copied);
    if (is_signed && width > width_ && width_ > 0 && getBit(width_ - 1)) {
        for (int bit = width_; bit < width; bit++) {
            result.setBit(bit, true);
        }
    }
    result.maskTopWord();
    return result;
}

SimValue SimValue::slice(int high, int low) const {
    if (high < low) return zero(0);
    SimValue result(high - low + 1, false);
    result.copyBitsFrom(*this, low, 0, result.width_);
    result.maskTopWord();
    return result;
}

SimValue SimValue::shl(uint64_t amount) const {
    SimValue result(width_, signed_);
    if (amount >= static_cast<uint64_t>(width_)) return result;
    for (int bit = 0; bit < width_ - static_cast<int>(amount); bit++) {
        result.setBit(bit + static_cast<int>(amount), getBit(bit));
    }
    return result;
}

SimValue SimValue::shr(uint64_t amount, bool arithmetic) const {
    SimValue result(width_, signed_);
    bool sign = arithmetic && signed_ && width_ > 0 && getBit(width_ - 1);
    if (amount >= static_cast<uint64_t>(width_)) {
        return sign ? ones(width_, signed_) : result;
    }
    for (int bit = static_cast<int>(amount); bit < width_; bit++) {
        result.setBit(bit - static_cast<int>(amount), getBit(bit));
    }
    if (sign) {
        for (int bit = width_ - static_cast<int>(amount); bit < width_; bit++) {
            result.setBit(bit, true);
        }
    }
    result.maskTopWord();
    return result;
}

SimValue SimValue::negated() const {
    SimValue result = bitwiseNot();
    result = result.add(fromU64(1, width_, signed_));
    return result.resized(width_, signed_);
}

SimValue SimValue::bitwiseNot() const {
    SimValue result(width_, signed_);
    for (size_t i = 0; i < storageWordCount(); i++) result.wordRef(i) = ~wordAt(i);
    result.maskTopWord();
    return result;
}

SimValue SimValue::bitwiseAnd(const SimValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    if (width <= 64) {
        SimValue result(width, signed_ && rhs.signed_);
        result.small_word_ = lowU64() & rhs.lowU64();
        result.maskTopWord();
        return result;
    }
    SimValue a = resized(width, signed_);
    SimValue b = rhs.resized(width, rhs.signed_);
    SimValue result(width, signed_ && rhs.signed_);
    for (size_t i = 0; i < result.storageWordCount(); i++) {
        result.wordRef(i) = a.wordAt(i) & b.wordAt(i);
    }
    result.maskTopWord();
    return result;
}

SimValue SimValue::bitwiseOr(const SimValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    if (width <= 64) {
        SimValue result(width, signed_ && rhs.signed_);
        result.small_word_ = lowU64() | rhs.lowU64();
        result.maskTopWord();
        return result;
    }
    SimValue a = resized(width, signed_);
    SimValue b = rhs.resized(width, rhs.signed_);
    SimValue result(width, signed_ && rhs.signed_);
    for (size_t i = 0; i < result.storageWordCount(); i++) {
        result.wordRef(i) = a.wordAt(i) | b.wordAt(i);
    }
    result.maskTopWord();
    return result;
}

SimValue SimValue::bitwiseXor(const SimValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    if (width <= 64) {
        SimValue result(width, signed_ && rhs.signed_);
        result.small_word_ = lowU64() ^ rhs.lowU64();
        result.maskTopWord();
        return result;
    }
    SimValue a = resized(width, signed_);
    SimValue b = rhs.resized(width, rhs.signed_);
    SimValue result(width, signed_ && rhs.signed_);
    for (size_t i = 0; i < result.storageWordCount(); i++) {
        result.wordRef(i) = a.wordAt(i) ^ b.wordAt(i);
    }
    result.maskTopWord();
    return result;
}

SimValue SimValue::bitwiseXnor(const SimValue& rhs) const {
    SimValue result = bitwiseXor(rhs).bitwiseNot();
    result.signed_ = signed_ && rhs.signed_;
    result.maskTopWord();
    return result;
}

SimValue SimValue::add(const SimValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    if (width <= 64) {
        SimValue result(width, signed_ && rhs.signed_);
        result.small_word_ = lowU64() + rhs.lowU64();
        result.maskTopWord();
        return result;
    }
    SimValue a = resized(width, signed_);
    SimValue b = rhs.resized(width, rhs.signed_);
    SimValue result(width, signed_ && rhs.signed_);
    uint64_t carry = 0;
    for (size_t i = 0; i < result.storageWordCount(); i++) {
        uint64_t a_word = a.wordAt(i);
        uint64_t b_word = b.wordAt(i);
        uint64_t sum = a_word + carry;
        carry = sum < a_word ? 1 : 0;
        uint64_t sum2 = sum + b_word;
        if (sum2 < sum) carry++;
        result.wordRef(i) = sum2;
    }
    result.maskTopWord();
    return result;
}

SimValue SimValue::sub(const SimValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    if (width <= 64) {
        SimValue result(width, signed_ && rhs.signed_);
        result.small_word_ = lowU64() - rhs.lowU64();
        result.maskTopWord();
        return result;
    }
    SimValue a = resized(width, signed_);
    SimValue b = rhs.resized(width, rhs.signed_).negated();
    return a.add(b).resized(width, signed_ && rhs.signed_);
}

SimValue SimValue::mul(const SimValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    SimValue a = resized(width, false);
    SimValue result(width, signed_ && rhs.signed_);
    for (int bit = 0; bit < rhs.width_; bit++) {
        if (rhs.getBit(bit)) {
            result = result.add(a.shl(static_cast<uint64_t>(bit))).resized(width, result.signed_);
        }
    }
    result.maskTopWord();
    return result;
}

bool SimValue::eq(const SimValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    SimValue a = resized(width, signed_);
    SimValue b = rhs.resized(width, rhs.signed_);
    if (a.storageWordCount() != b.storageWordCount()) return false;
    for (size_t i = 0; i < a.storageWordCount(); ++i) {
        if (a.wordAt(i) != b.wordAt(i)) return false;
    }
    return true;
}

bool SimValue::unsignedLt(const SimValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    if (width <= 64) return lowU64() < rhs.lowU64();
    SimValue a = resized(width, false);
    SimValue b = rhs.resized(width, false);
    for (size_t i = a.storageWordCount(); i > 0; i--) {
        if (a.wordAt(i - 1) != b.wordAt(i - 1)) return a.wordAt(i - 1) < b.wordAt(i - 1);
    }
    return false;
}

bool SimValue::signedLt(const SimValue& rhs) const {
    int width = std::max(width_, rhs.width_);
    SimValue a = resized(width, true);
    SimValue b = rhs.resized(width, true);
    bool a_neg = width > 0 && a.getBit(width - 1);
    bool b_neg = width > 0 && b.getBit(width - 1);
    if (a_neg != b_neg) return a_neg;
    return a.unsignedLt(b);
}

bool SimValue::reductionAnd() const {
    if (width_ == 0) return false;
    SimValue masked = *this;
    masked.maskTopWord();
    for (int bit = 0; bit < width_; bit++) {
        if (!masked.getBit(bit)) return false;
    }
    return true;
}

bool SimValue::reductionOr() const {
    return !isZero();
}

bool SimValue::reductionXor() const {
    bool parity = false;
    for (size_t i = 0; i < storageWordCount(); i++) {
        uint64_t word = wordAt(i);
        if (i + 1 == storageWordCount()) {
            int used = width_ % 64;
            if (used != 0) word &= (1ULL << used) - 1ULL;
        }
        parity ^= static_cast<bool>(std::popcount(word) & 1U);
    }
    return parity;
}

std::string SimValue::toBinaryString() const {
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

void SimValue::mulAddSmall(uint32_t mul, uint32_t add) {
    uint64_t carry = add;
    for (size_t i = 0; i < storageWordCount(); ++i) {
        uint64_t& word = wordRef(i);
        uint64_t next_carry = 0;
        uint64_t result = 0;
        for (int chunk = 0; chunk < 4; chunk++) {
            uint64_t part = (word >> (chunk * 16)) & 0xffffULL;
            uint64_t product = part * mul + (carry & 0xffffULL);
            result |= (product & 0xffffULL) << (chunk * 16);
            carry = (carry >> 16) + (product >> 16);
        }
        next_carry = carry;
        word = result;
        carry = next_carry;
    }
    maskTopWord();
}

void SimValue::copyBitsFrom(const SimValue& src, int src_start, int dst_start, int count) {
    if (count <= 0) return;
    for (int i = 0; i < count; i++) {
        setBit(dst_start + i, src.getBit(src_start + i));
    }
}

} // namespace mate
