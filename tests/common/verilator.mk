.PHONY: simulate clean force prep replay

TRACE_FORMAT ?= VCD
ifeq ($(TRACE_FORMAT),VCD)
TRACE_FLAG = --trace --trace-underscore
TRACE_EXT = vcd
else ifeq ($(TRACE_FORMAT),FST)
TRACE_FLAG = --trace-fst --trace-underscore
TRACE_EXT = fst
else
$(error TRACE_FORMAT must be VCD or FST)
endif

WAVES ?= waves.$(TRACE_EXT)

# WAVES_ENABLE=0 drops Verilator's own waveform dump: the model is built
# without --trace and the run gets no +WAVES=, which tb_common.sv reads as
# "skip $dumpvars". Every run otherwise dumps the entire TB hierarchy --
# RTL DUT, DPI wrapper and checkers -- which dominates wall time and makes
# any measurement of the DPI model itself meaningless.
WAVES_ENABLE ?= 1
ifeq ($(WAVES_ENABLE),0)
TRACE_FLAG =
WAVES_ARG =
else ifeq ($(WAVES_ENABLE),1)
WAVES_ARG = +WAVES=$(WAVES)
else
$(error WAVES_ENABLE must be 0 or 1)
endif

ROOT_DIR       = ../..
PROJECT_ROOT   = $(ROOT_DIR)/../..
RTL_DIR        = $(ROOT_DIR)/rtl
TB_DIR         = $(ROOT_DIR)/tb
GEN_DIR        = $(TB_DIR)/generated
MODULE_NAME    = $(notdir $(realpath $(ROOT_DIR)))

# Source file discovery — packages before modules that import them
RTL_GEN_DIR  = $(RTL_DIR)/generated
RTL_PKGS     = $(shell find -L $(RTL_DIR) -path $(RTL_GEN_DIR) -prune -o -type f -name "*_pkg.sv" -print)
RTL_SRCS     = $(RTL_PKGS) $(shell find -L $(RTL_DIR) -path $(RTL_GEN_DIR) -prune -o -type f \( -name "*.v" -o -name "*.sv" \) -print | grep -v "_pkg.sv")
DPI_DIR      = $(TB_DIR)/dpi
TB_SRCS      = $(shell find -L $(TB_DIR) \( -path $(GEN_DIR) -o -path $(DPI_DIR) \) -prune -o -type f \( -name "*.v" -o -name "*.sv" \) -print)
# Wall-clock time DPI helper, used by tb_common for simulation-speed reporting.
DPI_TIME_C   = $(TB_DIR)/common/dpi_time.c
GEN_SRCS     = $(shell find -L $(GEN_DIR) -type f \( -name "*.v" -o -name "*.sv" \) 2>/dev/null)
DOMAINS_YAML = $(RTL_DIR)/$(MODULE_NAME).domains.yaml
TOP_MODULE   = tb
OUT          = obj_dir/V$(TOP_MODULE)
GEN_TB_SCRIPT = $(PROJECT_ROOT)/tools/gen_tb.py
GEN_TB_OUTPUTS = $(GEN_DIR)/tb.sv $(GEN_DIR)/uut_if.sv $(GEN_DIR)/checker_dpi.sv

# -Wno-ZERODLY: tb_common.sv's progress-reporting delay (step_ns) is a real
# variable set from a runtime plusarg (PROGRESS_STEP_NS), so Verilator can
# never statically know whether it's zero -- this is genuinely unresolvable,
# not a lint issue in any particular test's RTL, and whether it actually
# surfaces depends on unrelated scheduling details of the rest of the design
# (e.g. it's silent with the default tb.sv but not with TB_VARIANT's leaner
# ones), so it belongs in the blanket default here, not a per-test waiver.
VERILATOR_WARNS ?= -Wno-TIMESCALEMOD -Wno-WIDTHTRUNC -Wno-ZERODLY
VERILATOR_WARNS += $(shell cat verilator.warns 2>/dev/null)
SEED_ARG = $(if $(seed),+verilator+seed+$(seed))

# Set DPI=1 to build and run against the compiled DPI model instead of RTL-only.
DPI ?= 0
# Set GENERATE_TB=0 to use existing files in tb/generated without rerunning gen_tb.py.
GENERATE_TB ?= 1

ifneq ($(GENERATE_TB),0)
ifneq ($(GENERATE_TB),1)
$(error GENERATE_TB must be 0 or 1)
endif
endif

# TB_VARIANT selects which single-DUT tb.sv gen_tb.py emits, for isolated
# simulation-performance measurement of one side at a time (no dual
# instantiation, no checker_dpi comparison -- see
# gen_tb.py's gen_tb_solo). Leave empty for the normal DPI=1 (dual RTL+DPI
# with checker) / DPI=0 (RTL only) testbenches.
#   TB_VARIANT=dpi-only  (requires DPI=1) -- DPI model only
#   TB_VARIANT=rtl-only  (requires DPI=0) -- RTL module only
# Run both variants on the same module and compare tb_common's [SIM SPEED]
# report from each run for an apples-to-apples RTL-vs-DPI comparison, e.g.:
#   make simulate DPI=0 TB_VARIANT=rtl-only
#   make simulate DPI=1 TB_VARIANT=dpi-only
TB_VARIANT ?=
ifneq ($(TB_VARIANT),)
ifeq ($(filter $(TB_VARIANT),dpi-only rtl-only),)
$(error TB_VARIANT must be empty, dpi-only, or rtl-only)
endif
endif

ifeq ($(DPI),1)

# DPI_OBSERVABLES=0 builds a compute-only model (mate --dpi-no-observables):
# the generated code stops copying every internal node's value into its
# observable storage slot. That makes the model faster but unreadable -- the
# DPI tracer and any mate_get_observable call throw -- so it is incompatible
# with dpi-vcd-compare and only makes sense for speed measurement or for a
# regression run that only checks port-level DPI-vs-RTL equivalence.
DPI_OBSERVABLES ?= 1
ifeq ($(DPI_OBSERVABLES),0)
DPI_OBSERVABLES_ARG = --dpi-no-observables
else ifeq ($(DPI_OBSERVABLES),1)
DPI_OBSERVABLES_ARG =
else
$(error DPI_OBSERVABLES must be 0 or 1)
endif

DPI_BUILD_TARGET ?= dev
# When DPI_BUILD_TARGET=noop (regression pre-builds the tree once upfront),
# DPI_BUILD_PRESET still selects which prebuilt build dir to use.
DPI_BUILD_PRESET ?= $(if $(filter noop,$(DPI_BUILD_TARGET)),dev,$(DPI_BUILD_TARGET))
BUILD_DIR   = $(PROJECT_ROOT)/build/$(DPI_BUILD_PRESET)
DPI_GEN_DIR = $(RTL_GEN_DIR)
GEN_SV_PKG  = $(DPI_GEN_DIR)/$(MODULE_NAME)_dpi_pkg.sv
GEN_SV      = $(DPI_GEN_DIR)/$(MODULE_NAME)_dpi.sv
DPI_LIB     = $(DPI_GEN_DIR)/$(MODULE_NAME)_dpi.a
GEN_STAMP   = $(DPI_GEN_DIR)/.stamp

# The build is two steps. The frontend (slang, passes) runs once and writes the final MateIR as
# JSON (IR_FILE, via mate --emit-ir). The codegen step (mate --ir ... --dpi-lib) reads that file and
# never sees the RTL. FRONTEND_ARGS adds frontend-only mate options (e.g. --dump-passes,
# --params N=V). FRONTEND_FLAGS_STAMP holds the frontend flag string and is rewritten only when
# that string changes, so changing a make variable that reaches the frontend (DOMAINS_YAML,
# FRONTEND_ARGS, the source list) rebuilds the IR and nothing else does.
IR_FILE = $(DPI_GEN_DIR)/$(MODULE_NAME).mateir.json
FRONTEND_ARGS ?=
FRONTEND_FLAGS = --top $(MODULE_NAME) --domains $(DOMAINS_YAML) $(FRONTEND_ARGS) $(RTL_SRCS)
FRONTEND_FLAGS_STAMP = $(DPI_GEN_DIR)/.frontend.flags

# A mate run that fails midway must not leave a truncated IR/stamp that looks up to date.
.DELETE_ON_ERROR:

# mate --dpi-lib compiles the generated DPI glue/model into one self-contained
# static library; Verilator only needs to link it, not compile any of our
# C++ itself. These are the only two things that step needs to know about our
# tree: where svdpi.h/our headers live, and which of our own static libraries
# to fold into the output archive.
#
# DPI_LINK_LIB_FILES is the space-separated form, used as a real prerequisite
# of $(GEN_STAMP) below -- mate --dpi-lib extracts these archives' *current*
# object code into the merged output, so a content change in any of them
# (e.g. mate-tracer.a rebuilt from an unrelated source edit that doesn't
# touch mate's own sources) must invalidate the stamp even when $(BUILD_DIR)/
# mate itself didn't change. DPI_LINK_LIBS is the same list joined with
# commas, matching --dpi-link-libs's expected CLI format.
empty :=
space := $(empty) $(empty)
comma := ,
DPI_INCLUDE_DIRS = $(abspath $(PROJECT_ROOT)/src),$(abspath $(PROJECT_ROOT)/external/slang/external/ieee1800),$(abspath $(PROJECT_ROOT)/external/cpp-vcd-tracer/src)
DPI_LINK_LIB_FILES = $(abspath $(BUILD_DIR)/libmate-abi-native.a) $(abspath $(BUILD_DIR)/libmate-tracer.a) $(abspath $(BUILD_DIR)/libmate-vcd-tracer.a)
DPI_LINK_LIBS = $(subst $(space),$(comma),$(DPI_LINK_LIB_FILES))

# Sanitized preset: compile the generated DPI model with the same sanitizer
# flags as libmate-abi-native (see CMakeLists ENABLE_SANITIZERS), pull the
# sanitizer runtimes into the final Verilator link, and run both mate and the
# simulation binary with the repo's standard ASan/UBSan options.
DPI_CXX_FLAGS_ARG =
DPI_SANITIZE_LDFLAGS =
ifeq ($(DPI_BUILD_PRESET),sanitized)
DPI_SANITIZE_FLAGS = -fno-omit-frame-pointer -fsanitize=address,undefined
DPI_CXX_FLAGS_ARG = --dpi-cxx-flags '$(DPI_SANITIZE_FLAGS)'
DPI_SANITIZE_LDFLAGS = -fsanitize=address,undefined
SANITIZER_ENV = ASAN_OPTIONS=symbolize=1,detect_leaks=0,abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1,halt_on_error=1
endif

SRCS = $(RTL_SRCS) $(TB_SRCS) $(GEN_SRCS) $(GEN_SV_PKG) $(GEN_SV)

$(info RTL_SRCS=$(RTL_SRCS))
$(info TB_SRCS=$(TB_SRCS))
$(info GEN_SRCS=$(GEN_SRCS))

prep: force
	@if [ "$(DPI_BUILD_TARGET)" != "noop" ]; then \
		$(MAKE) -C $(PROJECT_ROOT) $(DPI_BUILD_TARGET); \
	fi

ifeq ($(TB_VARIANT),rtl-only)
$(error TB_VARIANT=rtl-only requires DPI=0)
endif

ifeq ($(GENERATE_TB),1)
$(GEN_TB_OUTPUTS): $(RTL_SRCS) $(DOMAINS_YAML) $(GEN_TB_SCRIPT) force
ifeq ($(TB_VARIANT),dpi-only)
	cd $(PROJECT_ROOT) && python tools/gen_tb.py --dpi-only $(MODULE_NAME)
else
	cd $(PROJECT_ROOT) && python tools/gen_tb.py --dpi $(MODULE_NAME)
endif
endif

$(FRONTEND_FLAGS_STAMP): force
	@mkdir -p $(DPI_GEN_DIR)
	@printf '%s\n' '$(FRONTEND_FLAGS)' | cmp -s - $@ || printf '%s\n' '$(FRONTEND_FLAGS)' > $@

$(IR_FILE): $(RTL_SRCS) $(DOMAINS_YAML) $(BUILD_DIR)/mate $(FRONTEND_FLAGS_STAMP) | prep
	mkdir -p $(DPI_GEN_DIR)
	$(SANITIZER_ENV) $(BUILD_DIR)/mate \
		--top $(MODULE_NAME) \
		--domains $(DOMAINS_YAML) \
		$(FRONTEND_ARGS) \
		--emit-ir $@ \
		$(RTL_SRCS)

$(GEN_STAMP): $(IR_FILE) $(BUILD_DIR)/mate $(DPI_LINK_LIB_FILES) | prep
	mkdir -p $(DPI_GEN_DIR)
	$(SANITIZER_ENV) $(BUILD_DIR)/mate \
		--ir $(IR_FILE) \
		--dpi-lib \
		--top $(MODULE_NAME) \
		--output-dir $(DPI_GEN_DIR) \
		--module-name $(MODULE_NAME)_dpi \
		--function-prefix mate_$(MODULE_NAME) \
		--dpi-out-lib $(DPI_LIB) \
		--dpi-include-dirs $(DPI_INCLUDE_DIRS) \
		--dpi-link-libs $(DPI_LINK_LIBS) \
		$(DPI_OBSERVABLES_ARG) \
		$(DPI_CXX_FLAGS_ARG)
	touch $(GEN_STAMP)

$(GEN_SV_PKG) $(GEN_SV) $(DPI_LIB): $(GEN_STAMP)

$(OUT): $(GEN_DIR)/tb.sv $(DPI_LIB) | prep
	rm -rf obj_dir
	verilator $(TRACE_FLAG) --timing --cc --exe --build --main \
		$(VERILATOR_WARNS) \
		--top-module $(TOP_MODULE) \
		-I$(RTL_DIR) \
		-LDFLAGS '$(abspath $(DPI_LIB)) $(DPI_SANITIZE_LDFLAGS)' \
		$(SRCS) \
		$(DPI_TIME_C)

# --- offline reconstruction (src/replay) -------------------------------------
# 'make replay' builds mate-replay: replay_entry.cpp + libmate-replay.a linked with this test's
# generated model archive. Replay needs a model with observables; when this test is built
# compute-only (DPI_OBSERVABLES=0) a second, observable-enabled archive is generated from the same
# IR into $(DPI_GEN_DIR)/replay. Use:
#   make simulate DPI=1 PLUSARGS=+MATE_DPI_RECORD=run.rec
#   $(REPLAY_BIN) vcd run.rec -o run.vcd   (see src/replay/replay.md)
REPLAY_ENTRY = $(abspath $(PROJECT_ROOT)/src/replay/replay_entry.cpp)
REPLAY_LIB_FILE = $(abspath $(BUILD_DIR)/libmate-replay.a)
# the name table reads the MateIR (mate-replay --ir): the IR reader and the runtime metadata come from these archives
REPLAY_IR_LIBS = $(abspath $(BUILD_DIR)/libmate-rtl-runtime.a) $(abspath $(BUILD_DIR)/libmate-mateir.a) $(abspath $(BUILD_DIR)/libmate-bit-vector-value.a)
REPLAY_BIN = $(DPI_GEN_DIR)/mate-replay
ifeq ($(DPI_OBSERVABLES),0)
REPLAY_MODEL_DIR = $(DPI_GEN_DIR)/replay
REPLAY_MODEL_LIB = $(REPLAY_MODEL_DIR)/$(MODULE_NAME)_dpi.a
$(REPLAY_MODEL_LIB): $(IR_FILE) $(BUILD_DIR)/mate $(DPI_LINK_LIB_FILES) | prep
	mkdir -p $(REPLAY_MODEL_DIR)
	$(SANITIZER_ENV) $(BUILD_DIR)/mate \
		--ir $(IR_FILE) \
		--dpi-lib \
		--top $(MODULE_NAME) \
		--output-dir $(REPLAY_MODEL_DIR) \
		--module-name $(MODULE_NAME)_dpi \
		--function-prefix mate_$(MODULE_NAME) \
		--dpi-out-lib $@ \
		--dpi-include-dirs $(DPI_INCLUDE_DIRS) \
		--dpi-link-libs $(DPI_LINK_LIBS) \
		$(DPI_CXX_FLAGS_ARG)
else
REPLAY_MODEL_LIB = $(DPI_LIB)
endif

$(REPLAY_BIN): $(REPLAY_MODEL_LIB) $(REPLAY_LIB_FILE) $(REPLAY_IR_LIBS) $(REPLAY_ENTRY)
	c++ -std=c++20 -O2 $(DPI_SANITIZE_FLAGS) -I$(abspath $(PROJECT_ROOT)/src) $(REPLAY_ENTRY) \
		$(REPLAY_LIB_FILE) $(REPLAY_IR_LIBS) $(abspath $(REPLAY_MODEL_LIB)) -pthread -o $@

replay: $(REPLAY_BIN)

clean:
	rm -rf obj_dir waves.vcd waves.fst $(DPI_GEN_DIR)

else

SRCS = $(RTL_SRCS) $(TB_SRCS) $(GEN_SRCS)

$(info RTL_SRCS=$(RTL_SRCS))
$(info TB_SRCS=$(TB_SRCS))
$(info GEN_SRCS=$(GEN_SRCS))

ifeq ($(TB_VARIANT),dpi-only)
$(error TB_VARIANT=dpi-only requires DPI=1)
endif

ifeq ($(GENERATE_TB),1)
$(GEN_TB_OUTPUTS): $(RTL_SRCS) $(DOMAINS_YAML) $(GEN_TB_SCRIPT) force
ifeq ($(TB_VARIANT),rtl-only)
	cd $(PROJECT_ROOT) && python tools/gen_tb.py --rtl-only $(MODULE_NAME)
else
	cd $(PROJECT_ROOT) && python tools/gen_tb.py $(MODULE_NAME)
endif
endif

$(OUT): $(SRCS) $(GEN_DIR)/tb.sv
	rm -rf obj_dir
	verilator $(TRACE_FLAG) --binary --x-initial unique --main-top-name TOP \
		$(VERILATOR_WARNS) --top $(TOP_MODULE) -I$(RTL_DIR) $(SRCS) $(DPI_TIME_C)

clean:
	rm -rf obj_dir waves.vcd waves.fst

endif

# Extra +plusargs for the sim run, e.g. PLUSARGS=+PROGRESS_STEP_NS=500
PLUSARGS ?=

$(WAVES): $(OUT) force
	$(SANITIZER_ENV) ./obj_dir/V$(TOP_MODULE) $(WAVES_ARG) $(SEED_ARG) $(PLUSARGS)

simulate:
	$(MAKE) $(WAVES)

# --- DPI tracer vs Verilator VCD comparison -------------------------------
# Cross-validates the DPI wrapper's own waveform tracer (src/tracer/,
# +MATE_DPI_TRACE) against Verilator's native RTL trace produced by this
# same Makefile, using the compiler's own MateIR JSON (IR_FILE, the file the DPI
# model was generated from) as the source of truth for what must match.
# Requires DPI=1. This exercises the DPI model's tracer.
#
# DPI_TRACE_FLAT selects the tracer's flat-hierarchy mode (see
# src/tracer/vcd_backend.h) -- it must stay 1 for this comparison to have a
# chance of matching the IR hierarchy; grouped mode (0) nests every signal
# under a synthetic inputs/outputs/signals/flops sub-scope that the IR
# knows nothing about, so it exists here only to sanity-check that
# dpi-vcd-compare actually fails against the wrong hierarchy shape.
VCD_COMPARE_BUILD_TARGET ?= dev
VCD_COMPARE_BUILD_DIR = $(PROJECT_ROOT)/build/vcd-compare/$(VCD_COMPARE_BUILD_TARGET)
VCD_COMPARE = $(VCD_COMPARE_BUILD_DIR)/vcd-compare
DPI_TRACE_VCD ?= dpi_trace.vcd
DPI_TRACE_FLAT ?= 1
DPI_TRACE_TOP_SCOPE = $(MODULE_NAME)_dpi
RTL_TOP_SCOPE = tb.uut

dpi-vcd-compare:
ifneq ($(DPI),1)
	$(error dpi-vcd-compare requires DPI=1)
endif
ifeq ($(DPI_OBSERVABLES),0)
	$(error dpi-vcd-compare needs a traceable model; drop DPI_OBSERVABLES=0)
endif
	$(MAKE) $(WAVES) PLUSARGS="+MATE_DPI_TRACE=$(DPI_TRACE_VCD) $(if $(filter 1,$(DPI_TRACE_FLAT)),+MATE_DPI_TRACE_FLAT=1) $(PLUSARGS)"
	cmake --preset $(VCD_COMPARE_BUILD_TARGET) -S $(PROJECT_ROOT)/tools/vcd-compare
	cmake --build $(VCD_COMPARE_BUILD_DIR) --parallel
	$(SANITIZER_ENV) $(VCD_COMPARE) --ir $(IR_FILE) \
		dpi=$(DPI_TRACE_VCD):$(DPI_TRACE_TOP_SCOPE) \
		verilator=$(WAVES):$(RTL_TOP_SCOPE)

force:
