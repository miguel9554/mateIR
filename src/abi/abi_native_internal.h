#pragma once

// INTERNAL to the native ABI backend (abi_native.cpp) and the generated DPI
// glue (dpi_codegen makeCpp). Not a consumer API: tools and other harnesses use
// mate_model_abi.h only.
//
// The generated glue drives an instance directly through the helpers below
// (small ones inline; syncApply/beginEdges/clockEdge/resetEdge out of line in
// abi_native.cpp) instead of the checked per-call public ABI: everything the codegen can
// guarantee (handles, widths, word counts, gen-vector length, gen index range)
// is validated ONCE when the glue context is created, and the hot path does no
// per-call lookup or validation. Invariants the codegen cannot guarantee
// (pending ownership/order, snapshot-before-commit) stay as integer compares
// that throw.
//
// DEFERRED (post-NBA) COMMIT MODEL. The DPI wrapper has one generation counter
// per committing (signal, edge) process, gens[k], incremented (non-blocking, so
// in the NBA region) by process k and written by no other process. A commit
// (clockEdge / resetEdge on the active edge) does NOT write live flop Q: it
// fills a per-domain PENDING buffer owned by process gen_index and tagged with
// gens[gen_index] as of the preceding beginEdges. The pending is DUE once the
// caller's gens[gen_index] differs from that tag, i.e. after the process's own
// gen_k <= gen_k + 1 has taken effect. Until then evaluations see the pre-edge
// Q values, as a design observed in the Active region before the NBA region.
// A pending has one owner: a commit by another gen_index into a valid pending,
// or into a pending that is already due, throws.
//
// sync(gens) applies every DUE pending: clock pendings first, then reset
// pendings (a reset dominates a clock commit due at the same time, as an async
// reset does in RTL), and marks the instance dirty if any FlopQ word changed.
// A clock pending is the domain's whole pending block (D, or live Q for a flop
// held by an active async reset), applied unconditionally; a due reset pending
// whose flops are also in a still-outstanding clock pending throws (that block
// would later overwrite the reset values). A
// call with the same gens as the previous sync is a no-op (due-ness is a pure
// function of gens and the pending tags, and a commit since then is tagged with
// these same gens). A reset pending belongs to the reset signal, so every flop
// it resets is released by the gen increment that follows that reset edge's own
// wrapper process.
//
// beginEdges(gens) takes the pre-edge FlopD snapshot, keyed by the whole gen
// vector: reused while the vector is unchanged (the same pre-NBA pass, any
// number of edge processes), retaken once any gen differs. clockEdge reads flop
// D from the snapshot, never from live storage, so every commit in one
// scheduler pass reads the same pre-edge D values. The snapshot copies live D,
// so the instance must be settled (sync + settleAll) before it; beginEdges
// throws if either region is dirty.
//
// TWO-REGION EVALUATION. The generated evaluator is split into the OUTPUT region
// (the backward closure of every top output leaf, through top inputs and flop Q)
// and the D region (every other node: logic that only feeds flop D, internal
// observables, or nothing). evaluateOutputs never reads a D-region value;
// evaluateD may read OUTPUT-region values, so the OUTPUT region always runs
// first. Each region has its own dirty flag: an input word change dirties the
// region(s) that read that input (the codegen knows which; D reads
// transitively), a FlopQ change from a pending apply dirties both, a
// clock/reset level store dirties the region(s) reading the level as data.
// The comb (cone) calls settle only the OUTPUT region; the D region is settled
// before an edge snapshot and before every observable read (trace).
//
// mate_instance_init discards all pendings, the snapshot and the last-synced
// gens.

#include "abi/dpi_recorder.h"
#include "abi/generated_model_metadata.h"
#include "abi/mate_model_abi.h"
#include "util/source_loc.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

namespace mate::abi::detail {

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
    // See kGeneratedDomainAsync / kGeneratedDomainStatic (generated_model_metadata.h).
    int32_t domain = kGeneratedDomainAsync;
};

// Build identity of the generated model (GeneratedRecordInfo), owned copy.
struct AbiRecordInfo {
    std::string module_name;
    std::string top;
    std::string top_params;
    std::string mate_version;
    std::string ir_hash;
    int32_t strict_flop_init = 2;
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

// One region (inputs, outputs or storage) of the instance word buffer
// (MateInstance::words, layout in generated_model_metadata.h): the region's
// first word and each slot's word offset within the region.
struct FlatWordStorage {
    uint64_t* base = nullptr;
    std::vector<size_t> offsets;
    std::vector<int32_t> counts;
    size_t total = 0;

    uint64_t* dataAt(size_t index) { return base + offsets.at(index); }
    const uint64_t* dataAt(size_t index) const { return base + offsets.at(index); }
    int32_t countAt(size_t index) const { return counts.at(index); }
    size_t offsetAt(size_t index) const { return offsets.at(index); }
    size_t totalWords() const { return total; }
    size_t slotCount() const { return offsets.size(); }
};

} // namespace mate::abi::detail

struct MateModel {
    std::vector<mate::abi::detail::AbiInput> inputs;
    std::vector<mate::abi::detail::AbiOutput> outputs;
    std::vector<mate::abi::detail::AbiClock> clocks;
    std::vector<mate::abi::detail::AbiReset> resets;
    std::vector<mate::abi::detail::AbiStorageSlot> input_storage;
    std::vector<mate::abi::detail::AbiStorageSlot> output_storage;
    std::vector<mate::abi::detail::AbiStorageSlot> observable_storage;
    std::vector<mate::abi::detail::AbiObservable> observables;
    std::vector<mate::abi::detail::AbiParam> params;
    mate::abi::detail::AbiRecordInfo record_info;
    // Parallel to `observables`: each entry's word offset within the
    // mate_get_all_observables buffer (input words, then output words, then
    // storage words — the prefix of the instance word buffer, MateInstance::words).
    // Aliased observables share the same offset.
    std::vector<size_t> observable_snapshot_offset;
    size_t observable_snapshot_words_total = 0;
    // See GeneratedModelMetadata::observables_enabled. False means internal
    // storage slots are never written by the generated code, so reading any
    // observable would return stale words -- the read entry points throw
    // instead.
    bool observables_enabled = true;
    size_t spill_words_count = 0;
    // Region bases the generated code was emitted for; checked against the
    // layout of the metadata widths at instance creation.
    mate::abi::GeneratedWordLayout word_layout;
    mate::abi::GeneratedCombinationalEvaluateFn evaluate_outputs = nullptr;
    mate::abi::GeneratedCombinationalEvaluateFn evaluate_d = nullptr;
    std::vector<mate::abi::GeneratedResetApplyFn> reset_apply;
    // Per reset: the clock domains whose pending block holds a slot the reset
    // writes (syncApply refuses to release the reset before such a pending).
    std::vector<std::vector<size_t>> reset_overlapping_clocks;
    // Per reset: the FlopQ storage indices its apply writes (recording header).
    std::vector<std::vector<size_t>> reset_written_storage_indices;
    // Recording support (see GeneratedModelMetadata).
    std::vector<size_t> rec_q_storage_indices;
    std::vector<mate::abi::GeneratedResetApplyRecFn> reset_apply_rec;
    std::vector<mate::abi::GeneratedClockApplyRecFn> clock_apply_rec;
    // Per clock domain (see GeneratedModelMetadata): pend / apply functions,
    // the pending block's FlopQ storage indices (block order), each one's word
    // offset in the block, and the block's word count.
    std::vector<mate::abi::GeneratedClockPendFn> clock_pend;
    std::vector<mate::abi::GeneratedClockApplyFn> clock_apply;
    std::vector<std::vector<size_t>> clock_pending_storage_indices;
    std::vector<std::vector<size_t>> clock_pending_offsets;
    std::vector<size_t> clock_pending_words;
    mate::abi::GeneratedFlopsInitFn flops_init = nullptr;
    mate::abi::GeneratedFlopDSnapshotFn flopd_snapshot = nullptr;
    size_t flopd_snapshot_words = 0;
};

struct MateInstance {
    MateInstance() = default;
    // The FlatWordStorage views alias `words`; a copy or move would leave them
    // pointing at the source's buffer.
    MateInstance(const MateInstance&) = delete;
    MateInstance& operator=(const MateInstance&) = delete;
    MateInstance(MateInstance&&) = delete;
    MateInstance& operator=(MateInstance&&) = delete;

    const MateModel* model = nullptr;
    // The instance word buffer: inputs | outputs | storage | spill, addressed by
    // the generated code at compile-time offsets (GeneratedWordLayout). The
    // three views below are its first three regions; the spill region is only
    // touched by the generated code. Never resized after creation.
    std::vector<uint64_t> words;
    mate::abi::detail::FlatWordStorage input_words;
    mate::abi::detail::FlatWordStorage output_words;
    mate::abi::detail::FlatWordStorage observable_words;
    // Monotonic count of region evaluations run on this instance (OUTPUT and D
    // region runs, each counted once), for `mate_evaluate_count`; the two
    // per-region counts below sum to it. Every region eval is a dense sweep of
    // that region (no activity scheduling inside a region).
    uint64_t evaluate_count = 0;
    uint64_t evaluate_outputs_count = 0;
    uint64_t evaluate_d_count = 0;
    // Per-region dirty flags (see TWO-REGION EVALUATION above): set when a
    // stored word the region reads actually changes (input, FlopQ) or a
    // clock/reset level it reads as data is stored, cleared by that region's
    // evaluation. Flop D is only trustworthy as a pre-edge snapshot, and
    // observables are only readable, while both are false.
    bool out_dirty = false;
    bool d_dirty = false;
    // Pre-edge FlopD snapshot (beginEdges): one contiguous buffer laid out by
    // the generated snapshot function. snapshot_gens is the generation vector
    // the snapshot was taken under; snapshot_valid is false until the first
    // beginEdges after init.
    std::vector<uint64_t> flopd_snapshot_words;
    bool snapshot_valid = false;
    std::vector<uint32_t> snapshot_gens;
    // Gen vector of the last sync (synced_valid false until the first sync
    // after init); a sync under the same vector is a no-op.
    std::vector<uint32_t> synced_gens;
    bool synced_valid = false;

    // Deferred (post-NBA) flop commits; see the model description at the top of
    // this header. One pending per clock domain and per reset domain. A clock
    // pending's `words` is the domain's pending block (every FlopQ slot of the
    // domain, applied whole). A reset pending has no words: its values are the
    // constant reset values, written by reset_apply when it is applied.
    struct PendingCommit {
        bool valid = false;
        // Owning wrapper process (index into the gen vector) and the value its
        // gen had when the commit ran; the pending is due once gens[gen_index]
        // differs from gen_tag.
        int32_t gen_index = -1;
        uint32_t gen_tag = 0;
        // Recording mode only: simulation time of the edge that created the pending
        // (stamps its COMMIT / RESET record).
        uint64_t rec_time = 0;
        std::vector<uint64_t> words;
    };
    std::vector<PendingCommit> clock_pending;
    std::vector<PendingCommit> reset_pending;
    // Cold path only: a second commit by the same process into its still
    // outstanding clock pending is first pended here, then merged (clockEdge).
    std::vector<uint64_t> merge_scratch_words;
    // Non-null only while +MATE_DPI_RECORD recording is active (owned by the DPI
    // glue context). While set, mate_instance_init (the only Q-changing ABI entry
    // besides the edge/sync path) throws.
    mate::abi::Recorder* rec = nullptr;
};

namespace mate::abi::detail {

// The single funnels for running the generated region evaluators, so the
// eval counts cannot drift from reality: every eval goes through here.
inline void evaluateOutputs(MateInstance& instance) {
    ++instance.evaluate_count;
    ++instance.evaluate_outputs_count;
    instance.out_dirty = false;
    instance.model->evaluate_outputs(instance.words.data());
}

inline void evaluateD(MateInstance& instance) {
    ++instance.evaluate_count;
    ++instance.evaluate_d_count;
    instance.d_dirty = false;
    instance.model->evaluate_d(instance.words.data());
}

// The instance word buffer, for the glue's constant-offset input/output access.
inline uint64_t* instanceWords(MateInstance& instance) { return instance.words.data(); }

// Region bits returned by the generated input-lane stores (apply_*): which
// regions read a changed input word.
inline constexpr unsigned kDirtyOutputs = 1U;
inline constexpr unsigned kDirtyD = 2U;

inline void markDirty(MateInstance& instance, unsigned regions) {
    if (regions & kDirtyOutputs) instance.out_dirty = true;
    if (regions & kDirtyD) instance.d_dirty = true;
}

// Settles the OUTPUT region only (comb calls): the top outputs are current.
inline void settleOutputs(MateInstance& instance) {
    if (instance.out_dirty) evaluateOutputs(instance);
}

// Settles both regions, OUTPUT first (the D region reads OUTPUT-region values).
inline void settleAll(MateInstance& instance) {
    if (instance.out_dirty) evaluateOutputs(instance);
    if (instance.d_dirty) evaluateD(instance);
}

// Heavy per-edge work lives out of line in abi_native.cpp (compiled with the
// project's optimization flags, not the generated glue's): applying pendings,
// the FlopD snapshot and the commits.

// Applies every pending due under `gens` (clock pendings, then reset pendings:
// reset dominates), marks both regions dirty if any FlopQ word changed and records
// `gens` as the last-synced vector.
void syncApply(MateInstance& instance, const uint32_t* gens, size_t ngens);

// sync(gens): syncApply unless `gens` equals the last-synced vector (then it
// would be a no-op; see the header comment). `ngens` is fixed per design by
// the codegen.
inline void sync(MateInstance& instance, const uint32_t* gens, size_t ngens) {
    if (instance.synced_valid) {
        // Plain loop (not std::equal -> memcmp call): ngens is a codegen
        // constant, so the glue gets an unrolled compare.
        const uint32_t* synced = instance.synced_gens.data();
        uint32_t diff = 0;
        for (size_t i = 0; i < ngens; ++i) diff |= gens[i] ^ synced[i];
        if (diff == 0) return;
    }
    syncApply(instance, gens, ngens);
}

// Recording variants (see abi/dpi_recorder.h): the same state machine, with each applied
// pending reported as a COMMIT / RESET record stamped with the time of the edge that
// created it. Only the generated *_rec entry points call them; instance.rec must be set.
void syncApplyRec(MateInstance& instance, const uint32_t* gens, size_t ngens);
inline void syncRec(MateInstance& instance, const uint32_t* gens, size_t ngens) {
    if (instance.synced_valid) {
        const uint32_t* synced = instance.synced_gens.data();
        uint32_t diff = 0;
        for (size_t i = 0; i < ngens; ++i) diff |= gens[i] ^ synced[i];
        if (diff == 0) return;
    }
    syncApplyRec(instance, gens, ngens);
}
void clockEdgeRec(MateInstance& instance, size_t clock_id, MateEdge edge, int32_t gen_index, uint64_t time);
void resetEdgeRec(MateInstance& instance, size_t reset_id, MateEdge edge, int32_t gen_index, uint64_t time);

// Pre-edge FlopD snapshot keyed by the gen vector; see the header comment.
// Throws if a region is dirty or a pending is already due under `gens` (sync
// and settleAll must run first).
void beginEdges(MateInstance& instance, const uint32_t* gens, size_t ngens);

// A clock edge: stores the clock level and, on the domain's active edge, fills
// the domain's pending from the pre-edge FlopD snapshot (owned by process
// `gen_index`). Storing the level does not mark anything dirty: the wrapper
// marks the regions that read the level as data (codegen-known).
void clockEdge(MateInstance& instance, size_t clock_id, MateEdge edge, int32_t gen_index);

// A reset edge: stores the reset level and, on the active edge, pends every
// FlopQ slot the reset writes (owned by process `gen_index`).
void resetEdge(MateInstance& instance, size_t reset_id, MateEdge edge, int32_t gen_index);

// Creation-time resolution for the glue (cold): the instance's word storage of
// an input / output leaf, after checking that it has the width the glue was
// generated for. The glue keeps the pointers for the instance's lifetime.
inline uint64_t* inputWords(MateInstance& instance, int32_t input_id, int32_t width) {
    if (input_id < 0 || static_cast<size_t>(input_id) >= instance.model->inputs.size()) {
        throw mate::CompilerError(std::format("Mate ABI: invalid input handle {}", input_id));
    }
    const AbiInput& input = instance.model->inputs[static_cast<size_t>(input_id)];
    if (input.width != width) {
        throw mate::CompilerError(std::format(
            "Mate ABI: input '{}' has width {}, the DPI glue expects {}",
            input.leaf_name, input.width, width));
    }
    return instance.input_words.dataAt(input.storage_index);
}

inline const uint64_t* outputWords(const MateInstance& instance, int32_t output_id, int32_t width) {
    if (output_id < 0 || static_cast<size_t>(output_id) >= instance.model->outputs.size()) {
        throw mate::CompilerError(std::format("Mate ABI: invalid output handle {}", output_id));
    }
    const AbiOutput& output = instance.model->outputs[static_cast<size_t>(output_id)];
    if (output.width != width) {
        throw mate::CompilerError(std::format(
            "Mate ABI: output '{}' has width {}, the DPI glue expects {}",
            output.leaf_name, output.width, width));
    }
    return instance.output_words.dataAt(output.storage_index);
}

} // namespace mate::abi::detail
