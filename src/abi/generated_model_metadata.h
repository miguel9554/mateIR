#pragma once

// Types describing the static shape and generated native functions of a
// compiled model. This header must stay free of any frontend/mateir/slang
// dependency so the native backend's link stays free of them too.

#include "abi/mate_model_abi.h"

#include <cstdint>
#include <random>
#include <span>
#include <string_view>
#include <vector>

namespace mate::abi {

class Recorder;  // abi/dpi_recorder.h

struct GeneratedInputMetadata {
    std::string_view leaf_name;
    int32_t width = 0;
    bool is_signed = false;
    MateInputKind kind = MATE_INPUT_ASYNC;
    int32_t clock_id = -1;
    int32_t reset_id = -1;
};

// Domain of a signal for waveform reconstruction (replay): the ABI clock id whose edge
// evaluation shows it (>= 0, a synchronous signal), kGeneratedDomainAsync, or
// kGeneratedDomainStatic (a constant), or kGeneratedDomainNoClock (synchronous to a domain with no
// ABI clock: only replay needs the clock, and it throws on such a signal).
inline constexpr int32_t kGeneratedDomainAsync = -1;
inline constexpr int32_t kGeneratedDomainStatic = -2;
inline constexpr int32_t kGeneratedDomainNoClock = -3;

struct GeneratedOutputMetadata {
    std::string_view leaf_name;
    int32_t width = 0;
    bool is_signed = false;
    int32_t domain = kGeneratedDomainAsync;
};

struct GeneratedClockMetadata {
    std::string_view display_name;
    std::string_view source_leaf_name;
    MateEdge active_edge = MATE_EDGE_POSEDGE;
};

struct GeneratedResetMetadata {
    std::string_view display_name;
    std::string_view source_leaf_name;
    MateEdge active_edge = MATE_EDGE_POSEDGE;
};

enum class GeneratedStorageKind {
    Temporary,
    FlopD,
    FlopQ,
};

struct GeneratedStorageMetadata {
    GeneratedStorageKind kind = GeneratedStorageKind::Temporary;
    std::string_view full_path;
    std::string_view leaf_name;
    int32_t width = 0;
    bool is_signed = false;
};

// A compile-time-constant parameter/localparam leaf, for debug/waveform
// tooling only. Unlike GeneratedObservableMetadata, this never changes at
// runtime and has no storage slot -- `words` is the value itself, generated
// as a static array by codegen.
struct GeneratedParamMetadata {
    std::string_view module_path;
    std::string_view leaf_name;
    int32_t width = 0;
    bool is_signed = false;
    std::span<const uint64_t> words;
};

// One entry per observable *name*, as opposed to `GeneratedStorageMetadata`
// which has one entry per physical storage slot. Multiple names can alias
// the same slot (e.g. a submodule output port wired straight through to an
// internal wire) — each keeps its own full_path here but shares
// storage_index, so the ABI can enumerate every name without duplicating the
// underlying storage or the codegen write for it.
struct GeneratedObservableMetadata {
    GeneratedStorageKind kind = GeneratedStorageKind::Temporary;
    std::string_view full_path;
    std::string_view leaf_name;
    int32_t width = 0;
    bool is_signed = false;
    size_t storage_index = 0;
    int32_t domain = kGeneratedDomainAsync;
};

// Every generated function addresses ONE per-instance word buffer `m` at
// compile-time word offsets: inputs | outputs | storage | spill. Each region
// holds its slots in order (input / output id, storage slot index),
// ceil(width / 64) words each; the inputs region starts at word 0. The ABI lays
// the buffer out from the metadata widths and throws unless it matches
// `word_layout` (mate_instance_create).
struct GeneratedWordLayout {
    size_t output_base = 0;
    size_t storage_base = 0;
    size_t spill_base = 0;
    size_t total_words = 0;
};

using GeneratedCombinationalEvaluateFn = void (*)(uint64_t* m);

// Applies reset values to a single reset domain's FlopQ storage slots.
// Returns whether any FlopQ word changed.
using GeneratedResetApplyFn = bool (*)(uint64_t* m);

// Copies every FlopD slot (flopd_storage_indices order) into the contiguous
// pre-edge snapshot buffer of flopd_snapshot_words words (beginEdges,
// abi_native_internal.h).
using GeneratedFlopDSnapshotFn = void (*)(const uint64_t* m, uint64_t* snapshot);

// Fills a clock domain's pending block (its FlopQ slots only, in
// clock_pending_storage_indices order): each entry is the flop's value from the
// FlopD snapshot when none of its async resets reads at its active level (read
// live from the inputs region), else the live Q value. `m` is not written.
using GeneratedClockPendFn = void (*)(
    const uint64_t* m,
    const uint64_t* flopd_snapshot,
    uint64_t* pending);

// Copies a clock domain's whole pending block into its FlopQ slots. Returns
// whether any FlopQ word changed.
using GeneratedClockApplyFn = bool (*)(uint64_t* m, const uint64_t* pending);

// Recording variants (+MATE_DPI_RECORD, abi/dpi_recorder.h) of the apply functions:
// same stores, and each Q slot whose words changed is also reported to the recorder
// (Recorder::commitSlot with the slot's recording id, rec_q_storage_indices order).
using GeneratedResetApplyRecFn = bool (*)(uint64_t* m, Recorder& rec);
using GeneratedClockApplyRecFn = bool (*)(uint64_t* m, const uint64_t* pending, Recorder& rec);

// Applies FlopsInitial to every flop Q leaf in the design, in generated
// (flop-declaration) order. When use_initial_values is true, flops with a
// declaration initializer take that value instead of the mode.
using GeneratedFlopsInitFn = void (*)(
    uint64_t* m,
    MateFlopsInitial mode,
    bool use_initial_values,
    std::mt19937_64& rng);

// Identity of the model build, embedded for the replay tool's header check against a
// recording (abi/dpi_recorder.h RecorderOptions carries the same values at record time).
struct GeneratedRecordInfo {
    std::string_view module_name;  // SV wrapper module: the top VCD scope of the DPI trace
    std::string_view top;
    std::string_view top_params;
    std::string_view mate_version;
    std::string_view ir_hash;
    int32_t strict_flop_init = 2;  // 0 off, 1 on, 2 unknown (built from an IR file)
};

struct GeneratedModelMetadata {
    GeneratedRecordInfo record_info;
    std::vector<GeneratedInputMetadata> inputs;
    std::vector<GeneratedOutputMetadata> outputs;
    std::vector<GeneratedClockMetadata> clocks;
    std::vector<GeneratedResetMetadata> resets;
    std::vector<GeneratedStorageMetadata> storage;
    // Every observable name, aliases included; see GeneratedObservableMetadata.
    std::vector<GeneratedObservableMetadata> observable_names;
    // Compile-time-constant parameters/localparams; see GeneratedParamMetadata.
    std::vector<GeneratedParamMetadata> params;
    // False for a compute-only model built with observable writes suppressed
    // (mate --dpi-no-observables). `storage` and `observable_names` still
    // describe the full layout -- FlopD/FlopQ slots are still live, since the
    // compute path itself needs them -- but internal slots are never written,
    // so every observable *read* must fail rather than hand back stale words.
    bool observables_enabled = true;
    // The two evaluation regions (abi_native_internal.h, TWO-REGION
    // EVALUATION): the backward closure of every top output leaf, and every
    // other node. evaluate_d may read values evaluate_outputs produced, never
    // the reverse; either may be an empty function.
    GeneratedCombinationalEvaluateFn evaluate_outputs = nullptr;
    GeneratedCombinationalEvaluateFn evaluate_d = nullptr;
    // Word count of the contiguous scratch buffer for values crossing
    // generated combinational chunk boundaries. The generated code knows each
    // value's offset/width statically; the runtime only allocates the buffer.
    // Not part of runtime-observable metadata.
    size_t spill_words_count = 0;
    // Region bases of the instance word buffer the generated functions assume.
    GeneratedWordLayout word_layout;
    // One entry per `resets`/`clocks` entry, same order, when
    // the region evaluators are set. Empty when the model has no native
    // combinational evaluator (interpreter-only fallback).
    std::vector<GeneratedResetApplyFn> reset_apply;
    // Parallel to reset_apply: the exact FlopQ storage indices each reset_apply
    // writes. A deferred reset commit pends exactly these slots.
    std::vector<std::vector<size_t>> reset_written_storage_indices;
    // One entry per `clocks` entry: pend / apply functions over the domain's
    // pending block, the block's FlopQ storage indices (block order; disjoint
    // across domains) and its word count.
    std::vector<GeneratedClockPendFn> clock_pend;
    std::vector<GeneratedClockApplyFn> clock_apply;
    std::vector<std::vector<size_t>> clock_pending_storage_indices;
    std::vector<size_t> clock_pending_words;
    // Recording support: the recorded FlopQ slots (storage indices; recording id =
    // position), every clock-block slot then any reset-written slot outside a block,
    // and the recording variants of reset_apply / clock_apply (one per domain).
    std::vector<size_t> rec_q_storage_indices;
    std::vector<GeneratedResetApplyRecFn> reset_apply_rec;
    std::vector<GeneratedClockApplyRecFn> clock_apply_rec;
    // Set alongside the region evaluators for native models.
    GeneratedFlopsInitFn flops_init = nullptr;
    // Storage (observable) indices of every FlopD leaf slot, unique, in
    // snapshot-buffer order. The ABI keeps a gen-tagged pre-edge copy of
    // exactly these slots (flopd_snapshot_words words, filled by flopd_snapshot).
    std::vector<size_t> flopd_storage_indices;
    size_t flopd_snapshot_words = 0;
    GeneratedFlopDSnapshotFn flopd_snapshot = nullptr;
};

} // namespace mate::abi
