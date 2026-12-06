#include "abi/abi_native.h"

#include "util/word_ops.h"
#include "util/source_loc.h"

#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Fully native ABI backend: no SystemVerilog frontend/slang/yaml-cpp
// dependency and no runtime model objects. Everything is built from
// GeneratedModelMetadata and generated function pointers. This is the backend
// linked into DPI simulation binaries.

namespace {

using mate::abi::GeneratedClockMetadata;
using mate::abi::GeneratedInputMetadata;
using mate::abi::GeneratedModelMetadata;
using mate::abi::GeneratedOutputMetadata;
using mate::abi::GeneratedResetMetadata;
using mate::abi::GeneratedStorageKind;
using mate::abi::GeneratedStorageMetadata;
using mate::abi::NativeWordSlot;

struct AbiInput {
    std::string leaf_name;
    int32_t width = 0;
    bool is_signed = false;
    MateInputKind kind = MATE_INPUT_ASYNC;
    int32_t clock_id = -1;
    int32_t reset_id = -1;
    size_t storage_index = 0;
};

struct AbiOutput {
    std::string leaf_name;
    int32_t width = 0;
    bool is_signed = false;
    size_t storage_index = 0;
};

struct AbiClock {
    std::string display_name;
    std::string source_leaf_name;
    size_t source_storage_index = 0;
    MateEdge active_edge = MATE_EDGE_POSEDGE;
};

struct AbiReset {
    std::string display_name;
    std::string source_leaf_name;
    size_t source_storage_index = 0;
    MateEdge active_edge = MATE_EDGE_POSEDGE;
};

struct AbiStorageSlot {
    std::string full_path;
    std::string leaf_name;
    int32_t width = 0;
    bool is_signed = false;
};

enum class AbiObservableStorageKind {
    Input,
    Output,
    Storage,
};

struct AbiObservable {
    std::string full_path;
    std::string leaf_name;
    int32_t width = 0;
    bool is_signed = false;
    AbiObservableStorageKind storage_kind = AbiObservableStorageKind::Storage;
    size_t storage_index = 0;
};

// Compile-time-constant parameter/localparam leaf. Unlike AbiObservable, its
// value is fixed at build time -- carried directly here, not via a storage
// slot -- so it never participates in mate_get_all_observables.
struct AbiParam {
    std::string module_path;
    std::string leaf_name;
    int32_t width = 0;
    bool is_signed = false;
    std::vector<uint64_t> words;
};

} // namespace

struct MateModel {
    std::vector<AbiInput> inputs;
    std::vector<AbiOutput> outputs;
    std::vector<AbiClock> clocks;
    std::vector<AbiReset> resets;
    std::vector<AbiStorageSlot> input_storage;
    std::vector<AbiStorageSlot> output_storage;
    std::vector<AbiStorageSlot> observable_storage;
    std::vector<AbiObservable> observables;
    std::vector<AbiParam> params;
    // Parallel to `observables`: each entry's word offset within the
    // mate_get_all_observables buffer (input words, then output words, then
    // storage words — the same order allocateStorage lays out per instance).
    // Aliased observables share the same offset.
    std::vector<size_t> observable_snapshot_offset;
    size_t observable_snapshot_words_total = 0;
    // See GeneratedModelMetadata::observables_enabled. False means internal
    // storage slots are never written by the generated code, so reading any
    // observable would return stale words -- the read entry points throw
    // instead.
    bool observables_enabled = true;
    size_t spill_words_count = 0;
    mate::abi::GeneratedCombinationalEvaluateFn evaluate_combinational = nullptr;
    std::vector<mate::abi::GeneratedResetApplyFn> reset_apply;
    // Per reset: positions into flopq_storage_indices of the slots it writes.
    std::vector<std::vector<size_t>> reset_written_flopq_positions;
    std::vector<mate::abi::GeneratedClockCommitFn> clock_commit;
    mate::abi::GeneratedFlopsInitFn flops_init = nullptr;
    std::vector<size_t> flopd_storage_indices;
    // Storage (observable) indices of every FlopQ leaf slot, unique. The
    // deferred-commit pending buffers cover exactly these slots.
    std::vector<size_t> flopq_storage_indices;
};

// One contiguous word buffer for a list of storage slots, with a static
// per-slot word offset (same shape as the generated spill buffer). Avoids a
// separate heap allocation per signal, which matters both for the
// unconditional per-node observable writes the generated code already does
// and for bulk-reading every slot back out for a waveform snapshot.
struct FlatWordStorage {
    std::vector<uint64_t> words;
    std::vector<size_t> offsets;
    std::vector<int32_t> counts;

    uint64_t* dataAt(size_t index) { return words.data() + offsets.at(index); }
    const uint64_t* dataAt(size_t index) const { return words.data() + offsets.at(index); }
    int32_t countAt(size_t index) const { return counts.at(index); }
    size_t offsetAt(size_t index) const { return offsets.at(index); }
    size_t totalWords() const { return words.size(); }
    size_t slotCount() const { return offsets.size(); }
};

struct MateInstance {
    const MateModel* model = nullptr;
    FlatWordStorage input_words;
    FlatWordStorage output_words;
    FlatWordStorage observable_words;
    // Contiguous cross-chunk scratch buffer; the generated code addresses it
    // with compile-time offsets.
    std::vector<uint64_t> spill_words;
    std::vector<NativeWordSlot> input_slots;
    std::vector<NativeWordSlot> output_slots;
    std::vector<NativeWordSlot> observable_slots;
    // Monotonic count of full combinational evaluations run on this instance,
    // for `mate_evaluate_count`. Every eval is a dense sweep of the whole
    // design (there is no activity scheduling), so this is the single number
    // that says how much redundant work a simulation instant is doing.
    uint64_t evaluate_count = 0;
    // Set when an input write actually changes a stored value, cleared by every
    // evaluation. Guards the settled-instance invariant that the commit-only
    // edge path depends on: flop D is only trustworthy as a pre-edge snapshot
    // while this is false. See mate_settle_if_dirty.
    bool inputs_dirty = false;
    // Pre-edge FlopD snapshot (mate_begin_edges): slots parallel to
    // observable_slots, only the model's FlopD indices are backed by words.
    // snapshot_gens is the generation vector the snapshot was taken under; it is
    // empty with snapshot_valid false until the first mate_begin_edges after init.
    std::vector<uint64_t> flopd_snapshot_words;
    std::vector<NativeWordSlot> flopd_snapshot_slots;
    bool snapshot_valid = false;
    std::vector<uint32_t> snapshot_gens;
    // Length of the generation vector, fixed by the first call that passes one
    // (-1 until then, reset by mate_instance_init); every later call must match.
    int32_t gen_count = -1;

    // Deferred (post-NBA) flop commits; see the "Deferred commit model" block in
    // mate_model_abi.h. One pending per clock domain and per reset domain. A
    // pending holds the new values of only the FlopQ slots its commit changed
    // (mask), parallel to model->flopq_storage_indices.
    struct PendingCommit {
        bool valid = false;
        // Owning wrapper process (index into the gen vector) and the value its
        // gen had when the commit ran; the pending is due once gens[gen_index]
        // differs from gen_tag.
        int32_t gen_index = -1;
        uint32_t gen_tag = 0;
        std::vector<uint8_t> mask;
        std::vector<uint64_t> words;
        std::vector<NativeWordSlot> slots;  // parallel to observable_slots; only FlopQ backed
    };
    std::vector<PendingCommit> clock_pending;
    std::vector<PendingCommit> reset_pending;
    // Scratch FlopQ-parallel slots a commit function writes into before the
    // changed slots are moved to a pending.
    std::vector<uint64_t> commit_scratch_words;
    std::vector<NativeWordSlot> commit_scratch_slots;
};

namespace {

thread_local std::string g_status_message;

int32_t wordCount(int32_t width) {
    if (width <= 0) {
        throw mate::CompilerError(std::format("Mate ABI: invalid width {}", width));
    }
    return (width + 63) / 64;
}

void setOk(MateStatus* status) {
    if (!status) return;
    status->code = MATE_STATUS_OK;
    status->message = "";
}

MateStatusCode setError(MateStatus* status, const std::string& message) {
    if (status) {
        g_status_message = message;
        status->code = MATE_STATUS_ERROR;
        status->message = g_status_message.c_str();
    }
    return MATE_STATUS_ERROR;
}

template <typename Fn>
MateStatusCode guard(MateStatus* status, Fn&& fn) {
    try {
        fn();
        setOk(status);
        return MATE_STATUS_OK;
    } catch (const std::exception& e) {
        return setError(status, e.what());
    } catch (...) {
        return setError(status, "unknown non-std::exception");
    }
}

const MateModel& checkedModel(const MateModel* model) {
    if (!model) throw mate::CompilerError("Mate ABI: model pointer is null");
    return *model;
}

MateInstance& checkedInstance(MateInstance* instance) {
    if (!instance) throw mate::CompilerError("Mate ABI: instance pointer is null");
    return *instance;
}

const MateInstance& checkedInstance(const MateInstance* instance) {
    if (!instance) throw mate::CompilerError("Mate ABI: instance pointer is null");
    return *instance;
}

// A compute-only model (mate --dpi-no-observables) never writes its internal
// storage slots, so their words are meaningless. Reading them would silently
// yield zeros/stale state and, worse, produce a plausible-looking-but-wrong
// waveform, so every observable read refuses up front.
void requireObservables(const MateModel& model, const char* entry_point) {
    if (model.observables_enabled) return;
    throw mate::CompilerError(std::format(
        "Mate ABI: {} is unavailable -- this model was generated with observables "
        "disabled (mate --dpi-no-observables), so internal signal storage is never "
        "written. Regenerate without that flag to trace or introspect it.",
        entry_point));
}

void validateWords(const char* role,
                   const char* leaf_name,
                   const uint64_t* words,
                   int32_t nwords,
                   int32_t width) {
    if (!words) {
        throw mate::CompilerError(std::format(
            "Mate ABI: {} '{}' word pointer is null", role, leaf_name));
    }
    const int32_t expected = wordCount(width);
    if (nwords != expected) {
        throw mate::CompilerError(std::format(
            "Mate ABI: {} '{}' expected {} words for width {}, got {}",
            role, leaf_name, expected, width, nwords));
    }
    const int32_t used_top_bits = width % 64;
    if (used_top_bits == 0) return;
    const uint64_t valid_mask = (uint64_t{1} << used_top_bits) - 1;
    if ((words[nwords - 1] & ~valid_mask) != 0) {
        throw mate::CompilerError(std::format(
            "Mate ABI: {} '{}' has nonzero unused high bits", role, leaf_name));
    }
}

// Returns whether the stored value actually changed. Callers writing *input*
// storage use that to maintain MateInstance::inputs_dirty: a harness re-sending
// an unchanged value (which the DPI wrapper does at every clock edge) must not
// be mistaken for a reason to re-evaluate.
bool copyWordsToStorage(const char* role,
                        const std::string& leaf_name,
                        int32_t width,
                        const uint64_t* words,
                        int32_t nwords,
                        uint64_t* storage,
                        int32_t storage_words) {
    validateWords(role, leaf_name.c_str(), words, nwords, width);
    const int32_t expected = wordCount(width);
    if (storage_words != expected) {
        throw mate::CompilerError(std::format(
            "Mate ABI: storage for {} '{}' expected {} words, has {}",
            role, leaf_name, expected, storage_words));
    }
    const bool changed = !std::equal(words, words + nwords, storage);
    std::copy(words, words + nwords, storage);
    return changed;
}

void storageToWords(const std::string& leaf_name,
                    const uint64_t* storage,
                    int32_t storage_words,
                    int32_t width,
                    uint64_t* words,
                    int32_t nwords) {
    if (!words) {
        throw mate::CompilerError(std::format(
            "Mate ABI: output '{}' word pointer is null", leaf_name));
    }
    const int32_t expected = wordCount(width);
    if (nwords != expected) {
        throw mate::CompilerError(std::format(
            "Mate ABI: output '{}' expected {} words for width {}, got {}",
            leaf_name, expected, width, nwords));
    }
    if (storage_words != expected) {
        throw mate::CompilerError(std::format(
            "Mate ABI: output '{}' storage expected {} words, has {}",
            leaf_name, expected, storage_words));
    }
    std::copy(storage, storage + storage_words, words);
}

void setStorageFromEdge(const AbiStorageSlot& slot, MateEdge edge, uint64_t* storage, int32_t storage_words) {
    const int32_t expected = wordCount(slot.width);
    if (storage_words != expected) {
        throw mate::CompilerError(std::format(
            "Mate ABI: input '{}' expected {} words, has {}",
            slot.leaf_name, expected, storage_words));
    }
    std::fill(storage, storage + storage_words, uint64_t{0});
    if (edge == MATE_EDGE_POSEDGE && storage_words > 0) storage[0] = 1;
    mate::wordops::maskTopWord(storage, static_cast<size_t>(storage_words), slot.width);
}

bool storageActiveLevel(const uint64_t* storage, int32_t storage_words, const AbiStorageSlot& slot, MateEdge active_edge) {
    if (storage_words <= 0) {
        throw mate::CompilerError(std::format("Mate ABI: input '{}' has no storage", slot.leaf_name));
    }
    return ((storage[0] & 1ULL) != 0) == (active_edge == MATE_EDGE_POSEDGE);
}

// Per-slot word offset starting at `base`, plus the total word count consumed
// (base + sum of slot widths). Used to lay out the mate_get_all_observables
// snapshot buffer (inputs, then outputs, then storage, chained) with the same
// per-slot arithmetic allocateStorage uses for the matching instance buffers,
// so the two stay consistent by construction rather than by convention.
std::vector<size_t> cumulativeWordOffsets(const std::vector<AbiStorageSlot>& slots,
                                          size_t base,
                                          size_t& total_after) {
    std::vector<size_t> offsets;
    offsets.reserve(slots.size());
    size_t offset = base;
    for (const auto& slot : slots) {
        offsets.push_back(offset);
        offset += static_cast<size_t>(wordCount(slot.width));
    }
    total_after = offset;
    return offsets;
}

FlatWordStorage allocateStorage(const std::vector<AbiStorageSlot>& slots) {
    FlatWordStorage storage;
    storage.offsets.reserve(slots.size());
    storage.counts.reserve(slots.size());
    size_t offset = 0;
    for (const auto& slot : slots) {
        const int32_t count = wordCount(slot.width);
        storage.offsets.push_back(offset);
        storage.counts.push_back(count);
        offset += static_cast<size_t>(count);
    }
    storage.words.assign(offset, uint64_t{0});
    return storage;
}

std::vector<NativeWordSlot> makeWordSlots(FlatWordStorage& storage) {
    std::vector<NativeWordSlot> slots;
    slots.reserve(storage.slotCount());
    for (size_t i = 0; i < storage.slotCount(); ++i) {
        slots.push_back(NativeWordSlot{
            .words = storage.dataAt(i),
            .nwords = storage.countAt(i),
        });
    }
    return slots;
}

// The single funnel for running the generated combinational evaluator, so
// `evaluate_count` cannot drift from reality: every eval in the ABI goes
// through here.
void evaluateAndPublish(MateInstance& instance) {
    ++instance.evaluate_count;
    instance.inputs_dirty = false;
    instance.model->evaluate_combinational(instance.input_slots, instance.output_slots,
                                           instance.observable_slots, instance.spill_words);
}

bool anyPending(const MateInstance& instance) {
    for (const auto& p : instance.clock_pending) if (p.valid) return true;
    for (const auto& p : instance.reset_pending) if (p.valid) return true;
    return false;
}

void clearPendings(MateInstance& instance) {
    for (auto* list : {&instance.clock_pending, &instance.reset_pending}) {
        for (auto& p : *list) {
            p.valid = false;
            std::fill(p.mask.begin(), p.mask.end(), uint8_t{0});
        }
    }
}

// Runs a commit/reset-apply function against scratch copies of the live FlopQ
// slots, then moves every slot whose value changed into `pending` (tagged with
// the owning process's gen value in the last mate_begin_edges snapshot). Live Q
// state is untouched. A second commit by the same process into a
// still-outstanding pending merges (later values win); both read the same
// pre-edge snapshot, so they agree. Clock domains own disjoint flops, so clock
// pendings never overlap each other.
//
// `reset_positions` (reset pendings): positions into flopq_storage_indices of
// exactly the slots the reset writes (emitted at codegen time). Those slots are
// pended with the value `fn` produced even when it equals live Q: a clock
// pending of the same generation may hold a different value for that slot, and an
// unmasked reset would lose to it at mate_sync. Reset pendings are applied
// after clock pendings, so reset dominates regardless of process order.
template <typename Fn>
void commitToPending(MateInstance& instance, MateInstance::PendingCommit& pending,
                     int32_t gen_index, Fn&& fn,
                     const std::vector<size_t>* reset_positions = nullptr) {
    if (!instance.snapshot_valid) {
        throw mate::CompilerError(
            "Mate ABI: deferred commit without a pre-edge snapshot "
            "(mate_begin_edges was not called since init)");
    }
    if (gen_index < 0 || static_cast<size_t>(gen_index) >= instance.snapshot_gens.size()) {
        throw mate::CompilerError(std::format(
            "Mate ABI: deferred commit with gen index {} outside the gen vector (length {})",
            gen_index, instance.snapshot_gens.size()));
    }
    const uint32_t tag = instance.snapshot_gens[static_cast<size_t>(gen_index)];
    if (pending.valid && pending.gen_index != gen_index) {
        throw mate::CompilerError(std::format(
            "Mate ABI: deferred commit by gen {} into a pending owned by gen {}",
            gen_index, pending.gen_index));
    }
    if (pending.valid && pending.gen_tag != tag) {
        throw mate::CompilerError(
            "Mate ABI: deferred commit while a pending from an earlier generation is unapplied "
            "(mate_sync was not called after the gen changed)");
    }
    const auto& q_indices = instance.model->flopq_storage_indices;
    for (size_t idx : q_indices) {
        const NativeWordSlot& live = instance.observable_slots[idx];
        std::copy(live.words, live.words + live.nwords, instance.commit_scratch_slots[idx].words);
    }
    fn(std::span<NativeWordSlot>(instance.commit_scratch_slots));
    std::vector<uint8_t> forced;
    if (reset_positions) {
        forced.assign(q_indices.size(), uint8_t{0});
        for (size_t k : *reset_positions) forced.at(k) = 1;
    }
    for (size_t k = 0; k < q_indices.size(); ++k) {
        const size_t idx = q_indices[k];
        const NativeWordSlot& live = instance.observable_slots[idx];
        const NativeWordSlot& scratch = instance.commit_scratch_slots[idx];
        if (reset_positions ? !forced[k]
                            : std::equal(live.words, live.words + live.nwords, scratch.words)) {
            continue;
        }
        std::copy(scratch.words, scratch.words + scratch.nwords, pending.slots[idx].words);
        pending.mask[k] = 1;
    }
    pending.valid = true;
    pending.gen_index = gen_index;
    pending.gen_tag = tag;
}

void applyPending(MateInstance& instance, MateInstance::PendingCommit& pending) {
    const auto& q_indices = instance.model->flopq_storage_indices;
    for (size_t k = 0; k < q_indices.size(); ++k) {
        if (!pending.mask[k]) continue;
        const size_t idx = q_indices[k];
        const NativeWordSlot& src = pending.slots[idx];
        const NativeWordSlot& live = instance.observable_slots[idx];
        std::copy(src.words, src.words + src.nwords, live.words);
        pending.mask[k] = 0;
    }
    pending.valid = false;
}

// Validates a caller's generation vector: non-negative length, non-null when
// non-empty, and the same length as on every earlier call since init.
void checkGens(MateInstance& instance, const uint32_t* gens, int32_t ngens) {
    if (ngens < 0 || (ngens > 0 && !gens)) {
        throw mate::CompilerError(std::format("Mate ABI: invalid gen vector (length {})", ngens));
    }
    if (instance.gen_count < 0) {
        instance.gen_count = ngens;
    } else if (instance.gen_count != ngens) {
        throw mate::CompilerError(std::format(
            "Mate ABI: gen vector length {} does not match the length {} used earlier",
            ngens, instance.gen_count));
    }
}

bool pendingDue(const MateInstance::PendingCommit& p, const uint32_t* gens) {
    return p.valid && gens[p.gen_index] != p.gen_tag;
}

// Applies every pending whose owning gen differs from its tag (clock pendings,
// then reset pendings: reset dominates). Marks the instance dirty if any was
// applied. Idempotent.
void syncPendings(MateInstance& instance, const uint32_t* gens, int32_t ngens) {
    checkGens(instance, gens, ngens);
    bool applied = false;
    for (auto* list : {&instance.clock_pending, &instance.reset_pending}) {
        for (auto& p : *list) {
            if (!pendingDue(p, gens)) continue;
            applyPending(instance, p);
            applied = true;
        }
    }
    if (applied) instance.inputs_dirty = true;
}

// Drive the clock source signal, apply sync-input updates on the active edge
// only, re-evaluate combinational logic so the flop commit sees fresh D
// values, commit FlopD -> FlopQ for this clock domain, then re-evaluate once
// more so outputs reflect the new FlopQ state.
void commitClockEdge(MateInstance& instance,
                     size_t clock_id,
                     const AbiClock& clock,
                     MateEdge edge,
                     const MateInputUpdate* updates_before_edge,
                     int32_t update_count,
                     bool evaluate_before_commit,
                     int32_t gen_index) {
    const bool active_edge = (edge == clock.active_edge);
    if (!active_edge && update_count > 0) {
        throw mate::CompilerError(std::format(
            "Mate ABI: inactive edge on clock domain '{}' cannot sample inputs",
            clock.display_name));
    }

    const AbiInput& source = instance.model->inputs.at(clock.source_storage_index);
    setStorageFromEdge(instance.model->input_storage.at(source.storage_index), edge,
                       instance.input_words.dataAt(source.storage_index),
                       instance.input_words.countAt(source.storage_index));

    if (update_count < 0) {
        throw mate::CompilerError(std::format("Mate ABI: negative update count {}", update_count));
    }
    if (update_count > 0 && !updates_before_edge) {
        throw mate::CompilerError("Mate ABI: update pointer is null");
    }
    for (int32_t i = 0; i < update_count; ++i) {
        const MateInputUpdate& update = updates_before_edge[i];
        if (update.input_id < 0 ||
            static_cast<size_t>(update.input_id) >= instance.model->inputs.size()) {
            throw mate::CompilerError(std::format(
                "Mate ABI: invalid input handle {}", update.input_id));
        }
        const AbiInput& input = instance.model->inputs.at(static_cast<size_t>(update.input_id));
        if (input.storage_index == clock.source_storage_index) continue;
        if (input.kind == MATE_INPUT_SYNC && input.clock_id != static_cast<int32_t>(clock_id)) {
            throw mate::CompilerError(std::format(
                "Mate ABI: sync input '{}' does not belong to active clock domain {}",
                input.leaf_name, clock_id));
        }
        if (copyWordsToStorage("input", input.leaf_name, input.width, update.words, update.nwords,
                               instance.input_words.dataAt(input.storage_index),
                               instance.input_words.countAt(input.storage_index))) {
            instance.inputs_dirty = true;
        }
    }

    if (active_edge) {
        // Only for the self-contained mate_apply_clock form, whose caller
        // expects the inputs it just passed to be sampled by this edge. The
        // commit-only form relies on the settled-instance invariant instead,
        // so D already holds the pre-edge values and re-deriving them here
        // would both waste a full sweep and let an earlier domain's commit
        // leak into a later one at the same instant.
        if (evaluate_before_commit) {
            evaluateAndPublish(instance);
            instance.model->clock_commit.at(clock_id)(instance.input_slots, instance.observable_slots,
                                                      instance.observable_slots);
        } else {
            // Deferred: write the domain's pending, not live Q (see mate_sync).
            commitToPending(instance, instance.clock_pending.at(clock_id), gen_index,
                            [&](std::span<NativeWordSlot> scratch) {
                instance.model->clock_commit.at(clock_id)(instance.input_slots, scratch,
                                                          instance.flopd_snapshot_slots);
            });
        }
    }
}

// Drive the reset source signal and, on the active edge, apply reset values to
// this domain's FlopQ storage.
void commitResetEdge(MateInstance& instance, size_t reset_id, const AbiReset& reset, MateEdge edge,
                     bool deferred, int32_t gen_index) {
    const AbiInput& source = instance.model->inputs.at(reset.source_storage_index);
    setStorageFromEdge(instance.model->input_storage.at(source.storage_index), edge,
                       instance.input_words.dataAt(source.storage_index),
                       instance.input_words.countAt(source.storage_index));
    if (edge == reset.active_edge) {
        if (deferred) {
            commitToPending(instance, instance.reset_pending.at(reset_id), gen_index,
                            [&](std::span<NativeWordSlot> scratch) {
                instance.model->reset_apply.at(reset_id)(scratch);
            }, &instance.model->reset_written_flopq_positions.at(reset_id));
        } else {
            instance.model->reset_apply.at(reset_id)(instance.observable_slots);
        }
    }
}

bool resetDomainActive(const MateInstance& instance, const AbiReset& reset) {
    const AbiInput& source = instance.model->inputs.at(reset.source_storage_index);
    return storageActiveLevel(instance.input_words.dataAt(source.storage_index),
                              instance.input_words.countAt(source.storage_index),
                              instance.model->input_storage.at(source.storage_index),
                              reset.active_edge);
}

void applyRawInputUpdates(MateInstance& instance, const MateInputUpdate* updates, int32_t count) {
    if (count < 0) {
        throw mate::CompilerError(std::format("Mate ABI: negative update count {}", count));
    }
    if (count > 0 && !updates) {
        throw mate::CompilerError("Mate ABI: update pointer is null");
    }
    for (int32_t i = 0; i < count; ++i) {
        const MateInputUpdate& update = updates[i];
        if (update.input_id < 0 ||
            static_cast<size_t>(update.input_id) >= instance.model->inputs.size()) {
            throw mate::CompilerError(std::format(
                "Mate ABI: invalid input handle {}", update.input_id));
        }
        const AbiInput& input = instance.model->inputs.at(static_cast<size_t>(update.input_id));
        if (copyWordsToStorage("input", input.leaf_name, input.width, update.words, update.nwords,
                               instance.input_words.dataAt(input.storage_index),
                               instance.input_words.countAt(input.storage_index))) {
            instance.inputs_dirty = true;
        }
    }
}

MatePortInfo inputInfo(int32_t id, const AbiInput& input) {
    return MatePortInfo{
        .id = id,
        .width = input.width,
        .nwords = wordCount(input.width),
        .is_signed = input.is_signed ? 1 : 0,
        .kind = input.kind,
        .clock_id = input.clock_id,
        .reset_id = input.reset_id,
    };
}

void validateClockResetReference(const char* role,
                                 std::string_view leaf_name,
                                 int32_t id,
                                 size_t count) {
    if (id == -1) return;
    if (id < 0 || static_cast<size_t>(id) >= count) {
        throw mate::CompilerError(std::format(
            "Mate ABI: generated {} '{}' references invalid domain id {}",
            role, leaf_name, id));
    }
}

size_t findGeneratedInputStorageIndex(const GeneratedModelMetadata& generated_metadata,
                                      std::string_view leaf_name) {
    for (size_t i = 0; i < generated_metadata.inputs.size(); ++i) {
        if (generated_metadata.inputs[i].leaf_name == leaf_name) return i;
    }
    throw mate::CompilerError(std::format(
        "Mate ABI: generated source input '{}' does not exist in generated input metadata",
        leaf_name));
}

std::vector<AbiClock> buildClocks(const GeneratedModelMetadata& generated_metadata) {
    std::vector<AbiClock> clocks;
    clocks.reserve(generated_metadata.clocks.size());
    for (const auto& generated : generated_metadata.clocks) {
        clocks.push_back(AbiClock{
            .display_name = std::string(generated.display_name),
            .source_leaf_name = std::string(generated.source_leaf_name),
            .source_storage_index =
                findGeneratedInputStorageIndex(generated_metadata, generated.source_leaf_name),
            .active_edge = generated.active_edge,
        });
    }
    return clocks;
}

std::vector<AbiReset> buildResets(const GeneratedModelMetadata& generated_metadata) {
    std::vector<AbiReset> resets;
    resets.reserve(generated_metadata.resets.size());
    for (const auto& generated : generated_metadata.resets) {
        resets.push_back(AbiReset{
            .display_name = std::string(generated.display_name),
            .source_leaf_name = std::string(generated.source_leaf_name),
            .source_storage_index =
                findGeneratedInputStorageIndex(generated_metadata, generated.source_leaf_name),
            .active_edge = generated.active_edge,
        });
    }
    return resets;
}

std::vector<AbiInput> buildInputs(const GeneratedModelMetadata& generated_metadata) {
    std::vector<AbiInput> inputs;
    inputs.reserve(generated_metadata.inputs.size());
    for (size_t storage_index = 0; storage_index < generated_metadata.inputs.size(); ++storage_index) {
        const auto& generated = generated_metadata.inputs.at(storage_index);
        validateClockResetReference("input", generated.leaf_name, generated.clock_id,
                                    generated_metadata.clocks.size());
        validateClockResetReference("input", generated.leaf_name, generated.reset_id,
                                    generated_metadata.resets.size());
        inputs.push_back(AbiInput{
            .leaf_name = std::string(generated.leaf_name),
            .width = generated.width,
            .is_signed = generated.is_signed,
            .kind = generated.kind,
            .clock_id = generated.clock_id,
            .reset_id = generated.reset_id,
            .storage_index = storage_index,
        });
    }
    return inputs;
}

std::vector<AbiOutput> buildOutputs(const GeneratedModelMetadata& generated_metadata) {
    std::vector<AbiOutput> outputs;
    outputs.reserve(generated_metadata.outputs.size());
    for (size_t storage_index = 0; storage_index < generated_metadata.outputs.size(); ++storage_index) {
        const auto& generated = generated_metadata.outputs.at(storage_index);
        outputs.push_back(AbiOutput{
            .leaf_name = std::string(generated.leaf_name),
            .width = generated.width,
            .is_signed = generated.is_signed,
            .storage_index = storage_index,
        });
    }
    return outputs;
}

std::vector<AbiStorageSlot> buildInputStorage(const GeneratedModelMetadata& generated_metadata) {
    std::vector<AbiStorageSlot> storage;
    storage.reserve(generated_metadata.inputs.size());
    for (const auto& input : generated_metadata.inputs) {
        storage.push_back(AbiStorageSlot{
            .full_path = std::string(input.leaf_name),
            .leaf_name = std::string(input.leaf_name),
            .width = input.width,
            .is_signed = input.is_signed,
        });
    }
    return storage;
}

std::vector<AbiStorageSlot> buildOutputStorage(const GeneratedModelMetadata& generated_metadata) {
    std::vector<AbiStorageSlot> storage;
    storage.reserve(generated_metadata.outputs.size());
    for (const auto& output : generated_metadata.outputs) {
        storage.push_back(AbiStorageSlot{
            .full_path = std::string(output.leaf_name),
            .leaf_name = std::string(output.leaf_name),
            .width = output.width,
            .is_signed = output.is_signed,
        });
    }
    return storage;
}

std::vector<AbiStorageSlot> buildObservableStorage(const GeneratedModelMetadata& generated_metadata) {
    std::vector<AbiStorageSlot> storage;
    storage.reserve(generated_metadata.storage.size());
    for (const auto& generated : generated_metadata.storage) {
        storage.push_back(AbiStorageSlot{
            .full_path = std::string(generated.full_path),
            .leaf_name = std::string(generated.leaf_name),
            .width = generated.width,
            .is_signed = generated.is_signed,
        });
    }
    return storage;
}

std::vector<AbiObservable> buildObservables(const GeneratedModelMetadata& generated_metadata) {
    std::vector<AbiObservable> observables;
    observables.reserve(generated_metadata.inputs.size() +
                        generated_metadata.outputs.size() +
                        generated_metadata.observable_names.size());

    for (size_t i = 0; i < generated_metadata.inputs.size(); ++i) {
        const auto& input = generated_metadata.inputs[i];
        observables.push_back(AbiObservable{
            .full_path = "input:" + std::string(input.leaf_name),
            .leaf_name = std::string(input.leaf_name),
            .width = input.width,
            .is_signed = input.is_signed,
            .storage_kind = AbiObservableStorageKind::Input,
            .storage_index = i,
        });
    }

    for (size_t i = 0; i < generated_metadata.outputs.size(); ++i) {
        const auto& output = generated_metadata.outputs[i];
        observables.push_back(AbiObservable{
            .full_path = "output:" + std::string(output.leaf_name),
            .leaf_name = std::string(output.leaf_name),
            .width = output.width,
            .is_signed = output.is_signed,
            .storage_kind = AbiObservableStorageKind::Output,
            .storage_index = i,
        });
    }

    // One AbiObservable per name (aliases included); storage_index points at
    // the shared physical slot in generated_metadata.storage /
    // observable_words, not at a position in this loop.
    for (const auto& name : generated_metadata.observable_names) {
        if (name.storage_index >= generated_metadata.storage.size()) {
            throw mate::CompilerError(std::format(
                "Mate ABI: observable '{}' references out-of-range storage slot {}",
                name.full_path, name.storage_index));
        }
        observables.push_back(AbiObservable{
            .full_path = std::string(name.full_path),
            .leaf_name = std::string(name.leaf_name),
            .width = name.width,
            .is_signed = name.is_signed,
            .storage_kind = AbiObservableStorageKind::Storage,
            .storage_index = name.storage_index,
        });
    }

    return observables;
}

std::vector<AbiParam> buildParams(const GeneratedModelMetadata& generated_metadata) {
    std::vector<AbiParam> params;
    params.reserve(generated_metadata.params.size());
    for (const auto& param : generated_metadata.params) {
        params.push_back(AbiParam{
            .module_path = std::string(param.module_path),
            .leaf_name = std::string(param.leaf_name),
            .width = param.width,
            .is_signed = param.is_signed,
            .words = std::vector<uint64_t>(param.words.begin(), param.words.end()),
        });
    }
    return params;
}

void populateGeneratedMetadata(MateModel& model, const GeneratedModelMetadata& generated_metadata) {
    if (!generated_metadata.evaluate_combinational) {
        throw mate::CompilerError(
            "Mate ABI: native model requires a generated evaluate_combinational function");
    }
    if (!generated_metadata.flops_init) {
        throw mate::CompilerError(
            "Mate ABI: native model requires a generated flops_init function");
    }
    model.clocks = buildClocks(generated_metadata);
    model.resets = buildResets(generated_metadata);
    model.inputs = buildInputs(generated_metadata);
    model.outputs = buildOutputs(generated_metadata);
    model.input_storage = buildInputStorage(generated_metadata);
    model.output_storage = buildOutputStorage(generated_metadata);
    model.observable_storage = buildObservableStorage(generated_metadata);
    model.observables = buildObservables(generated_metadata);
    model.params = buildParams(generated_metadata);

    size_t after_inputs = 0;
    auto input_offsets = cumulativeWordOffsets(model.input_storage, 0, after_inputs);
    size_t after_outputs = 0;
    auto output_offsets = cumulativeWordOffsets(model.output_storage, after_inputs, after_outputs);
    size_t after_storage = 0;
    auto storage_offsets = cumulativeWordOffsets(model.observable_storage, after_outputs, after_storage);
    model.observable_snapshot_words_total = after_storage;
    model.observable_snapshot_offset.reserve(model.observables.size());
    for (const auto& observable : model.observables) {
        switch (observable.storage_kind) {
            case AbiObservableStorageKind::Input:
                model.observable_snapshot_offset.push_back(input_offsets.at(observable.storage_index));
                break;
            case AbiObservableStorageKind::Output:
                model.observable_snapshot_offset.push_back(output_offsets.at(observable.storage_index));
                break;
            case AbiObservableStorageKind::Storage:
                model.observable_snapshot_offset.push_back(storage_offsets.at(observable.storage_index));
                break;
        }
    }

    model.observables_enabled = generated_metadata.observables_enabled;
    model.spill_words_count = generated_metadata.spill_words_count;
    model.evaluate_combinational = generated_metadata.evaluate_combinational;
    model.reset_apply = generated_metadata.reset_apply;
    model.clock_commit = generated_metadata.clock_commit;
    model.flops_init = generated_metadata.flops_init;
    model.flopd_storage_indices = generated_metadata.flopd_storage_indices;
    for (size_t i = 0; i < generated_metadata.storage.size(); ++i) {
        if (generated_metadata.storage[i].kind == GeneratedStorageKind::FlopQ) {
            model.flopq_storage_indices.push_back(i);
        }
    }
    for (size_t idx : model.flopd_storage_indices) {
        if (idx >= model.observable_storage.size()) {
            throw mate::CompilerError(std::format(
                "Mate ABI: FlopD storage index {} out of range", idx));
        }
    }
    if (model.reset_apply.size() != model.resets.size()) {
        throw mate::CompilerError(std::format(
            "Mate ABI: generated model has {} reset-apply functions but {} reset domains",
            model.reset_apply.size(), model.resets.size()));
    }
    if (model.clock_commit.size() != model.clocks.size()) {
        throw mate::CompilerError(std::format(
            "Mate ABI: generated model has {} clock-commit functions but {} clock domains",
            model.clock_commit.size(), model.clocks.size()));
    }
    if (generated_metadata.reset_written_storage_indices.size() != model.resets.size()) {
        throw mate::CompilerError(std::format(
            "Mate ABI: generated model has {} reset slot lists but {} reset domains",
            generated_metadata.reset_written_storage_indices.size(), model.resets.size()));
    }
    for (const auto& slots : generated_metadata.reset_written_storage_indices) {
        std::vector<size_t> positions;
        for (size_t idx : slots) {
            auto it = std::find(model.flopq_storage_indices.begin(),
                                model.flopq_storage_indices.end(), idx);
            if (it == model.flopq_storage_indices.end()) {
                throw mate::CompilerError(std::format(
                    "Mate ABI: reset writes storage slot {} which is not a FlopQ slot", idx));
            }
            positions.push_back(static_cast<size_t>(it - model.flopq_storage_indices.begin()));
        }
        model.reset_written_flopq_positions.push_back(std::move(positions));
    }
    for (const auto& fn : model.reset_apply) {
        if (!fn) throw mate::CompilerError("Mate ABI: generated model has a null reset-apply function");
    }
    for (const auto& fn : model.clock_commit) {
        if (!fn) throw mate::CompilerError("Mate ABI: generated model has a null clock-commit function");
    }
}

} // namespace

namespace mate::abi {

MateStatusCode createNativeModel(const GeneratedModelMetadata& generated_metadata,
                                 const MateModel** out_model,
                                 MateStatus* status) {
    return guard(status, [&]() {
        if (!out_model) throw CompilerError("Mate ABI: model output pointer is null");
        auto model = std::make_unique<MateModel>();
        populateGeneratedMetadata(*model, generated_metadata);
        *out_model = model.release();
    });
}

} // namespace mate::abi

extern "C" {

MateStatusCode mate_model_destroy(const MateModel* model, MateStatus* status) {
    return guard(status, [&]() {
        delete model;
    });
}

MateStatusCode mate_instance_create(const MateModel* model,
                                    const char* /*instance_name*/,
                                    MateInstance** out_instance,
                                    MateStatus* status) {
    return guard(status, [&]() {
        const MateModel& checked_model = checkedModel(model);
        if (!out_instance) {
            throw mate::CompilerError("Mate ABI: instance output pointer is null");
        }
        auto instance = std::make_unique<MateInstance>();
        instance->model = &checked_model;
        instance->input_words = allocateStorage(checked_model.input_storage);
        instance->output_words = allocateStorage(checked_model.output_storage);
        instance->observable_words = allocateStorage(checked_model.observable_storage);
        instance->spill_words.assign(checked_model.spill_words_count, 0);
        instance->input_slots = makeWordSlots(instance->input_words);
        instance->output_slots = makeWordSlots(instance->output_words);
        instance->observable_slots = makeWordSlots(instance->observable_words);
        {
            MateInstance& inst = *instance;
            inst.flopd_snapshot_slots.assign(inst.observable_slots.size(), NativeWordSlot{});
            size_t total = 0;
            for (size_t idx : checked_model.flopd_storage_indices) {
                total += static_cast<size_t>(inst.observable_slots.at(idx).nwords);
            }
            inst.flopd_snapshot_words.assign(total, 0);
            size_t offset = 0;
            for (size_t idx : checked_model.flopd_storage_indices) {
                const int32_t n = inst.observable_slots.at(idx).nwords;
                inst.flopd_snapshot_slots.at(idx) =
                    NativeWordSlot{inst.flopd_snapshot_words.data() + offset, n};
                offset += static_cast<size_t>(n);
            }
        }
        {
            // Deferred-commit buffers: FlopQ-parallel sparse slot tables.
            MateInstance& inst = *instance;
            size_t total = 0;
            for (size_t idx : checked_model.flopq_storage_indices) {
                total += static_cast<size_t>(inst.observable_slots.at(idx).nwords);
            }
            auto layout = [&](std::vector<uint64_t>& words, std::vector<NativeWordSlot>& slots) {
                words.assign(total, 0);
                slots.assign(inst.observable_slots.size(), NativeWordSlot{});
                size_t offset = 0;
                for (size_t idx : checked_model.flopq_storage_indices) {
                    const int32_t n = inst.observable_slots.at(idx).nwords;
                    slots.at(idx) = NativeWordSlot{words.data() + offset, n};
                    offset += static_cast<size_t>(n);
                }
            };
            layout(inst.commit_scratch_words, inst.commit_scratch_slots);
            inst.clock_pending.resize(checked_model.clocks.size());
            inst.reset_pending.resize(checked_model.resets.size());
            for (auto* list : {&inst.clock_pending, &inst.reset_pending}) {
                for (auto& pending : *list) {
                    layout(pending.words, pending.slots);
                    pending.mask.assign(checked_model.flopq_storage_indices.size(), 0);
                }
            }
        }
        *out_instance = instance.release();
    });
}

MateStatusCode mate_instance_destroy(MateInstance* instance, MateStatus* status) {
    return guard(status, [&]() {
        delete instance;
    });
}

MateStatusCode mate_instance_init(MateInstance* instance,
                                  MateFlopsInitial flops_initial,
                                  int32_t use_initial_values,
                                  uint64_t seed,
                                  const MateInputUpdate* async_inputs,
                                  int32_t async_count,
                                  const MateInputUpdate* sync_inputs,
                                  int32_t sync_count,
                                  MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        std::mt19937_64 rng(seed);
        checked.snapshot_valid = false;
        checked.snapshot_gens.clear();
        checked.gen_count = -1;
        clearPendings(checked);
        checked.model->flops_init(checked.observable_slots, flops_initial,
                                  use_initial_values != 0, rng);
        applyRawInputUpdates(checked, async_inputs, async_count);
        applyRawInputUpdates(checked, sync_inputs, sync_count);
        // Reset-at-power-up: apply every reset domain that reads active right
        // after the initial inputs are set, before the first combinational
        // evaluation.
        for (size_t i = 0; i < checked.model->resets.size(); ++i) {
            const AbiReset& reset = checked.model->resets.at(i);
            if (resetDomainActive(checked, reset)) {
                checked.model->reset_apply.at(i)(checked.observable_slots);
            }
        }
        evaluateAndPublish(checked);
    });
}

int32_t mate_input_id(const MateModel* model, const char* leaf_name) {
    try {
        if (!leaf_name) return -1;
        const auto& inputs = checkedModel(model).inputs;
        for (size_t i = 0; i < inputs.size(); ++i) {
            if (inputs[i].leaf_name == leaf_name) return static_cast<int32_t>(i);
        }
        return -1;
    } catch (...) {
        return -1;
    }
}

int32_t mate_output_id(const MateModel* model, const char* leaf_name) {
    try {
        if (!leaf_name) return -1;
        const auto& outputs = checkedModel(model).outputs;
        for (size_t i = 0; i < outputs.size(); ++i) {
            if (outputs[i].leaf_name == leaf_name) return static_cast<int32_t>(i);
        }
        return -1;
    } catch (...) {
        return -1;
    }
}

int32_t mate_observable_id(const MateModel* model, const char* full_path) {
    try {
        if (!full_path) return -1;
        const auto& observables = checkedModel(model).observables;
        for (size_t i = 0; i < observables.size(); ++i) {
            if (observables[i].full_path == full_path) return static_cast<int32_t>(i);
        }
        return -1;
    } catch (...) {
        return -1;
    }
}

int32_t mate_observable_count(const MateModel* model) {
    try {
        return static_cast<int32_t>(checkedModel(model).observables.size());
    } catch (...) {
        return -1;
    }
}

const char* mate_observable_full_path(const MateModel* model, int32_t observable_id) {
    try {
        const auto& observables = checkedModel(model).observables;
        if (observable_id < 0 || static_cast<size_t>(observable_id) >= observables.size()) {
            return nullptr;
        }
        return observables.at(static_cast<size_t>(observable_id)).full_path.c_str();
    } catch (...) {
        return nullptr;
    }
}

const char* mate_observable_leaf_name(const MateModel* model, int32_t observable_id) {
    try {
        const auto& observables = checkedModel(model).observables;
        if (observable_id < 0 || static_cast<size_t>(observable_id) >= observables.size()) {
            return nullptr;
        }
        return observables.at(static_cast<size_t>(observable_id)).leaf_name.c_str();
    } catch (...) {
        return nullptr;
    }
}

int32_t mate_observable_snapshot_offset(const MateModel* model, int32_t observable_id) {
    try {
        const auto& checked = checkedModel(model);
        if (observable_id < 0 ||
            static_cast<size_t>(observable_id) >= checked.observable_snapshot_offset.size()) {
            return -1;
        }
        return static_cast<int32_t>(checked.observable_snapshot_offset.at(static_cast<size_t>(observable_id)));
    } catch (...) {
        return -1;
    }
}

int32_t mate_observable_snapshot_words_total(const MateModel* model) {
    try {
        return static_cast<int32_t>(checkedModel(model).observable_snapshot_words_total);
    } catch (...) {
        return -1;
    }
}

int32_t mate_param_count(const MateModel* model) {
    try {
        return static_cast<int32_t>(checkedModel(model).params.size());
    } catch (...) {
        return -1;
    }
}

const char* mate_param_module_path(const MateModel* model, int32_t param_id) {
    try {
        const auto& params = checkedModel(model).params;
        if (param_id < 0 || static_cast<size_t>(param_id) >= params.size()) return nullptr;
        return params.at(static_cast<size_t>(param_id)).module_path.c_str();
    } catch (...) {
        return nullptr;
    }
}

const char* mate_param_leaf_name(const MateModel* model, int32_t param_id) {
    try {
        const auto& params = checkedModel(model).params;
        if (param_id < 0 || static_cast<size_t>(param_id) >= params.size()) return nullptr;
        return params.at(static_cast<size_t>(param_id)).leaf_name.c_str();
    } catch (...) {
        return nullptr;
    }
}

MateStatusCode mate_param_info(const MateModel* model,
                               int32_t param_id,
                               MateParamInfo* out_info,
                               MateStatus* status) {
    return guard(status, [&]() {
        const MateModel& checked = checkedModel(model);
        if (!out_info) throw mate::CompilerError("Mate ABI: param info output pointer is null");
        if (param_id < 0 || static_cast<size_t>(param_id) >= checked.params.size()) {
            throw mate::CompilerError(std::format("Mate ABI: invalid param handle {}", param_id));
        }
        const auto& param = checked.params.at(static_cast<size_t>(param_id));
        *out_info = MateParamInfo{
            .width = param.width,
            .nwords = wordCount(param.width),
            .is_signed = param.is_signed ? 1 : 0,
        };
    });
}

MateStatusCode mate_param_value(const MateModel* model,
                                int32_t param_id,
                                uint64_t* words,
                                int32_t nwords,
                                MateStatus* status) {
    return guard(status, [&]() {
        const MateModel& checked = checkedModel(model);
        if (param_id < 0 || static_cast<size_t>(param_id) >= checked.params.size()) {
            throw mate::CompilerError(std::format("Mate ABI: invalid param handle {}", param_id));
        }
        const auto& param = checked.params.at(static_cast<size_t>(param_id));
        validateWords("param", param.leaf_name.c_str(), words, nwords, param.width);
        if (param.words.size() != static_cast<size_t>(nwords)) {
            throw mate::CompilerError(std::format(
                "Mate ABI: param '{}' has {} stored words but expected {}",
                param.leaf_name, param.words.size(), nwords));
        }
        std::copy(param.words.begin(), param.words.end(), words);
    });
}

int32_t mate_clock_id(const MateModel* model, const char* display_or_leaf_name) {
    try {
        if (!display_or_leaf_name) return -1;
        const auto& clocks = checkedModel(model).clocks;
        for (size_t i = 0; i < clocks.size(); ++i) {
            const auto& clock = clocks[i];
            if (clock.display_name == display_or_leaf_name) {
                return static_cast<int32_t>(i);
            }
            if (clock.source_leaf_name == display_or_leaf_name) return static_cast<int32_t>(i);
        }
        return -1;
    } catch (...) {
        return -1;
    }
}

int32_t mate_reset_id(const MateModel* model, const char* display_or_leaf_name) {
    try {
        if (!display_or_leaf_name) return -1;
        const auto& resets = checkedModel(model).resets;
        for (size_t i = 0; i < resets.size(); ++i) {
            const auto& reset = resets[i];
            if (reset.display_name == display_or_leaf_name) {
                return static_cast<int32_t>(i);
            }
            if (reset.source_leaf_name == display_or_leaf_name) return static_cast<int32_t>(i);
        }
        return -1;
    } catch (...) {
        return -1;
    }
}

MateStatusCode mate_input_info(const MateModel* model,
                               int32_t input_id,
                               MatePortInfo* out_info,
                               MateStatus* status) {
    return guard(status, [&]() {
        const MateModel& checked = checkedModel(model);
        if (!out_info) throw mate::CompilerError("Mate ABI: input info output pointer is null");
        if (input_id < 0 || static_cast<size_t>(input_id) >= checked.inputs.size()) {
            throw mate::CompilerError(std::format("Mate ABI: invalid input handle {}", input_id));
        }
        *out_info = inputInfo(input_id, checked.inputs.at(static_cast<size_t>(input_id)));
    });
}

MateStatusCode mate_output_info(const MateModel* model,
                                int32_t output_id,
                                MatePortInfo* out_info,
                                MateStatus* status) {
    return guard(status, [&]() {
        const MateModel& checked = checkedModel(model);
        if (!out_info) throw mate::CompilerError("Mate ABI: output info output pointer is null");
        if (output_id < 0 || static_cast<size_t>(output_id) >= checked.outputs.size()) {
            throw mate::CompilerError(std::format("Mate ABI: invalid output handle {}", output_id));
        }
        const auto& output = checked.outputs.at(static_cast<size_t>(output_id));
        *out_info = MatePortInfo{
            .id = output_id,
            .width = output.width,
            .nwords = wordCount(output.width),
            .is_signed = output.is_signed ? 1 : 0,
            .kind = MATE_INPUT_ASYNC,
            .clock_id = -1,
            .reset_id = -1,
        };
    });
}

MateStatusCode mate_observable_info(const MateModel* model,
                                    int32_t observable_id,
                                    MatePortInfo* out_info,
                                    MateStatus* status) {
    return guard(status, [&]() {
        const MateModel& checked = checkedModel(model);
        if (!out_info) throw mate::CompilerError("Mate ABI: observable info output pointer is null");
        if (observable_id < 0 || static_cast<size_t>(observable_id) >= checked.observables.size()) {
            throw mate::CompilerError(std::format("Mate ABI: invalid observable handle {}", observable_id));
        }
        const auto& observable = checked.observables.at(static_cast<size_t>(observable_id));
        *out_info = MatePortInfo{
            .id = observable_id,
            .width = observable.width,
            .nwords = wordCount(observable.width),
            .is_signed = observable.is_signed ? 1 : 0,
            .kind = MATE_INPUT_ASYNC,
            .clock_id = -1,
            .reset_id = -1,
        };
    });
}

MateStatusCode mate_set_input(MateInstance* instance,
                              int32_t input_id,
                              const uint64_t* words,
                              int32_t nwords,
                              MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        if (input_id < 0 || static_cast<size_t>(input_id) >= checked.model->inputs.size()) {
            throw mate::CompilerError(std::format("Mate ABI: invalid input handle {}", input_id));
        }
        const auto& input = checked.model->inputs.at(static_cast<size_t>(input_id));
        copyWordsToStorage("input", input.leaf_name, input.width, words, nwords,
                           checked.input_words.dataAt(input.storage_index),
                           checked.input_words.countAt(input.storage_index));
        evaluateAndPublish(checked);
    });
}

MateStatusCode mate_set_inputs(MateInstance* instance,
                               const MateInputUpdate* updates,
                               int32_t update_count,
                               MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        applyRawInputUpdates(checked, updates, update_count);
        evaluateAndPublish(checked);
    });
}

MateStatusCode mate_record_inputs(MateInstance* instance,
                                  const MateInputUpdate* updates,
                                  int32_t update_count,
                                  MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        applyRawInputUpdates(checked, updates, update_count);
    });
}

const AbiClock& checkedClock(const MateInstance& instance, int32_t clock_id) {
    if (clock_id < 0 || static_cast<size_t>(clock_id) >= instance.model->clocks.size()) {
        throw mate::CompilerError(std::format("Mate ABI: invalid clock handle {}", clock_id));
    }
    return instance.model->clocks.at(static_cast<size_t>(clock_id));
}

const AbiReset& checkedReset(const MateInstance& instance, int32_t reset_id) {
    if (reset_id < 0 || static_cast<size_t>(reset_id) >= instance.model->resets.size()) {
        throw mate::CompilerError(std::format("Mate ABI: invalid reset handle {}", reset_id));
    }
    return instance.model->resets.at(static_cast<size_t>(reset_id));
}

MateStatusCode mate_commit_clock(MateInstance* instance,
                                 int32_t clock_id,
                                 int32_t gen_index,
                                 MateEdge edge,
                                 const MateInputUpdate* updates,
                                 int32_t update_count,
                                 MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        commitClockEdge(checked, static_cast<size_t>(clock_id),
                        checkedClock(checked, clock_id), edge, updates, update_count,
                        /*evaluate_before_commit=*/false, gen_index);
    });
}

MateStatusCode mate_commit_reset(MateInstance* instance,
                                 int32_t reset_id,
                                 int32_t gen_index,
                                 MateEdge edge,
                                 MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        commitResetEdge(checked, static_cast<size_t>(reset_id),
                        checkedReset(checked, reset_id), edge, /*deferred=*/true, gen_index);
    });
}

MateStatusCode mate_begin_edges(MateInstance* instance,
                                 const uint32_t* gens,
                                 int32_t ngens,
                                 MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        checkGens(checked, gens, ngens);
        // Same gen vector as the snapshot: same pre-NBA pass, snapshot stands.
        if (checked.snapshot_valid &&
            std::equal(gens, gens + ngens, checked.snapshot_gens.begin())) {
            return;
        }
        // A due pending must already be applied AND settled: the snapshot copies
        // live D, which is only current after mate_sync + mate_settle_if_dirty.
        for (const auto* list : {&checked.clock_pending, &checked.reset_pending}) {
            for (const auto& p : *list) {
                if (pendingDue(p, gens)) {
                    throw mate::CompilerError(
                        "Mate ABI: mate_begin_edges with an unapplied pending from an earlier "
                        "generation (call mate_sync and mate_settle_if_dirty first)");
                }
            }
        }
        for (size_t idx : checked.model->flopd_storage_indices) {
            const NativeWordSlot& src = checked.observable_slots[idx];
            const NativeWordSlot& dst = checked.flopd_snapshot_slots[idx];
            std::copy(src.words, src.words + src.nwords, dst.words);
        }
        checked.snapshot_gens.assign(gens, gens + ngens);
        checked.snapshot_valid = true;
    });
}

MateStatusCode mate_sync(MateInstance* instance,
                        const uint32_t* gens,
                        int32_t ngens,
                        MateStatus* status) {
    return guard(status, [&]() {
        syncPendings(checkedInstance(instance), gens, ngens);
    });
}

MateStatusCode mate_eval_cone(MateInstance* instance,
                              int32_t group_id,
                              const uint32_t* gens,
                              int32_t ngens,
                              const MateInputUpdate* updates,
                              int32_t update_count,
                              MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        (void)group_id;  // reserved: whole-design evaluation today, see mate_model_abi.h
        applyRawInputUpdates(checked, updates, update_count);
        syncPendings(checked, gens, ngens);
        if (checked.inputs_dirty) evaluateAndPublish(checked);
    });
}

MateStatusCode mate_settle(MateInstance* instance, MateStatus* status) {
    return guard(status, [&]() {
        evaluateAndPublish(checkedInstance(instance));
    });
}

MateStatusCode mate_settle_if_dirty(MateInstance* instance, MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        if (checked.inputs_dirty) evaluateAndPublish(checked);
    });
}

MateStatusCode mate_apply_clock(MateInstance* instance,
                                int32_t clock_id,
                                MateEdge edge,
                                const MateInputUpdate* updates_before_edge,
                                int32_t update_count,
                                MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        if (anyPending(checked)) {
            throw mate::CompilerError(
                "Mate ABI: mate_apply_clock with outstanding deferred commits (mate_sync first)");
        }
        commitClockEdge(checked, static_cast<size_t>(clock_id),
                        checkedClock(checked, clock_id), edge,
                        updates_before_edge, update_count,
                        /*evaluate_before_commit=*/true, /*gen_index=*/-1);
        evaluateAndPublish(checked);
    });
}

MateStatusCode mate_apply_reset(MateInstance* instance,
                                int32_t reset_id,
                                MateEdge edge,
                                MateStatus* status) {
    return guard(status, [&]() {
        MateInstance& checked = checkedInstance(instance);
        if (anyPending(checked)) {
            throw mate::CompilerError(
                "Mate ABI: mate_apply_reset with outstanding deferred commits (mate_sync first)");
        }
        commitResetEdge(checked, static_cast<size_t>(reset_id),
                        checkedReset(checked, reset_id), edge, /*deferred=*/false, /*gen_index=*/-1);
        evaluateAndPublish(checked);
    });
}

MateStatusCode mate_get_output(const MateInstance* instance,
                               int32_t output_id,
                               uint64_t* words,
                               int32_t nwords,
                               MateStatus* status) {
    return guard(status, [&]() {
        const MateInstance& checked = checkedInstance(instance);
        if (output_id < 0 || static_cast<size_t>(output_id) >= checked.model->outputs.size()) {
            throw mate::CompilerError(std::format("Mate ABI: invalid output handle {}", output_id));
        }
        const auto& output = checked.model->outputs.at(static_cast<size_t>(output_id));
        storageToWords(output.leaf_name,
                       checked.output_words.dataAt(output.storage_index),
                       checked.output_words.countAt(output.storage_index),
                       output.width, words, nwords);
    });
}

MateStatusCode mate_evaluate_count(const MateInstance* instance,
                                   uint64_t* out_count,
                                   MateStatus* status) {
    return guard(status, [&]() {
        const MateInstance& checked = checkedInstance(instance);
        if (!out_count) throw mate::CompilerError("Mate ABI: evaluate-count pointer is null");
        *out_count = checked.evaluate_count;
    });
}

MateStatusCode mate_get_observable(const MateInstance* instance,
                                   int32_t observable_id,
                                   uint64_t* words,
                                   int32_t nwords,
                                   MateStatus* status) {
    return guard(status, [&]() {
        const MateInstance& checked = checkedInstance(instance);
        requireObservables(*checked.model, "mate_get_observable");
        if (observable_id < 0 || static_cast<size_t>(observable_id) >= checked.model->observables.size()) {
            throw mate::CompilerError(std::format("Mate ABI: invalid observable handle {}", observable_id));
        }
        const auto& observable = checked.model->observables.at(static_cast<size_t>(observable_id));
        const uint64_t* storage = nullptr;
        int32_t storage_words = 0;
        switch (observable.storage_kind) {
            case AbiObservableStorageKind::Input:
                storage = checked.input_words.dataAt(observable.storage_index);
                storage_words = checked.input_words.countAt(observable.storage_index);
                break;
            case AbiObservableStorageKind::Output:
                storage = checked.output_words.dataAt(observable.storage_index);
                storage_words = checked.output_words.countAt(observable.storage_index);
                break;
            case AbiObservableStorageKind::Storage:
                storage = checked.observable_words.dataAt(observable.storage_index);
                storage_words = checked.observable_words.countAt(observable.storage_index);
                break;
        }
        if (!storage) {
            throw mate::CompilerError(std::format(
                "Mate ABI: observable '{}' has no backing storage", observable.full_path));
        }
        storageToWords(observable.full_path,
                       storage,
                       storage_words,
                       observable.width,
                       words,
                       nwords);
    });
}

MateStatusCode mate_get_all_observables(const MateInstance* instance,
                                        uint64_t* words,
                                        int32_t nwords,
                                        MateStatus* status) {
    return guard(status, [&]() {
        const MateInstance& checked = checkedInstance(instance);
        requireObservables(*checked.model, "mate_get_all_observables");
        const size_t total = checked.model->observable_snapshot_words_total;
        if (nwords < 0 || static_cast<size_t>(nwords) != total) {
            throw mate::CompilerError(std::format(
                "Mate ABI: snapshot buffer expected {} words, got {}", total, nwords));
        }
        if (!words) {
            throw mate::CompilerError("Mate ABI: snapshot word pointer is null");
        }
        uint64_t* dst = words;
        std::copy(checked.input_words.words.begin(), checked.input_words.words.end(), dst);
        dst += checked.input_words.words.size();
        std::copy(checked.output_words.words.begin(), checked.output_words.words.end(), dst);
        dst += checked.output_words.words.size();
        std::copy(checked.observable_words.words.begin(), checked.observable_words.words.end(), dst);
    });
}

} // extern "C"
