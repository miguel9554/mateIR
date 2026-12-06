.PHONY: analyze clean force

ROOT_DIR = ../..
PROJECT_ROOT = $(ROOT_DIR)/../..
RTL_DIR = $(ROOT_DIR)/rtl
MODULE_NAME = $(notdir $(realpath $(ROOT_DIR)))
STATIC_BUILD_TARGET ?= dev
STATIC_BUILD_PRESET ?= $(if $(filter noop,$(STATIC_BUILD_TARGET)),dev,$(STATIC_BUILD_TARGET))
STATIC_BUILD_DIR = $(PROJECT_ROOT)/build/$(STATIC_BUILD_PRESET)

RTL_GEN_DIR = $(RTL_DIR)/generated
RTL_PKGS = $(shell find -L $(RTL_DIR) -path $(RTL_GEN_DIR) -prune -o -type f -name "*_pkg.sv" -print)
RTL_SRCS = $(RTL_PKGS) $(shell find -L $(RTL_DIR) -path $(RTL_GEN_DIR) -prune -o -type f \( -name "*.v" -o -name "*.sv" \) -print | grep -v "_pkg.sv")
DOMAINS_YAML = $(RTL_DIR)/$(MODULE_NAME).domains.yaml
INFERRED_DOMAINS_YAML = $(RTL_DIR)/$(MODULE_NAME).inferred.domains.yaml
INFER_TOP_DOMAINS_ARG = $(if $(INFER_TOP_DOMAINS),--infer-top-domains,)
EMIT_INFERRED_DOMAINS_ARG = $(if $(INFER_TOP_DOMAINS),--emit-inferred-domains $(INFERRED_DOMAINS_YAML),)
INFERRED_CDC_DIR = $(RTL_DIR)
INFER_SYNCHRONIZERS_ARG = $(if $(INFER_SYNCHRONIZERS),--infer-synchronizers,)
EMIT_INFERRED_SYNCHRONIZERS_ARG = $(if $(INFER_SYNCHRONIZERS),--emit-inferred-synchronizers $(INFERRED_CDC_DIR),)
DOMAINS_ARG = $(if $(INFER_TOP_DOMAINS),,$(if $(wildcard $(DOMAINS_YAML)),--domains $(DOMAINS_YAML),))

STATIC_ANALYZER = $(STATIC_BUILD_DIR)/mate
SANITIZER_ENV =
ifeq ($(STATIC_BUILD_PRESET),sanitized)
SANITIZER_ENV = ASAN_OPTIONS=symbolize=1,detect_leaks=0,abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1,halt_on_error=1
endif

# Per-test optional args (from static.args file)
EXTRA_ARGS = $(shell cat static.args 2>/dev/null)
DEBUG_NODES_ARG = $(if $(DEBUG_NODES),--debug-nodes $(DEBUG_NODES),)
DEBUG_NODE_DEPS_ARG = $(if $(DEBUG_NODE_DEPS),--debug-node-deps $(DEBUG_NODE_DEPS),)
DEBUG_NODE_PATHS_ARG = $(if $(DEBUG_NODE_PATHS),--debug-node-paths $(DEBUG_NODE_PATHS),)

all: analyze

# analyze is two mate runs. The frontend run compiles the RTL once and writes the final MateIR
# (IR_FILE, via --emit-ir); every option that affects the frontend (INFER_*, --emit-inferred-*,
# --domains, --debug-nodes, EXTRA_ARGS / static.args) goes on it. The consumer run is
# `mate --ir IR_FILE --analyze` with only the consumer options (--debug-node-deps/paths).
#
# The frontend run is not cached: it has side effects that callers and the per-test
# regression.sh scripts rely on every time (its stdout, the emitted inferred YAMLs, debug_output/),
# so IR_FILE depends on `force`. IR_FILE lives next to the Makefile, not in debug_output/, so
# `rm -rf debug_output` does not delete it.
IR_FILE = $(MODULE_NAME).mateir.json

# A failed frontend run must not leave a truncated IR_FILE behind.
.DELETE_ON_ERROR:

analyze: $(IR_FILE)
	$(SANITIZER_ENV) $(STATIC_ANALYZER) --ir $(IR_FILE) --analyze --top $(MODULE_NAME) \
		$(DEBUG_NODE_DEPS_ARG) \
		$(DEBUG_NODE_PATHS_ARG)
	#@find debug_output -type f -name '*.dot' -print0 | \
		#xargs -0 -P$$(nproc) -I{} sh -c 'echo "Generating $${1%.dot}.svg"; dot -Tsvg "$$1" -o "$${1%.dot}.svg"' _ {}

$(IR_FILE): force
	$(MAKE) -C $(PROJECT_ROOT) $(STATIC_BUILD_TARGET)
	rm -rf debug_output
	$(SANITIZER_ENV) $(STATIC_ANALYZER) --top $(MODULE_NAME) \
		$(INFER_TOP_DOMAINS_ARG) \
		$(EMIT_INFERRED_DOMAINS_ARG) \
		$(INFER_SYNCHRONIZERS_ARG) \
		$(EMIT_INFERRED_SYNCHRONIZERS_ARG) \
		$(DOMAINS_ARG) \
		$(DEBUG_NODES_ARG) \
		$(EXTRA_ARGS) \
		--emit-ir $@ \
		$(RTL_SRCS)

force:

clean:
	rm -rf debug_output $(IR_FILE)
