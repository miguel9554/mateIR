#pragma once

// DPI recording (+MATE_DPI_RECORD=<path>): the global change-record stream of a
// generated DPI model. Format: src/abi/dpi_recording_format.md. INTERNAL to the
// native ABI backend and the generated DPI glue (like abi_native_internal.h).
//
// The Recorder is owned by the glue Context; MateInstance::rec points at it only
// while recording is active (after the INIT record). The hot-path pieces are
// inline here and are only reached through the *_rec / *Rec variants, so a run
// without +MATE_DPI_RECORD never touches this file's code.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

struct MateModel;
struct MateInstance;

namespace mate::abi {

enum RecKind : uint8_t {
    kRecInit = 0,
    kRecEdge = 1,
    kRecCommit = 2,
    kRecReset = 3,
    kRecAsync = 4,
    kRecEnd = 5,
};

constexpr uint16_t kRecFormatVersion = 1;

struct RecorderOptions {
    std::string path;
    std::string top;
    // Top parameter overrides as given to the frontend run ("K=V,..."); empty
    // when the model was built from an IR file (the effective values are in the
    // header's parameter table either way).
    std::string top_params;
    std::string mate_version;
    std::string ir_hash;
    int32_t time_unit_exp = 0;       // $timeunit of the wrapper: unit = 10^exp seconds
    int32_t time_precision_exp = 0;  // $timeprecision
    // Codegen flags that change simulation semantics.
    bool observables_enabled = true;
    uint8_t flops_initial_mode = 1;  // MateFlopsInitial
    bool use_initial_values = true;
    uint8_t strict_flop_init = 2;    // 0 off, 1 on, 2 unknown (model built from an IR file)
};

// Append-only byte buffer.
class RecBuf {
public:
    void clear() { n_ = 0; }
    size_t size() const { return n_; }
    void setSize(size_t n) { n_ = n; }
    const uint8_t* data() const { return p_.data(); }
    uint8_t* data() { return p_.data(); }
    void ensure(size_t extra) {
        if (n_ + extra > p_.size()) p_.resize(std::max(p_.size() * 2, n_ + extra + 256));
    }
    void put8(uint8_t b) {
        ensure(1);
        p_[n_++] = b;
    }
    void varint(uint64_t v) {
        ensure(10);
        varintU(v);
    }
    // Unchecked variants: the caller has ensure()d the space.
    void put8U(uint8_t b) { p_[n_++] = b; }
    void svarintU(int64_t v) { varintU((static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63)); }
    void varintU(uint64_t v) {
        uint8_t* d = p_.data() + n_;
        while (v >= 0x80) {
            *d++ = static_cast<uint8_t>(v | 0x80);
            v >>= 7;
        }
        *d++ = static_cast<uint8_t>(v);
        n_ = static_cast<size_t>(d - p_.data());
    }
    void svarint(int64_t v) { varint((static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63)); }
    void bytes(const void* src, size_t count) {
        ensure(count);
        std::memcpy(p_.data() + n_, src, count);
        n_ += count;
    }
    // The low 'nbytes' bytes of the little-endian word array 'w' (a value of width <= 8 * nbytes). One
    // unaligned 8-byte store for the common <= 8 byte case (the buffer keeps >= 8 bytes of slack).
    void value(const uint64_t* w, uint32_t nbytes) {
        ensure(nbytes + 8);
        if (nbytes <= 8) {
            const uint64_t v = w[0];
            std::memcpy(p_.data() + n_, &v, 8);
        } else {
            std::memcpy(p_.data() + n_, w, nbytes);
        }
        n_ += nbytes;
    }
    void valueU(const uint64_t* w, uint32_t nbytes) {
        if (nbytes <= 8) {
            const uint64_t v = w[0];
            std::memcpy(p_.data() + n_, &v, 8);
        } else {
            std::memcpy(p_.data() + n_, w, nbytes);
        }
        n_ += nbytes;
    }
    void insert(size_t at, const uint8_t* src, size_t count) {
        ensure(count);
        std::memmove(p_.data() + at + count, p_.data() + at, n_ - at);
        std::memcpy(p_.data() + at, src, count);
        n_ += count;
    }
    void str(const std::string& s) {
        varint(s.size());
        bytes(s.data(), s.size());
    }
    void u64le(uint64_t v) { bytes(&v, 8); }

private:
    std::vector<uint8_t> p_ = std::vector<uint8_t>(1024);
    size_t n_ = 0;
};

class Recorder {
public:
    // Builds the signal tables from the model, opens the file and writes the
    // header. Throws CompilerError (message names the problem) on any failure.
    static std::unique_ptr<Recorder> open(const MateModel& model, MateInstance& instance,
                                          const RecorderOptions& options);
    // The header bytes (through the end of the header body) a recording of this model would
    // start with, for `options` (only path is ignored). The replay tool compares them with a
    // recording's own header.
    static std::vector<uint8_t> expectedHeader(const MateModel& model, const MateInstance& instance,
                                               const RecorderOptions& options);
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    // INIT: full state (every input leaf, every recorded Q slot) plus the init
    // flags; call right after mate_instance_init. Seeds the async-input shadow and
    // clears the changed-input mask.
    void writeInit(uint64_t time, uint64_t seed, uint8_t flops_initial_mode, bool use_initial_values);
    // END record + flush + close. Idempotent; the destructor calls it.
    void finish() noexcept;
    // Flushes every live recorder (failure paths / atexit).
    static void flushAll() noexcept;

    // --- hot-path interface (generated code and abi_native.cpp) ---

    // Bit per ABI input id, set by the *_rec input stores when the stored words
    // changed since the input was last recorded (EDGE records sync inputs).
    uint64_t* inputChanged() { return in_changed_.data(); }
    // Shadow of the input region (same word offsets as the instance's input
    // words) holding the last recorded value of every async data input.
    uint64_t* asyncShadow(uint32_t input_id) { return shadow_.data() + in_off_[input_id]; }

    // EDGE(t, clock): the sync inputs changed since the previous EDGE, values as
    // stored right now (what this edge call samples).
    void writeEdge(uint64_t time, uint32_t clock);
    // ASYNC for a 1-bit clock/reset level.
    void writeAsyncLevel(uint64_t time, uint32_t input_id, bool level) {
        beginRecord();
        putTime(time);
        out_.varintU((static_cast<uint64_t>(input_id) << 1) | (level ? 1u : 0u));
        endRecord(kRecAsync);
    }
    // ASYNC for an async data input whose value is at 'words'.
    void writeAsyncValue(uint64_t time, uint32_t input_id, const uint64_t* words);

    // COMMIT / RESET record under construction: begin, one commitSlot per
    // changed Q slot (its new value), end.
    void beginSlots(RecKind kind, uint64_t time, uint32_t domain, uint8_t value) {
        // Worst case (every recorded slot changes) is reserved once, so commitSlot is unchecked.
        out_.ensure(max_slots_bytes_);
        beginRecord();
        slot_kind_ = kind;
        slot_count_ = 0;
        putTime(time);
        out_.varintU(domain);
        if (kind == kRecReset) out_.put8U(value);
        slots_start_ = out_.size();
    }
    // Direct emission (generated clock apply): the cursor is the next free byte after the begun
    // record's header; the caller writes whole slots (id varint + value) there, within the worst
    // case beginSlots() reserved, and hands the advanced cursor back.
    uint8_t* slotCursor() { return out_.data() + out_.size(); }
    void setSlotCursor(uint8_t* d) {
        out_.setSize(static_cast<size_t>(d - out_.data()));
        slot_count_ = out_.size() != slots_start_ ? 1 : 0;
    }
    void commitSlot(uint32_t qid, const uint64_t* words) {
        uint8_t* d = out_.data() + out_.size();
        uint32_t id = qid;
        while (id >= 0x80) {
            *d++ = static_cast<uint8_t>(id | 0x80);
            id >>= 7;
        }
        *d++ = static_cast<uint8_t>(id);
        const uint32_t nbytes = q_bytes_[qid];
        if (nbytes <= 8) {
            const uint64_t v = words[0];
            std::memcpy(d, &v, 8);
        } else {
            std::memcpy(d, words, nbytes);
        }
        out_.setSize(static_cast<size_t>(d + nbytes - out_.data()));
        ++slot_count_;
    }
    // A COMMIT with no changed slot carries no state change and is dropped; a
    // RESET is always written (it marks the reset apply).
    void endSlots() {
        if (slot_count_ == 0 && slot_kind_ == kRecCommit) {
            out_.setSize(rec_start_);
            last_t_ = prev_t_;
            return;
        }
        endRecord(slot_kind_);
    }

private:
    Recorder() = default;
    // (beginRecord() has reserved 64 bytes: a time delta, a few ids and the header fit unchecked.)
    void putTime(uint64_t t) {
        out_.svarintU(static_cast<int64_t>(t - last_t_));
        prev_t_ = last_t_;
        last_t_ = t;
    }
    // A record is built in place in out_: one reserved header byte, the payload, then the header is
    // filled in (a payload of 31+ bytes shifts it to make room for the varint length).
    void beginRecord() {
        out_.ensure(64);
        rec_start_ = out_.size();
        out_.put8U(0);
    }
    void endRecord(RecKind kind) {
        const size_t len = out_.size() - rec_start_ - 1;
        if (len < 31) {
            out_.data()[rec_start_] = static_cast<uint8_t>(kind | (len << 3));
            if (++records_since_flush_ >= kFlushRecords || out_.size() >= kFlushBytes) flush();
        } else {
            endRecordLong(kind);
        }
    }
    void endRecordLong(RecKind kind);
    void flush();
    static constexpr uint32_t kFlushBytes = 256 * 1024;
    static constexpr uint32_t kFlushRecords = 4096;

    RecBuf out_;
    size_t rec_start_ = 0;
    uint64_t prev_t_ = 0;
    int fd_ = -1;
    std::string path_;
    uint64_t last_t_ = 0;
    uint32_t records_since_flush_ = 0;
    RecKind slot_kind_ = kRecCommit;
    uint32_t slot_count_ = 0;
    size_t slots_start_ = 0;
    bool finished_ = false;
    bool init_written_ = false;

    const uint64_t* words_ = nullptr;          // instance word buffer
    std::vector<uint32_t> in_off_;             // per input id: word offset
    std::vector<uint32_t> in_width_;
    std::vector<uint32_t> in_bytes_;
    size_t input_region_words_ = 0;
    std::vector<uint32_t> q_off_;              // per Q id: word offset
    std::vector<uint32_t> q_bytes_;
    size_t max_slots_bytes_ = 0;               // reserve for one COMMIT / RESET record
    size_t max_edge_bytes_ = 0;                // reserve for one EDGE record
    std::vector<uint64_t> in_changed_;
    std::vector<uint64_t> sync_mask_;          // bit per input id: sync data input
    std::vector<uint64_t> shadow_;
};

} // namespace mate::abi
