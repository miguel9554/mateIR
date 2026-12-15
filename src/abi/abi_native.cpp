#include "abi/abi_native.h"
#include "abi/abi_native_internal.h"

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
using mate::abi::detail::AbiClock;
using mate::abi::detail::AbiInput;
using mate::abi::detail::AbiObservable;
using mate::abi::detail::AbiObservableStorageKind;
using mate::abi::detail::AbiOutput;
using mate::abi::detail::AbiParam;
using mate::abi::detail::AbiReset;
using mate::abi::detail::AbiStorageSlot;
using mate::abi::detail::FlatWordStorage;

} // namespace

// Deferred-commit machinery behind the glue-facing entry points declared in
// abi_native_internal.h (see the model description there).
namespace mate::abi::detail {
namespace {

bool pendingDue(const MateInstance::PendingCommit& p, const uint32_t* gens) {
    return p.valid && gens[p.gen_index] != p.gen_tag;
}

// Checks the pending ownership/order invariants for a commit by process
// `gen_index` into `pending` and returns the gen tag the commit gets (the
// process's gen value in the last beginEdges snapshot).
uint32_t commitTag(const MateInstance& instance, const MateInstance::PendingCommit& pending,
                   int32_t gen_index) {
    if (!instance.snapshot_valid) {
        throw mate::CompilerError(
            "Mate ABI: deferred commit without a pre-edge snapshot "
            "(begin-edges was not called since init)");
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
            "(sync was not called after the gen changed)");
    }
    return tag;
}

void markPending(MateInstance::PendingCommit& pending, int32_t gen_index, uint32_t tag) {
    pending.valid = true;
    pending.gen_index = gen_index;
    pending.gen_tag = tag;
}

// Stores a clock/reset source signal's level for `edge` (1 after a posedge, 0
// after a negedge). Does not mark anything dirty: the wrapper marks the regions
// that read the level as data.
void storeEdgeLevel(MateInstance& instance, size_t input_index, MateEdge edge) {
    const size_t index = instance.model->inputs[input_index].storage_index;
    uint64_t* words = instance.input_words.dataAt(index);
    std::fill(words, words + instance.input_words.countAt(index), uint64_t{0});
    if (edge == MATE_EDGE_POSEDGE) words[0] = 1;
}

} // namespace

// A clock pending block holds every FlopQ slot of its domain and is applied
// whole, so an entry must equal the value the slot should have after the
// apply: D (guard passed) or the live Q at commit time (held by an async
// reset). Between commit and apply only reset pendings write live Q, and a
// reset pending is applied after the clock pendings of the same sync (reset
// dominates); a reset released in an EARLIER sync than an overlapping clock
// pending would be overwritten by that block, so that order throws.
//
// Only a FlopQ word that actually changes dirties the regions: applying a
// pending that leaves every Q as it was (e.g. a flop re-committing its own
// value, or a clock-only step) cannot change any evaluated value.
//
// Rec (recording): the same applies through the recording variants, each reported as a
// COMMIT / RESET record stamped with the pending's edge time. Stream order = apply order
// (clock pendings first, then resets), so reset dominance replays correctly.
namespace {
template <bool Rec>
void syncApplyImpl(MateInstance& instance, const uint32_t* gens, size_t ngens) {
    const MateModel& model = *instance.model;
    bool changed = false;
    if constexpr (Rec) {
        if (!instance.rec) throw mate::CompilerError("Mate ABI: recording sync without an active recorder");
    }
    for (size_t c = 0; c < instance.clock_pending.size(); ++c) {
        auto& p = instance.clock_pending[c];
        if (!pendingDue(p, gens)) continue;
        if constexpr (Rec) {
            instance.rec->beginSlots(mate::abi::kRecCommit, p.rec_time, static_cast<uint32_t>(c), 0);
            changed |= model.clock_apply_rec[c](instance.words.data(), p.words.data(), *instance.rec);
            instance.rec->endSlots();
        } else {
            changed |= model.clock_apply[c](instance.words.data(), p.words.data());
        }
        p.valid = false;
    }
    for (size_t r = 0; r < instance.reset_pending.size(); ++r) {
        auto& p = instance.reset_pending[r];
        if (!pendingDue(p, gens)) continue;
        for (size_t c : model.reset_overlapping_clocks[r]) {
            if (instance.clock_pending[c].valid) {
                throw mate::CompilerError(std::format(
                    "Mate ABI: reset '{}' released while an outstanding commit of clock '{}' "
                    "(not yet due) would overwrite the flops it resets",
                    model.resets[r].display_name, model.clocks[c].display_name));
            }
        }
        if constexpr (Rec) {
            instance.rec->beginSlots(mate::abi::kRecReset, p.rec_time, static_cast<uint32_t>(r),
                                     model.resets[r].active_edge == MATE_EDGE_POSEDGE ? 1 : 0);
            changed |= model.reset_apply_rec[r](instance.words.data(), *instance.rec);
            instance.rec->endSlots();
        } else {
            changed |= model.reset_apply[r](instance.words.data());
        }
        p.valid = false;
    }
    if (changed) markDirty(instance, kDirtyOutputs | kDirtyD);
    instance.synced_gens.assign(gens, gens + ngens);
    instance.synced_valid = true;
}
} // namespace

void syncApply(MateInstance& instance, const uint32_t* gens, size_t ngens) {
    if (instance.rec) {
        throw mate::CompilerError(
            "Mate ABI: non-recording sync apply while +MATE_DPI_RECORD recording is active "
            "(it would change Q without a COMMIT record)");
    }
    syncApplyImpl<false>(instance, gens, ngens);
}

void syncApplyRec(MateInstance& instance, const uint32_t* gens, size_t ngens) {
    syncApplyImpl<true>(instance, gens, ngens);
}

void beginEdges(MateInstance& instance, const uint32_t* gens, size_t ngens) {
    if (instance.out_dirty || instance.d_dirty) {
        throw mate::CompilerError(
            "Mate ABI: begin-edges on an unsettled instance (settle both regions first)");
    }
    if (instance.snapshot_valid &&
        std::equal(gens, gens + ngens, instance.snapshot_gens.begin())) {
        return;
    }
    for (const auto* list : {&instance.clock_pending, &instance.reset_pending}) {
        for (const auto& p : *list) {
            if (pendingDue(p, gens)) {
                throw mate::CompilerError(
                    "Mate ABI: begin-edges with an unapplied pending from an earlier "
                    "generation (sync and settle must run first)");
            }
        }
    }
    instance.model->flopd_snapshot(instance.words.data(), instance.flopd_snapshot_words.data());
    instance.snapshot_gens.assign(gens, gens + ngens);
    instance.snapshot_valid = true;
}

// A second commit by the same process into its still-outstanding pending
// (same tag) merges: an entry is replaced only where the new commit changes
// the slot against live Q (as the first commit's untouched entries must
// survive a commit that leaves them alone, e.g. one now held by a reset).
namespace {
template <bool Rec>
void clockEdgeImpl(MateInstance& instance, size_t clock_id, MateEdge edge, int32_t gen_index, uint64_t time) {
    const MateModel& model = *instance.model;
    const AbiClock& clock = model.clocks[clock_id];
    storeEdgeLevel(instance, clock.source_storage_index, edge);
    if (edge != clock.active_edge) return;
    MateInstance::PendingCommit& pending = instance.clock_pending[clock_id];
    const uint32_t tag = commitTag(instance, pending, gen_index);
    if (!pending.valid) {
        model.clock_pend[clock_id](instance.words.data(), instance.flopd_snapshot_words.data(),
                                   pending.words.data());
    } else {
        uint64_t* scratch = instance.merge_scratch_words.data();
        model.clock_pend[clock_id](instance.words.data(), instance.flopd_snapshot_words.data(), scratch);
        const auto& indices = model.clock_pending_storage_indices[clock_id];
        const auto& offsets = model.clock_pending_offsets[clock_id];
        for (size_t k = 0; k < indices.size(); ++k) {
            const uint64_t* live = instance.observable_words.dataAt(indices[k]);
            const int32_t live_words = instance.observable_words.countAt(indices[k]);
            const uint64_t* fresh = scratch + offsets[k];
            if (std::equal(live, live + live_words, fresh)) continue;
            std::copy(fresh, fresh + live_words, pending.words.data() + offsets[k]);
        }
    }
    markPending(pending, gen_index, tag);
    if constexpr (Rec) pending.rec_time = time;
    else (void)time;
}
} // namespace

void clockEdge(MateInstance& instance, size_t clock_id, MateEdge edge, int32_t gen_index) {
    clockEdgeImpl<false>(instance, clock_id, edge, gen_index, 0);
}

void clockEdgeRec(MateInstance& instance, size_t clock_id, MateEdge edge, int32_t gen_index, uint64_t time) {
    clockEdgeImpl<true>(instance, clock_id, edge, gen_index, time);
}

// The reset values are constants, so a reset pending is only a tag: applying
// it runs reset_apply, which writes every slot the reset owns (even one whose
// live value already equals the reset value: a clock pending of the same sync
// may hold a different value for it).
namespace {
template <bool Rec>
void resetEdgeImpl(MateInstance& instance, size_t reset_id, MateEdge edge, int32_t gen_index, uint64_t time) {
    const AbiReset& reset = instance.model->resets[reset_id];
    storeEdgeLevel(instance, reset.source_storage_index, edge);
    if (edge != reset.active_edge) return;
    MateInstance::PendingCommit& pending = instance.reset_pending[reset_id];
    markPending(pending, gen_index, commitTag(instance, pending, gen_index));
    if constexpr (Rec) pending.rec_time = time;
    else (void)time;
}
} // namespace

void resetEdge(MateInstance& instance, size_t reset_id, MateEdge edge, int32_t gen_index) {
    resetEdgeImpl<false>(instance, reset_id, edge, gen_index, 0);
}

void resetEdgeRec(MateInstance& instance, size_t reset_id, MateEdge edge, int32_t gen_index, uint64_t time) {
    resetEdgeImpl<true>(instance, reset_id, edge, gen_index, time);
}

} // namespace mate::abi::detail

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

// Observable reads see the instance word buffer as is. With a dirty region
// (lazy two-region evaluation, abi_native_internal.h) some of those words are
// stale, so reads refuse instead: callers settle both regions first (the DPI
// glue's trace paths do).
void requireSettled(const MateInstance& instance, const char* entry_point) {
    if (!instance.out_dirty && !instance.d_dirty) return;
    throw mate::CompilerError(std::format(
        "Mate ABI: {} on an instance with unevaluated changes (a region is dirty); "
        "settle both regions before reading observables", entry_point));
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
// storage use that to maintain the region dirty flags: a harness re-sending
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

bool storageActiveLevel(const uint64_t* storage, int32_t storage_words, const AbiStorageSlot& slot, MateEdge active_edge) {
    if (storage_words <= 0) {
        throw mate::CompilerError(std::format("Mate ABI: input '{}' has no storage", slot.leaf_name));
    }
    return ((storage[0] & 1ULL) != 0) == (active_edge == MATE_EDGE_POSEDGE);
}

// Per-slot word offset starting at `base`, plus the total word count consumed
// (base + sum of slot widths). Used to lay out the mate_get_all_observables
// snapshot buffer (inputs, then outputs, then storage, chained) with the same
// per-slot arithmetic layoutRegion uses for the matching instance regions,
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

// One region's slot offsets (relative to the region) and word counts; base is
// set once the instance word buffer exists.
FlatWordStorage layoutRegion(const std::vector<AbiStorageSlot>& slots) {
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
    storage.total = offset;
    return storage;
}

void clearPendings(MateInstance& instance) {
    for (auto* list : {&instance.clock_pending, &instance.reset_pending}) {
        for (auto& p : *list) p.valid = false;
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
            mate::abi::detail::markDirty(instance, mate::abi::detail::kDirtyOutputs | mate::abi::detail::kDirtyD);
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
            .domain = input.kind == MATE_INPUT_SYNC ? input.clock_id : mate::abi::kGeneratedDomainAsync,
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
            .domain = output.domain,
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
            .domain = name.domain,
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
    if (!generated_metadata.evaluate_outputs || !generated_metadata.evaluate_d) {
        throw mate::CompilerError(
            "Mate ABI: native model requires generated evaluate_outputs and evaluate_d functions");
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
    model.record_info = mate::abi::detail::AbiRecordInfo{
        .module_name = std::string(generated_metadata.record_info.module_name),
        .top = std::string(generated_metadata.record_info.top),
        .top_params = std::string(generated_metadata.record_info.top_params),
        .mate_version = std::string(generated_metadata.record_info.mate_version),
        .ir_hash = std::string(generated_metadata.record_info.ir_hash),
        .strict_flop_init = generated_metadata.record_info.strict_flop_init,
    };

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
    model.word_layout = generated_metadata.word_layout;
    model.evaluate_outputs = generated_metadata.evaluate_outputs;
    model.evaluate_d = generated_metadata.evaluate_d;
    model.reset_apply = generated_metadata.reset_apply;
    model.clock_pend = generated_metadata.clock_pend;
    model.rec_q_storage_indices = generated_metadata.rec_q_storage_indices;
    model.reset_apply_rec = generated_metadata.reset_apply_rec;
    model.clock_apply_rec = generated_metadata.clock_apply_rec;
    model.reset_written_storage_indices = generated_metadata.reset_written_storage_indices;
    model.clock_apply = generated_metadata.clock_apply;
    model.clock_pending_storage_indices = generated_metadata.clock_pending_storage_indices;
    model.clock_pending_words = generated_metadata.clock_pending_words;
    model.flops_init = generated_metadata.flops_init;
    model.flopd_snapshot = generated_metadata.flopd_snapshot;
    model.flopd_snapshot_words = generated_metadata.flopd_snapshot_words;
    if (!model.flopd_snapshot) {
        throw mate::CompilerError("Mate ABI: native model requires a generated FlopD snapshot function");
    }
    auto requireStorageKind = [&](size_t idx, GeneratedStorageKind kind, const char* what) {
        if (idx >= generated_metadata.storage.size() || generated_metadata.storage[idx].kind != kind) {
            throw mate::CompilerError(std::format(
                "Mate ABI: {} storage index {} is out of range or not a {} slot", what, idx, what));
        }
        return static_cast<size_t>(wordCount(generated_metadata.storage[idx].width));
    };
    size_t flopd_words = 0;
    for (size_t idx : generated_metadata.flopd_storage_indices) {
        flopd_words += requireStorageKind(idx, GeneratedStorageKind::FlopD, "FlopD");
    }
    if (flopd_words != model.flopd_snapshot_words) {
        throw mate::CompilerError(std::format(
            "Mate ABI: FlopD snapshot has {} words, its slots need {}",
            model.flopd_snapshot_words, flopd_words));
    }
    if (model.reset_apply.size() != model.resets.size()) {
        throw mate::CompilerError(std::format(
            "Mate ABI: generated model has {} reset-apply functions but {} reset domains",
            model.reset_apply.size(), model.resets.size()));
    }
    if (model.clock_pend.size() != model.clocks.size() ||
        model.clock_apply.size() != model.clocks.size() ||
        model.clock_pending_storage_indices.size() != model.clocks.size() ||
        model.clock_pending_words.size() != model.clocks.size()) {
        throw mate::CompilerError(std::format(
            "Mate ABI: generated model clock pend/apply/block tables do not all have one "
            "entry per clock domain ({})", model.clocks.size()));
    }
    if (generated_metadata.reset_written_storage_indices.size() != model.resets.size()) {
        throw mate::CompilerError(std::format(
            "Mate ABI: generated model has {} reset slot lists but {} reset domains",
            generated_metadata.reset_written_storage_indices.size(), model.resets.size()));
    }
    // Clock pending blocks: FlopQ slots, disjoint across domains, offsets
    // matching the generated layout.
    std::vector<int32_t> clock_of_q(generated_metadata.storage.size(), -1);
    for (size_t c = 0; c < model.clocks.size(); ++c) {
        std::vector<size_t> offsets;
        size_t offset = 0;
        for (size_t idx : model.clock_pending_storage_indices[c]) {
            const size_t n = requireStorageKind(idx, GeneratedStorageKind::FlopQ, "FlopQ");
            if (clock_of_q[idx] != -1) {
                throw mate::CompilerError(std::format(
                    "Mate ABI: FlopQ storage slot {} is in the pending blocks of clock domains {} and {}",
                    idx, clock_of_q[idx], c));
            }
            clock_of_q[idx] = static_cast<int32_t>(c);
            offsets.push_back(offset);
            offset += n;
        }
        if (offset != model.clock_pending_words[c]) {
            throw mate::CompilerError(std::format(
                "Mate ABI: clock domain {} pending block has {} words, its slots need {}",
                c, model.clock_pending_words[c], offset));
        }
        model.clock_pending_offsets.push_back(std::move(offsets));
    }
    for (const auto& slots : generated_metadata.reset_written_storage_indices) {
        std::vector<size_t> overlapping;
        for (size_t idx : slots) {
            requireStorageKind(idx, GeneratedStorageKind::FlopQ, "FlopQ");
            const int32_t c = clock_of_q[idx];
            if (c != -1 && std::find(overlapping.begin(), overlapping.end(),
                                     static_cast<size_t>(c)) == overlapping.end()) {
                overlapping.push_back(static_cast<size_t>(c));
            }
        }
        model.reset_overlapping_clocks.push_back(std::move(overlapping));
    }
    if (!model.reset_apply_rec.empty() || !model.clock_apply_rec.empty()) {
        if (model.reset_apply_rec.size() != model.resets.size() ||
            model.clock_apply_rec.size() != model.clocks.size()) {
            throw mate::CompilerError("Mate ABI: generated recording apply tables do not match the reset/clock domains");
        }
    }
    for (const auto& fn : model.reset_apply) {
        if (!fn) throw mate::CompilerError("Mate ABI: generated model has a null reset-apply function");
    }
    for (size_t c = 0; c < model.clocks.size(); ++c) {
        if (!model.clock_pend[c] || !model.clock_apply[c]) {
            throw mate::CompilerError("Mate ABI: generated model has a null clock pend/apply function");
        }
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
        // The instance word buffer (inputs | outputs | storage | spill), laid out
        // from the metadata widths; the generated code addresses it at the
        // offsets it was emitted for, so the two layouts must agree.
        instance->input_words = layoutRegion(checked_model.input_storage);
        instance->output_words = layoutRegion(checked_model.output_storage);
        instance->observable_words = layoutRegion(checked_model.observable_storage);
        const size_t output_base = instance->input_words.totalWords();
        const size_t storage_base = output_base + instance->output_words.totalWords();
        const size_t spill_base = storage_base + instance->observable_words.totalWords();
        const size_t total_words = spill_base + checked_model.spill_words_count;
        const mate::abi::GeneratedWordLayout& generated = checked_model.word_layout;
        if (generated.output_base != output_base || generated.storage_base != storage_base ||
            generated.spill_base != spill_base || generated.total_words != total_words ||
            checked_model.observable_snapshot_words_total != spill_base) {
            throw mate::CompilerError(std::format(
                "Mate ABI: generated word layout (outputs@{}, storage@{}, spill@{}, {} words) does not "
                "match the metadata widths (outputs@{}, storage@{}, spill@{}, {} words)",
                generated.output_base, generated.storage_base, generated.spill_base, generated.total_words,
                output_base, storage_base, spill_base, total_words));
        }
        instance->words.assign(total_words, 0);
        instance->input_words.base = instance->words.data();
        instance->output_words.base = instance->words.data() + output_base;
        instance->observable_words.base = instance->words.data() + storage_base;
        {
            // FlopD snapshot and deferred-commit buffers, laid out by the
            // generated snapshot / pend / apply functions.
            MateInstance& inst = *instance;
            inst.flopd_snapshot_words.assign(checked_model.flopd_snapshot_words, 0);
            inst.clock_pending.resize(checked_model.clocks.size());
            inst.reset_pending.resize(checked_model.resets.size());
            size_t max_block = 0;
            for (size_t c = 0; c < checked_model.clocks.size(); ++c) {
                inst.clock_pending[c].words.assign(checked_model.clock_pending_words[c], 0);
                max_block = std::max(max_block, checked_model.clock_pending_words[c]);
            }
            inst.merge_scratch_words.assign(max_block, 0);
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
        if (checked.rec) {
            throw mate::CompilerError(
                "Mate ABI: mate_instance_init while +MATE_DPI_RECORD recording is active "
                "(re-init changes Q without a record)");
        }
        std::mt19937_64 rng(seed);
        checked.snapshot_valid = false;
        checked.snapshot_gens.clear();
        checked.synced_valid = false;
        checked.synced_gens.clear();
        clearPendings(checked);
        checked.model->flops_init(checked.words.data(), flops_initial,
                                  use_initial_values != 0, rng);
        applyRawInputUpdates(checked, async_inputs, async_count);
        applyRawInputUpdates(checked, sync_inputs, sync_count);
        // Reset-at-power-up: apply every reset domain that reads active right
        // after the initial inputs are set, before the first combinational
        // evaluation.
        for (size_t i = 0; i < checked.model->resets.size(); ++i) {
            const AbiReset& reset = checked.model->resets.at(i);
            if (resetDomainActive(checked, reset)) {
                // Change report unused: init always evaluates below.
                (void)checked.model->reset_apply.at(i)(checked.words.data());
            }
        }
        // Init evaluates both regions unconditionally.
        mate::abi::detail::evaluateOutputs(checked);
        mate::abi::detail::evaluateD(checked);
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
        requireSettled(checked, "mate_get_observable");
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
        requireSettled(checked, "mate_get_all_observables");
        const size_t total = checked.model->observable_snapshot_words_total;
        if (nwords < 0 || static_cast<size_t>(nwords) != total) {
            throw mate::CompilerError(std::format(
                "Mate ABI: snapshot buffer expected {} words, got {}", total, nwords));
        }
        if (!words) {
            throw mate::CompilerError("Mate ABI: snapshot word pointer is null");
        }
        // The snapshot layout (inputs | outputs | storage) is the prefix of the
        // instance word buffer (checked at instance creation).
        std::copy(checked.words.begin(), checked.words.begin() + static_cast<std::ptrdiff_t>(total), words);
    });
}

} // extern "C"
