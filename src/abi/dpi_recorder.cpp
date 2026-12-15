#include "abi/dpi_recorder.h"

#include "abi/abi_native_internal.h"
#include "util/source_loc.h"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstdlib>
#include <format>
#include <map>
#include <mutex>

#include <fcntl.h>
#include <unistd.h>

namespace mate::abi {

namespace {

std::mutex& registryMutex() {
    static std::mutex m;
    return m;
}
std::vector<Recorder*>& registry() {
    static std::vector<Recorder*> r;
    return r;
}

std::string fnv1aHex(const uint8_t* data, size_t n) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < n; ++i) {
        h ^= data[i];
        h *= 0x100000001b3ULL;
    }
    return std::format("{:016x}", h);
}

constexpr char kMagic[8] = {'M', 'A', 'T', 'E', 'R', 'E', 'C', '\0'};

bool writeAll(int fd, const uint8_t* data, size_t n) {
    while (n > 0) {
        const ssize_t k = ::write(fd, data, n);
        if (k < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        data += k;
        n -= static_cast<size_t>(k);
    }
    return true;
}

uint32_t valueBytes(int32_t width) { return static_cast<uint32_t>((width + 7) / 8); }

// Header bytes (magic ... body) of a recording of 'model': the layout section is derived from the
// model alone (input / Q-slot word offsets are passed in, resolved against an instance).
RecBuf buildRecordingHeader(const MateModel& model, const std::vector<uint32_t>& in_off,
                            const std::vector<uint32_t>& q_off,
                            const std::map<size_t, uint32_t>& q_of_storage, const RecorderOptions& options) {
    const size_t nin = model.inputs.size();
    const size_t nq = model.rec_q_storage_indices.size();
    // ---- layout section (hashed) ----
    RecBuf layout;
    layout.varint(nin);
    for (size_t i = 0; i < nin; ++i) {
        const auto& in = model.inputs[i];
        layout.str(in.leaf_name);
        layout.str("input:" + in.leaf_name);
        layout.varint(static_cast<uint64_t>(in.width));
        layout.put8(in.is_signed ? 1 : 0);
        layout.put8(static_cast<uint8_t>(in.kind));
        layout.svarint(in.clock_id);
        layout.svarint(in.reset_id);
        layout.varint(in_off[i]);
    }
    layout.varint(model.clocks.size());
    for (size_t c = 0; c < model.clocks.size(); ++c) {
        const auto& clock = model.clocks[c];
        layout.str(clock.display_name);
        layout.varint(clock.source_storage_index);
        layout.put8(static_cast<uint8_t>(clock.active_edge));
        std::vector<uint32_t> ins;
        for (size_t i = 0; i < nin; ++i) {
            if (model.inputs[i].kind == MATE_INPUT_SYNC && model.inputs[i].clock_id == static_cast<int32_t>(c)) {
                ins.push_back(static_cast<uint32_t>(i));
            }
        }
        layout.varint(ins.size());
        for (uint32_t i : ins) layout.varint(i);
        layout.varint(model.clock_pending_storage_indices.at(c).size());
        for (size_t idx : model.clock_pending_storage_indices.at(c)) layout.varint(q_of_storage.at(idx));
    }
    layout.varint(model.resets.size());
    for (size_t r = 0; r < model.resets.size(); ++r) {
        const auto& reset = model.resets[r];
        layout.str(reset.display_name);
        layout.varint(reset.source_storage_index);
        layout.put8(static_cast<uint8_t>(reset.active_edge));
        const auto& slots = model.reset_written_storage_indices.at(r);
        layout.varint(slots.size());
        for (size_t idx : slots) layout.varint(q_of_storage.at(idx));
    }
    std::map<size_t, std::vector<const detail::AbiObservable*>> names_of_storage;
    for (const auto& obs : model.observables) {
        if (obs.storage_kind == detail::AbiObservableStorageKind::Storage) {
            names_of_storage[obs.storage_index].push_back(&obs);
        }
    }
    std::vector<int32_t> clock_of_q(nq, -1);
    for (size_t c = 0; c < model.clock_pending_storage_indices.size(); ++c) {
        for (size_t idx : model.clock_pending_storage_indices[c]) clock_of_q[q_of_storage.at(idx)] = static_cast<int32_t>(c);
    }
    layout.varint(nq);
    for (size_t q = 0; q < nq; ++q) {
        const size_t idx = model.rec_q_storage_indices[q];
        const auto& slot = model.observable_storage.at(idx);
        layout.varint(static_cast<uint64_t>(slot.width));
        layout.put8(slot.is_signed ? 1 : 0);
        layout.varint(q_off[q]);
        layout.svarint(clock_of_q[q]);
        const auto it = names_of_storage.find(idx);
        const size_t count = it == names_of_storage.end() ? 0 : it->second.size();
        layout.varint(count);
        if (count) {
            for (const auto* obs : it->second) {
                layout.str(obs->full_path);
                layout.str(obs->leaf_name);
            }
        }
    }
    layout.varint(model.params.size());
    for (const auto& param : model.params) {
        layout.str(param.module_path);
        layout.str(param.leaf_name);
        layout.varint(static_cast<uint64_t>(param.width));
        layout.put8(param.is_signed ? 1 : 0);
        layout.varint(param.words.size());
        for (uint64_t w : param.words) layout.u64le(w);
    }

    // ---- header body ----
    RecBuf body;
    body.str(options.mate_version);
    body.str(options.ir_hash);
    body.str(fnv1aHex(layout.data(), layout.size()));
    body.str(options.top);
    body.str(options.top_params);
    body.svarint(options.time_unit_exp);
    body.svarint(options.time_precision_exp);
    body.put8(options.observables_enabled ? 1 : 0);
    body.put8(options.flops_initial_mode);
    body.put8(options.use_initial_values ? 1 : 0);
    body.put8(options.strict_flop_init);
    body.bytes(layout.data(), layout.size());

    RecBuf head;
    head.bytes(kMagic, 8);
    const uint16_t version = kRecFormatVersion;
    head.bytes(&version, 2);
    head.put8(1);  // little-endian
    head.put8(0);
    head.u64le(body.size());
    head.bytes(body.data(), body.size());

    return head;
}

} // namespace

void Recorder::flushAll() noexcept {
    try {
        std::lock_guard<std::mutex> lock(registryMutex());
        for (Recorder* r : registry()) {
            if (!r->finished_) r->flush();
        }
    } catch (...) {
    }
}

std::unique_ptr<Recorder> Recorder::open(const MateModel& model, MateInstance& instance,
                                         const RecorderOptions& options) {
    if constexpr (std::endian::native != std::endian::little) {
        throw CompilerError("Mate DPI recording: big-endian hosts are not supported");
    }
    if (model.rec_q_storage_indices.empty() && !model.clock_pending_storage_indices.empty()) {
        bool any = false;
        for (const auto& block : model.clock_pending_storage_indices) any |= !block.empty();
        if (any) throw CompilerError("Mate DPI recording: the generated model has no recording tables");
    }
    std::unique_ptr<Recorder> rec(new Recorder());
    rec->path_ = options.path;
    rec->words_ = instance.words.data();

    const size_t nin = model.inputs.size();
    rec->in_off_.resize(nin);
    rec->in_bytes_.resize(nin);
    rec->in_width_.resize(nin);
    rec->sync_mask_.assign((nin + 63) / 64, 0);
    rec->in_changed_.assign((nin + 63) / 64, 0);
    for (size_t i = 0; i < nin; ++i) {
        const auto& in = model.inputs[i];
        rec->in_off_[i] = static_cast<uint32_t>(instance.input_words.dataAt(in.storage_index) - rec->words_);
        rec->in_bytes_[i] = valueBytes(in.width);
        rec->in_width_[i] = static_cast<uint32_t>(in.width);
        if (in.kind == MATE_INPUT_SYNC) rec->sync_mask_[i >> 6] |= uint64_t{1} << (i & 63);
    }
    rec->input_region_words_ = instance.input_words.totalWords();
    rec->shadow_.assign(rec->input_region_words_, 0);

    const size_t nq = model.rec_q_storage_indices.size();
    rec->q_off_.resize(nq);
    rec->q_bytes_.resize(nq);
    std::map<size_t, uint32_t> q_of_storage;
    for (size_t q = 0; q < nq; ++q) {
        const size_t idx = model.rec_q_storage_indices[q];
        rec->q_off_[q] = static_cast<uint32_t>(instance.observable_words.dataAt(idx) - rec->words_);
        rec->q_bytes_[q] = valueBytes(model.observable_storage.at(idx).width);
        if (!q_of_storage.emplace(idx, static_cast<uint32_t>(q)).second) {
            throw CompilerError("Mate DPI recording: duplicate Q slot in the recording table");
        }
    }

    rec->max_edge_bytes_ = 64;
    for (size_t i = 0; i < nin; ++i) rec->max_edge_bytes_ += 5 + rec->in_bytes_[i] + 8;
    rec->max_slots_bytes_ = 64;
    for (size_t q = 0; q < nq; ++q) rec->max_slots_bytes_ += 5 + rec->q_bytes_[q] + 8;

    const RecBuf head = buildRecordingHeader(model, rec->in_off_, rec->q_off_, q_of_storage, options);

    rec->fd_ = ::open(options.path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (rec->fd_ < 0) {
        throw CompilerError(std::format("Mate DPI recording: cannot open '{}' for writing: {}", options.path,
                                        std::strerror(errno)));
    }
    if (!writeAll(rec->fd_, head.data(), head.size())) {
        throw CompilerError(std::format("Mate DPI recording: cannot write header to '{}'", options.path));
    }
    {
        static std::once_flag once;
        std::call_once(once, [] { std::atexit([] { Recorder::flushAll(); }); });
        std::lock_guard<std::mutex> lock(registryMutex());
        registry().push_back(rec.get());
    }
    return rec;
}

std::vector<uint8_t> Recorder::expectedHeader(const MateModel& model, const MateInstance& instance,
                                             const RecorderOptions& options) {
    const uint64_t* words = instance.words.data();
    std::vector<uint32_t> in_off(model.inputs.size());
    for (size_t i = 0; i < in_off.size(); ++i) {
        in_off[i] = static_cast<uint32_t>(instance.input_words.dataAt(model.inputs[i].storage_index) - words);
    }
    std::vector<uint32_t> q_off(model.rec_q_storage_indices.size());
    std::map<size_t, uint32_t> q_of_storage;
    for (size_t q = 0; q < q_off.size(); ++q) {
        const size_t idx = model.rec_q_storage_indices[q];
        q_off[q] = static_cast<uint32_t>(instance.observable_words.dataAt(idx) - words);
        q_of_storage.emplace(idx, static_cast<uint32_t>(q));
    }
    const RecBuf head = buildRecordingHeader(model, in_off, q_off, q_of_storage, options);
    return std::vector<uint8_t>(head.data(), head.data() + head.size());
}

Recorder::~Recorder() {
    finish();
    std::lock_guard<std::mutex> lock(registryMutex());
    auto& r = registry();
    r.erase(std::remove(r.begin(), r.end(), this), r.end());
}

void Recorder::flush() {
    if (fd_ < 0) return;
    // write(2) at a record boundary straight from the buffer: what is in the file is always a whole
    // number of records, and it is in the kernel (survives kill -9) once this returns.
    if (out_.size() != 0) {
        if (!writeAll(fd_, out_.data(), out_.size())) {
            throw CompilerError(std::format("Mate DPI recording: write to '{}' failed: {}", path_, std::strerror(errno)));
        }
        out_.clear();
    }
    records_since_flush_ = 0;
}

void Recorder::endRecordLong(RecKind kind) {
    const size_t len = out_.size() - rec_start_ - 1;
    {
        uint8_t tmp[10];
        size_t k = 0;
        uint64_t v = len;
        while (v >= 0x80) {
            tmp[k++] = static_cast<uint8_t>(v | 0x80);
            v >>= 7;
        }
        tmp[k++] = static_cast<uint8_t>(v);
        out_.insert(rec_start_ + 1, tmp, k);
        out_.data()[rec_start_] = static_cast<uint8_t>(kind | (31u << 3));
    }
    if (++records_since_flush_ >= kFlushRecords || out_.size() >= kFlushBytes) flush();
}

void Recorder::writeInit(uint64_t time, uint64_t seed, uint8_t flops_initial_mode, bool use_initial_values) {
    if (init_written_) throw CompilerError("Mate DPI recording: INIT written twice");
    beginRecord();
    putTime(time);
    out_.varint(seed);
    out_.put8(flops_initial_mode);
    out_.put8(use_initial_values ? 1 : 0);
    for (size_t i = 0; i < in_off_.size(); ++i) out_.value(words_ + in_off_[i], in_bytes_[i]);
    for (size_t q = 0; q < q_off_.size(); ++q) out_.value(words_ + q_off_[q], q_bytes_[q]);
    endRecord(kRecInit);
    flush();
    std::copy(words_, words_ + input_region_words_, shadow_.begin());
    std::fill(in_changed_.begin(), in_changed_.end(), uint64_t{0});
    init_written_ = true;
}

void Recorder::writeEdge(uint64_t time, uint32_t clock) {
    out_.ensure(max_edge_bytes_);  // worst case (every sync input changed): the entries are unchecked
    beginRecord();
    putTime(time);
    out_.varintU(clock);
    for (size_t w = 0; w < in_changed_.size(); ++w) {
        uint64_t bits = in_changed_[w];
        in_changed_[w] = 0;
        bits &= sync_mask_[w];
        while (bits) {
            const uint32_t id = static_cast<uint32_t>(w * 64 + static_cast<unsigned>(__builtin_ctzll(bits)));
            bits &= bits - 1;
            out_.varintU(id);
            out_.valueU(words_ + in_off_[id], in_bytes_[id]);
        }
    }
    endRecord(kRecEdge);
}

void Recorder::writeAsyncValue(uint64_t time, uint32_t input_id, const uint64_t* words) {
    beginRecord();
    putTime(time);
    if (in_width_[input_id] == 1) {
        out_.varint((static_cast<uint64_t>(input_id) << 1) | (words[0] & 1u));
    } else {
        out_.varint(static_cast<uint64_t>(input_id) << 1);
        out_.value(words, in_bytes_[input_id]);
    }
    endRecord(kRecAsync);
}

void Recorder::finish() noexcept {
    if (finished_) return;
    finished_ = true;
    try {
        beginRecord();
        putTime(last_t_);
        endRecord(kRecEnd);
        flush();
    } catch (...) {
    }
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

} // namespace mate::abi
