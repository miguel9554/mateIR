#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MateModel MateModel;
typedef struct MateInstance MateInstance;

typedef enum MateStatusCode {
    MATE_STATUS_OK = 0,
    MATE_STATUS_ERROR = 1,
} MateStatusCode;

typedef struct MateStatus {
    MateStatusCode code;
    const char* message;
} MateStatus;

typedef enum MateEdge {
    MATE_EDGE_POSEDGE = 1,
    MATE_EDGE_NEGEDGE = 2,
} MateEdge;

typedef enum MateFlopsInitial {
    MATE_FLOPS_INITIAL_RANDOM = 0,
    MATE_FLOPS_INITIAL_ZERO = 1,
    MATE_FLOPS_INITIAL_ONE = 2,
} MateFlopsInitial;

typedef enum MateInputKind {
    MATE_INPUT_ASYNC = 0,
    MATE_INPUT_SYNC = 1,
    MATE_INPUT_CLOCK = 2,
    MATE_INPUT_RESET = 3,
} MateInputKind;

typedef struct MatePortInfo {
    int32_t id;
    int32_t width;
    int32_t nwords;
    int32_t is_signed;
    MateInputKind kind;
    int32_t clock_id;
    int32_t reset_id;
} MatePortInfo;

typedef struct MateInputUpdate {
    int32_t input_id;
    const uint64_t* words;
    int32_t nwords;
} MateInputUpdate;

typedef struct MateParamInfo {
    int32_t width;
    int32_t nwords;
    int32_t is_signed;
} MateParamInfo;

/*
 * Model-specific symbol. Phase 1 generated model code compiles SV to an
 * interpreted model here; phase 2 generated model code returns a native model.
 */
MateStatusCode mate_model_create(const MateModel** out_model, MateStatus* status);

MateStatusCode mate_model_destroy(const MateModel* model, MateStatus* status);

MateStatusCode mate_instance_create(const MateModel* model,
                                    const char* instance_name,
                                    MateInstance** out_instance,
                                    MateStatus* status);
MateStatusCode mate_instance_destroy(MateInstance* instance, MateStatus* status);

/*
 * use_initial_values: nonzero honors flop declaration initializers (e.g.
 * `logic q = 1'b0;`) baked into the model; flops without one — or all flops
 * when zero — follow the flops_initial policy.
 */
MateStatusCode mate_instance_init(MateInstance* instance,
                                  MateFlopsInitial flops_initial,
                                  int32_t use_initial_values,
                                  uint64_t seed,
                                  const MateInputUpdate* async_inputs,
                                  int32_t async_count,
                                  const MateInputUpdate* sync_inputs,
                                  int32_t sync_count,
                                  MateStatus* status);

int32_t mate_input_id(const MateModel* model, const char* leaf_name);
int32_t mate_output_id(const MateModel* model, const char* leaf_name);
int32_t mate_observable_id(const MateModel* model, const char* full_path);
int32_t mate_clock_id(const MateModel* model, const char* display_or_leaf_name);
int32_t mate_reset_id(const MateModel* model, const char* display_or_leaf_name);

/* Total number of observables (inputs, outputs, internal nodes, flop D/Q),
 * for enumerating the full set without knowing names in advance. Ids are
 * dense: valid observable ids are [0, mate_observable_count(model)). */
int32_t mate_observable_count(const MateModel* model);

/* Valid for the lifetime of `model`; do not free. */
const char* mate_observable_full_path(const MateModel* model, int32_t observable_id);

/* Bare declared leaf name (no kind prefix, no module path, no D/Q suffix
 * removed) for this observable -- e.g. "pc_id_i" or "r_gpio_dir.q". Valid
 * for the lifetime of `model`; do not free. */
const char* mate_observable_leaf_name(const MateModel* model, int32_t observable_id);

/* Word offset of this observable within the mate_get_all_observables buffer.
 * Aliased observables (distinct names sharing one underlying value) report
 * the same offset. */
int32_t mate_observable_snapshot_offset(const MateModel* model, int32_t observable_id);

/* Required buffer size, in words, for mate_get_all_observables. */
int32_t mate_observable_snapshot_words_total(const MateModel* model);

/*
 * Compile-time-constant parameters/localparams, for debug/waveform tooling
 * only -- distinct from the observable set above since a param's value
 * never changes at runtime and has no snapshot storage. Ids are dense:
 * valid param ids are [0, mate_param_count(model)).
 */
int32_t mate_param_count(const MateModel* model);

/* Hierarchy path of the param's owning module ("" for the top module).
 * Valid for the lifetime of `model`; do not free. */
const char* mate_param_module_path(const MateModel* model, int32_t param_id);

/* Bare declared leaf name, including any "[i]" array-index suffixes for
 * unpacked array elements (e.g. "PMPRstAddr[3]"). Valid for the lifetime of
 * `model`; do not free. */
const char* mate_param_leaf_name(const MateModel* model, int32_t param_id);

MateStatusCode mate_param_info(const MateModel* model,
                               int32_t param_id,
                               MateParamInfo* out_info,
                               MateStatus* status);

/* Copies the param's fixed value into `words` (exactly
 * mate_param_info(...).nwords words). The value never changes across calls. */
MateStatusCode mate_param_value(const MateModel* model,
                                int32_t param_id,
                                uint64_t* words,
                                int32_t nwords,
                                MateStatus* status);

MateStatusCode mate_input_info(const MateModel* model,
                               int32_t input_id,
                               MatePortInfo* out_info,
                               MateStatus* status);
MateStatusCode mate_output_info(const MateModel* model,
                                int32_t output_id,
                                MatePortInfo* out_info,
                                MateStatus* status);
MateStatusCode mate_observable_info(const MateModel* model,
                                    int32_t observable_id,
                                    MatePortInfo* out_info,
                                    MateStatus* status);

MateStatusCode mate_set_input(MateInstance* instance,
                              int32_t input_id,
                              const uint64_t* words,
                              int32_t nwords,
                              MateStatus* status);
/* Applies all updates, then evaluates combinational logic once. */
MateStatusCode mate_set_inputs(MateInstance* instance,
                               const MateInputUpdate* updates,
                               int32_t update_count,
                               MateStatus* status);
/*
 * Applies updates WITHOUT evaluating. Used to accumulate input changes
 * within one simulation instant so a single evaluation can run once the
 * instant is complete (e.g. mate_set_inputs with zero updates); until then
 * the instance's outputs/observables lag the recorded inputs.
 */
MateStatusCode mate_record_inputs(MateInstance* instance,
                                  const MateInputUpdate* updates,
                                  int32_t update_count,
                                  MateStatus* status);
/*
 * Deferred (post-NBA) commit model -- used by the SV DPI wrapper.
 *
 * GENERATION VECTOR. The wrapper has one generation counter per committing
 * (signal, edge) process, `gens[k]`, incremented (non-blocking, so in the NBA
 * region) by process k and written by no other process. Every entry point
 * below that needs the commit state takes the whole vector as
 * (const uint32_t* gens, int32_t ngens). The length is fixed by the first call
 * after mate_instance_init and every later call must match it (otherwise the
 * call fails). ngens may be 0 (gens may then be null).
 *
 * mate_commit_clock / mate_commit_reset do NOT write live flop Q state. They
 * write a per-domain PENDING buffer (one per clock domain, one per reset
 * domain) owned by the committing process `gen_index` and tagged with
 * gens[gen_index] as of the preceding mate_begin_edges. The pending is DUE once
 * the caller's gens[gen_index] differs from that tag -- i.e. after the
 * process's own `gen_k <= gen_k + 1` has taken effect. Until then evaluations
 * (mate_eval_cone, mate_settle_if_dirty ...) see the pre-edge Q values, exactly
 * as a design observed in the Active region before the NBA region of the
 * edge's timestep. A pending has one owner: a commit by another gen_index into
 * a valid pending, or into a pending that is already due, fails.
 *
 * mate_sync(instance, gens, ngens) applies every DUE pending: clock pendings
 * first, then reset pendings (a reset dominates a clock commit due at the same
 * time, as an async reset does in RTL). It is idempotent, and marks the
 * instance dirty if it applied anything. Reset release rule: a reset pending
 * belongs to the reset signal, not to a clock domain, so every flop it resets
 * -- whatever clock domain it is in -- is released by the single gen
 * increment that follows that reset edge's own wrapper process.
 *
 * mate_instance_init discards all pendings, the snapshot and the gen vector
 * length. mate_apply_clock/mate_apply_reset (immediate-commit harness form)
 * must not be mixed with outstanding pendings and fail if any exist.
 */
MateStatusCode mate_sync(MateInstance* instance,
                         const uint32_t* gens,
                         int32_t ngens,
                         MateStatus* status);
/*
 * Single entry point for a wrapper's combinational-output process: applies
 * `updates`, mate_sync(gens), evaluates only if something is dirty (an
 * input changed value, or a pending was applied), and publishes outputs
 * (readable through mate_get_output). `group_id` is reserved for per-cone
 * evaluation and ignored today: every call evaluates the WHOLE design. Future
 * cone-scoped evaluation will evaluate only the dirty part of group
 * `group_id`; callers should already pass a stable id per output group.
 */
MateStatusCode mate_eval_cone(MateInstance* instance,
                              int32_t group_id,
                              const uint32_t* gens,
                              int32_t ngens,
                              const MateInputUpdate* updates,
                              int32_t update_count,
                              MateStatus* status);
/*
 * Commit-only clock/reset edges, plus an explicit settle. Split out of
 * mate_apply_clock/mate_apply_reset so a caller can process every edge landing
 * in one simulation pass before evaluating once:
 *
 *     mate_settle_if_dirty(...)    // restore the settled invariant, if needed
 *     mate_begin_edges(gens, ...)  // pre-edge FlopD snapshot, once per pass
 *     for each domain with an edge this pass: mate_commit_clock/reset(...)
 *
 * `gen_index` of mate_commit_clock/mate_commit_reset names the calling wrapper
 * process (its slot in the gen vector); it is only used, and then must be in
 * range, when the commit actually pends something (a clock's active edge, a
 * reset's active edge). Pass -1 otherwise.
 *
 * Under the deferred model above these commits only fill the pending buffers;
 * live Q is unchanged and no settle is needed after them. Their effect becomes
 * visible only once the owning process's gen increments (non-blocking, so in the
 * NBA region) and a later mate_sync / mate_eval_cone sees the new vector. A reset
 * commit pends EVERY flop slot reset_apply writes (even when the value equals
 * live Q), so it dominates a clock commit due at the same time whichever order
 * the wrapper processes ran in: a clock edge and an async reset edge in one
 * scheduler pass resolve to the reset value, as in RTL.
 * mate_settle remains for the immediate (mate_apply_*) form.
 *
 * (1) mate_commit_clock reads flop D from the snapshot taken by
 *     mate_begin_edges, never from live storage. The snapshot is keyed by the
 *     WHOLE gen vector: it is reused while the vector is unchanged (the same
 *     pre-NBA pass, any number of edge processes) and retaken once any gen
 *     differs. Every commit in one scheduler pass therefore reads the same
 *     pre-edge D values -- matching RTL, where all edge-triggered processes
 *     sample before the NBA region -- even when the caller runs this sequence
 *     several times in the pass (a clock edge that arrives a delta late) and
 *     settles in between. After an NBA region the snapshot is retaken, so a
 *     flop-derived clock samples post-NBA values, as in RTL. A commit with no
 *     snapshot taken since mate_instance_init fails.
 * (2) The snapshot is copied from live D, so the instance must BE settled when
 *     mate_begin_edges runs. A caller that records inputs without evaluating
 *     (mate_record_inputs) breaks that, so it calls mate_settle_if_dirty first:
 *     that evaluates only when an input write actually changed a value.
 * mate_settle and mate_apply_clock neither take nor invalidate the snapshot:
 * do not mix mate_apply_clock with mate_commit_clock within one pass.
 *
 * mate_apply_clock/mate_apply_reset remain the self-contained form for callers
 * that drive inputs *as part of* the edge call and need those inputs sampled by
 * this edge (inputs_before_edge style harnesses). They evaluate before
 * committing and therefore cannot honor (1) across domains.
 */
MateStatusCode mate_commit_clock(MateInstance* instance,
                                 int32_t clock_id,
                                 int32_t gen_index,
                                 MateEdge edge,
                                 const MateInputUpdate* updates,
                                 int32_t update_count,
                                 MateStatus* status);
MateStatusCode mate_commit_reset(MateInstance* instance,
                                 int32_t reset_id,
                                 int32_t gen_index,
                                 MateEdge edge,
                                 MateStatus* status);
/*
 * Pre-edge FlopD snapshot, keyed by the gen vector. If `gens` equals the
 * vector the current snapshot was taken under, a no-op; otherwise copies the
 * current FlopD (as left by the last settle) and records the vector. Fails if
 * a pending is already due under `gens` (mate_sync and mate_settle_if_dirty
 * must run first). mate_commit_clock reads the snapshot, so every commit in
 * one scheduler pass sees the same pre-edge values however many times the
 * caller's edge block runs. Call it after mate_settle_if_dirty and before the
 * first commit. mate_commit_clock fails if no snapshot exists since
 * mate_instance_init.
 */
MateStatusCode mate_begin_edges(MateInstance* instance,
                                const uint32_t* gens,
                                int32_t ngens,
                                MateStatus* status);
MateStatusCode mate_settle(MateInstance* instance, MateStatus* status);
MateStatusCode mate_settle_if_dirty(MateInstance* instance, MateStatus* status);
MateStatusCode mate_apply_clock(MateInstance* instance,
                                int32_t clock_id,
                                MateEdge edge,
                                const MateInputUpdate* updates_before_edge,
                                int32_t update_count,
                                MateStatus* status);
MateStatusCode mate_apply_reset(MateInstance* instance,
                                int32_t reset_id,
                                MateEdge edge,
                                MateStatus* status);
MateStatusCode mate_get_output(const MateInstance* instance,
                               int32_t output_id,
                               uint64_t* words,
                               int32_t nwords,
                               MateStatus* status);
/*
 * Number of full combinational evaluations run on this instance since it was
 * created. Every evaluation sweeps the entire design (there is no activity
 * scheduling), so the delta across a simulation instant is the honest measure
 * of how much redundant work that instant cost. Always available -- unlike
 * observables, this is not affected by --dpi-no-observables.
 */
MateStatusCode mate_evaluate_count(const MateInstance* instance,
                                   uint64_t* out_count,
                                   MateStatus* status);
MateStatusCode mate_get_observable(const MateInstance* instance,
                                   int32_t observable_id,
                                   uint64_t* words,
                                   int32_t nwords,
                                   MateStatus* status);

/*
 * Bulk read of every observable's current value in one call, for waveform
 * capture. `words` must be exactly mate_observable_snapshot_words_total(model)
 * long; each observable's value starts at its
 * mate_observable_snapshot_offset(model, id).
 */
MateStatusCode mate_get_all_observables(const MateInstance* instance,
                                        uint64_t* words,
                                        int32_t nwords,
                                        MateStatus* status);

#ifdef __cplusplus
}
#endif
