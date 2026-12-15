#pragma once

// Reader for MATE_DPI_RECORD recordings (format: src/abi/dpi_recording_format.md), plus the
// state model every replay stage shares: a "state" is the value of every input and every
// recorded flop Q slot, and applying a record is a word store (no evaluation).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mate::replay {

enum RecKind : uint8_t { kInit = 0, kEdge = 1, kCommit = 2, kReset = 3, kAsync = 4, kEnd = 5 };

struct InputDesc {
    std::string leaf_name;
    std::string full_path;
    uint32_t width = 0;
    bool is_signed = false;
    uint8_t kind = 0;  // 0 async data, 1 sync data, 2 clock, 3 reset
    int32_t clock_id = -1;
    int32_t reset_id = -1;
    uint32_t word_offset = 0;
};

struct ClockDesc {
    std::string display_name;
    uint32_t source_input = 0;
    uint8_t active_edge = 0;
    std::vector<uint32_t> sync_inputs;
    std::vector<uint32_t> qslots;
};

struct ResetDesc {
    std::string display_name;
    uint32_t source_input = 0;
    uint8_t active_edge = 0;
    std::vector<uint32_t> qslots;
};

struct QNameDesc {
    std::string full_path;
    std::string leaf_name;
};

struct QDesc {
    uint32_t width = 0;
    bool is_signed = false;
    uint32_t word_offset = 0;
    int32_t clock_id = -1;
    std::vector<QNameDesc> names;
};

struct RecHeader {
    uint16_t version = 0;
    std::string mate_version, ir_hash, layout_hash, top, top_params;
    int64_t time_unit_exp = 0;
    int64_t time_precision_exp = 0;
    bool observables_enabled = true;
    uint8_t flops_initial_mode = 0;
    bool use_initial_values = false;
    uint8_t strict_flop_init = 0;
    std::vector<InputDesc> inputs;
    std::vector<ClockDesc> clocks;
    std::vector<ResetDesc> resets;
    std::vector<QDesc> qslots;
    size_t nparams = 0;
    size_t records_offset = 0;  // file offset of the first record
};

// One decoded record frame. 'p' points past the leading dt varint.
struct Rec {
    uint8_t kind = 0;
    const uint8_t* p = nullptr;
    const uint8_t* end = nullptr;
    uint64_t off = 0;       // file offset of the record
    uint64_t next_off = 0;  // file offset of the following record
    int64_t time = 0;       // absolute time
};

// Position of a sequential read.
struct Cursor {
    uint64_t off = 0;
    uint64_t rec_no = 0;
    int64_t last_time = 0;
};

// Bounded little-endian / varint reader over a payload.
struct Payload {
    const uint8_t* p;
    const uint8_t* e;
    uint64_t varint();
    int64_t svarint();
    uint8_t u8();
    const uint8_t* bytes(size_t n);
    bool done() const { return p == e; }
};

class RecFile {
public:
    // Maps the file and parses the header; throws CompilerError on a bad magic / version /
    // endianness / header.
    static std::unique_ptr<RecFile> open(const std::string& path);
    ~RecFile();
    RecFile(const RecFile&) = delete;
    RecFile& operator=(const RecFile&) = delete;

    const std::string& path() const { return path_; }
    const uint8_t* data() const { return data_; }
    size_t size() const { return size_; }
    const RecHeader& header() const { return hdr_; }

    // The header bytes (magic through the end of the header body).
    const uint8_t* headerBytes() const { return data_; }
    size_t headerSize() const { return hdr_.records_offset; }

    // Cursor at the first record.
    Cursor begin() const { return Cursor{hdr_.records_offset, 0, 0}; }
    // Reads the record at the cursor and advances it. False at EOF or at a torn (incomplete)
    // final record; 'torn' is then set when bytes remain.
    bool next(Cursor& cur, Rec& rec, bool* torn = nullptr) const;

    // FNV-style 64-bit hash of the whole file (the index binding).
    uint64_t contentHash() const;

private:
    RecFile() = default;
    std::string path_;
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    int fd_ = -1;
    RecHeader hdr_;
};

// Parses a header (magic through body) out of raw bytes; throws on malformed input.
RecHeader parseHeader(const uint8_t* data, size_t size);

// Word offsets of every input and Q slot inside some word array, plus their widths.
struct StateMap {
    std::vector<uint32_t> in_off, in_width, q_off, q_width;
    size_t total_words = 0;  // 0 for a map into an instance buffer (not a compact state)
};

// Offsets as recorded in the header (the instance word buffer layout).
StateMap instanceStateMap(const RecHeader& hdr);
// A compact state: every input then every Q slot, ceil(width/64) words each.
StateMap compactStateMap(const RecHeader& hdr);

inline uint32_t wordsFor(uint32_t width) { return (width + 63) / 64; }

// What applying one record touched.
struct Applied {
    bool changed = false;
    uint32_t id = 0;  // EDGE/COMMIT: clock id; RESET: reset id; ASYNC: input id
};

// Applies the record to the words array described by 'map' (INIT: every input and slot; EDGE:
// the sampled sync inputs; COMMIT / RESET: Q slots; ASYNC: one input). Throws CompilerError on a
// malformed payload.
Applied applyRecord(const RecHeader& hdr, const StateMap& map, uint64_t* words, const Rec& rec);

} // namespace mate::replay
