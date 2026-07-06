#pragma once

#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace mate {

class SimValue {
public:
    SimValue() = default;

    static SimValue zero(int width, bool is_signed = false);
    static SimValue ones(int width, bool is_signed = false);
    static SimValue fromU64(uint64_t value, int width, bool is_signed = false);
    static SimValue fromI64(int64_t value, int width, bool is_signed = false);
    static SimValue fromDecimalString(const std::string& text, int width, bool is_signed = false);
    static SimValue fromHexString(const std::string& text, int width, bool is_signed = false);
    static SimValue random(int width, bool is_signed, std::mt19937_64& rng);
    static SimValue concat(std::span<const SimValue> parts);
    static SimValue aggregate(std::vector<SimValue> elements);

    int width() const { return width_; }
    bool isSigned() const { return signed_; }
    bool isAggregate() const { return aggregate_; }
    const std::vector<SimValue>& elements() const { return elements_; }
    const SimValue& element(size_t index) const;
    bool isZero() const;
    uint64_t lowU64() const;

    bool getBit(int bit) const;
    void setBit(int bit, bool value);

    SimValue resized(int width, bool is_signed) const;
    SimValue slice(int high, int low) const;
    SimValue shl(uint64_t amount) const;
    SimValue shr(uint64_t amount, bool arithmetic) const;
    SimValue negated() const;

    SimValue bitwiseNot() const;
    SimValue bitwiseAnd(const SimValue& rhs) const;
    SimValue bitwiseOr(const SimValue& rhs) const;
    SimValue bitwiseXor(const SimValue& rhs) const;
    SimValue bitwiseXnor(const SimValue& rhs) const;

    SimValue add(const SimValue& rhs) const;
    SimValue sub(const SimValue& rhs) const;
    SimValue mul(const SimValue& rhs) const;

    bool eq(const SimValue& rhs) const;
    bool unsignedLt(const SimValue& rhs) const;
    bool signedLt(const SimValue& rhs) const;

    bool reductionAnd() const;
    bool reductionOr() const;
    bool reductionXor() const;

    std::string toBinaryString() const;

private:
    int width_ = 0;
    bool signed_ = false;
    bool aggregate_ = false;
    uint64_t small_word_ = 0;
    std::vector<uint64_t> words_;
    std::vector<SimValue> elements_;

    explicit SimValue(int width, bool is_signed);

    static size_t wordCount(int width);
    bool usesSmallStorage() const;
    size_t storageWordCount() const;
    uint64_t wordAt(size_t index) const;
    uint64_t& wordRef(size_t index);
    void maskTopWord();
    void mulAddSmall(uint32_t mul, uint32_t add);
    void copyBitsFrom(const SimValue& src, int src_start, int dst_start, int count);
};

} // namespace mate
