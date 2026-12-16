cmake_minimum_required(VERSION 3.20)
project(Mate LANGUAGES CXX)

set(MATE_RELEASE_VERSION "dev" CACHE STRING "Human-readable Mate release version")
if(NOT MATE_RELEASE_VERSION STREQUAL "dev" AND NOT
   MATE_RELEASE_VERSION MATCHES "^[0-9]+[.][0-9]+[.][0-9]+(-[A-Za-z0-9-]+([.][A-Za-z0-9-]+)*)?$")
    message(FATAL_ERROR "Invalid MATE_RELEASE_VERSION: ${MATE_RELEASE_VERSION}")
endif()

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# Set C++20 standard
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Use ccache when available (mate-dev inherits it from the verilator base image; docker-run.sh persists CCACHE_DIR).
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
  set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

# Add some useful compiler flags
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -pedantic)
endif()

# Find pre-built slang.
# Debug consumers must use a Debug-built slang because SLANG_DEBUG changes ABI.
set(SLANG_DEBUG_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/external/slang-install-debug")
set(SLANG_RELEASE_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/external/slang-install")

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    if(EXISTS "${SLANG_DEBUG_PREFIX}/lib/cmake/slang/slangConfig.cmake")
        list(APPEND CMAKE_PREFIX_PATH "${SLANG_DEBUG_PREFIX}")
    elseif(EXISTS "/opt/slang-debug/lib/cmake/slang/slangConfig.cmake")
        list(APPEND CMAKE_PREFIX_PATH "/opt/slang-debug")
    else()
        message(FATAL_ERROR
            "Debug build requires a Debug-built slang install because SLANG_DEBUG changes ABI.\n"
            "Build it with:\n"
            "  CMAKE_BUILD_TYPE=Debug bash scripts/build_slang.sh\n"
            "or use:\n"
            "  make debug\n"
        )
    endif()
elseif(EXISTS "/opt/slang/lib/cmake/slang/slangConfig.cmake")
    list(APPEND CMAKE_PREFIX_PATH "/opt/slang")
elseif(EXISTS "${SLANG_RELEASE_PREFIX}/lib/cmake/slang/slangConfig.cmake")
    list(APPEND CMAKE_PREFIX_PATH "${SLANG_RELEASE_PREFIX}")
else()
    message(FATAL_ERROR
        "slang not found. Please build it first:\n"
        "  bash scripts/build_slang.sh"
    )
endif()
find_package(slang REQUIRED CONFIG)

# Dev/debug/sanitized builds check DFG node types after every pass (--check-dfg-types default).
if(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_definitions(MATE_DFG_TYPE_CHECK_DEFAULT)
endif()

# Check if yaml-cpp submodule is initialized
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/yaml-cpp/CMakeLists.txt")
    message(FATAL_ERROR
        "yaml-cpp submodule not found. Please run:\n"
        "  git submodule update --init --recursive"
    )
endif()

# Add yaml-cpp (disable tests/tools to speed up build)
set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory(external/yaml-cpp)

function(mate_configure_project_target target_name)
    # Ensure no optimizations in Debug builds for reliable debugging (project only, not slang)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target_name} PRIVATE -O0 -g3)
    endif()

    if(ENABLE_SANITIZERS)
        target_compile_options(${target_name} PRIVATE
            -fno-omit-frame-pointer
            -fsanitize=address,undefined
        )

        get_target_property(target_type ${target_name} TYPE)
        if(target_type STREQUAL "EXECUTABLE")
            target_link_options(${target_name} PRIVATE
                -fno-omit-frame-pointer
                -fsanitize=address,undefined
            )
        endif()
    endif()
endfunction()

if(ENABLE_SANITIZERS AND NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(FATAL_ERROR "ENABLE_SANITIZERS requires GCC or Clang")
endif()

set(MATEIR_SOURCES
    src/mateir/constant_value.cpp
    src/mateir/dfg.cpp
    src/mateir/dfg_eval.cpp
    src/mateir/dfg_types.cpp
    src/mateir/ir_json.cpp
    src/mateir/lang_metadata.cpp
    src/mateir/module.cpp
    src/mateir/types.cpp
)

set(SYSTEMVERILOG_FRONTEND_SOURCES
    src/frontends/systemverilog/domain_facts.cpp
    src/frontends/systemverilog/passes/cdc_annotations.cpp
    src/frontends/systemverilog/passes/cdc_check.cpp
    src/frontends/systemverilog/passes/cdc_emit.cpp
    src/frontends/systemverilog/passes/clock_reset_demands.cpp
    src/frontends/systemverilog/passes/condition_normalization.cpp
    src/frontends/systemverilog/elaboration/constant_eval.cpp
    src/frontends/systemverilog/elaboration/select_path.cpp
    src/frontends/systemverilog/passes/constant_fold.cpp
    src/frontends/systemverilog/passes/cse.cpp
    src/frontends/systemverilog/passes/dce.cpp
    src/frontends/systemverilog/passes/dfg_inline.cpp
    src/frontends/systemverilog/passes/domains_propagate_and_check.cpp
    src/frontends/systemverilog/elaboration/elaboration.cpp
    src/frontends/systemverilog/elaboration/expr_build.cpp
    src/frontends/systemverilog/elaboration/expr_types.cpp
    src/frontends/systemverilog/passes/extractor.cpp
    src/frontends/systemverilog/passes/flop_resolve.cpp
    src/frontends/systemverilog/elaboration/generate_elaboration.cpp
    src/frontends/systemverilog/elaboration/hierarchy_elaboration.cpp
    src/frontends/systemverilog/elaboration/symbol_table.cpp
    src/frontends/systemverilog/passes/global_domain_resolve.cpp
    src/frontends/systemverilog/passes/io_domains_set.cpp
    src/frontends/systemverilog/passes/sync_domain_propagate.cpp
    src/frontends/systemverilog/passes/top_io_domains_emit.cpp
    src/frontends/systemverilog/passes/top_io_domains_infer.cpp
    src/frontends/systemverilog/passes/type_propagation.cpp
    src/frontends/systemverilog/passes/vectorize.cpp
    src/frontends/systemverilog/elaboration/type_resolve.cpp
    src/frontends/systemverilog/syntax_helpers.cpp
    src/frontends/systemverilog/systemverilog_frontend.cpp
    src/frontends/systemverilog/systemverilog_pipeline.cpp
    src/frontends/systemverilog/unresolved.cpp
)

set(BIT_VECTOR_VALUE_SOURCES
    src/util/bit_vector_value.cpp
)

set(RTL_RUNTIME_SOURCES
    src/sim/runtime_model.cpp
    src/sim/runtime_metadata.cpp
)

set(RTL_RUNTIME_COMPILER_SOURCES
    src/sim/runtime_compiler.cpp
)

set(ABI_NATIVE_SOURCES
    src/abi/abi_native.cpp
    src/abi/dpi_recorder.cpp
)

set(TRACER_SOURCES
    src/tracer/tracer.cpp
    src/tracer/vcd_backend.cpp
)

# mate_version recorded in the serialized MateIR (src/mateir/ir_json.cpp). The header is
# regenerated on every build by cmake/mate_version.cmake.in (priority: -DMATE_VERSION=..., then
# $MATE_VERSION, then a hash of src/**, never the git HEAD) and only touched when the version
# changes. Release metadata is generated separately so changing the release label or Git
# provenance does not recompile the IR reader/writer or affect MateIR compatibility.
set(MATE_VERSION_HEADER_DIR ${CMAKE_BINARY_DIR}/generated)
set(MATE_VERSION_HEADER ${MATE_VERSION_HEADER_DIR}/mate_version.h)
set(MATE_RELEASE_HEADER ${MATE_VERSION_HEADER_DIR}/mate_release.h)
set(MATE_VERSION_DEFINE "")
if(MATE_VERSION)
    set(MATE_VERSION_DEFINE "-DMATE_VERSION=${MATE_VERSION}")
endif()
add_custom_target(mate_version_header ALL
    COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR} -DOUT=${MATE_VERSION_HEADER}
            ${MATE_VERSION_DEFINE} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/mate_version.cmake.in
    COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR} -DOUT=${MATE_RELEASE_HEADER}
            -DMATE_RELEASE_VERSION=${MATE_RELEASE_VERSION} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/mate_release.cmake.in
    BYPRODUCTS ${MATE_VERSION_HEADER} ${MATE_RELEASE_HEADER}
    COMMENT "Generating Mate version headers"
    VERBATIM)

add_library(mate-mateir STATIC ${MATEIR_SOURCES})
target_include_directories(mate-mateir PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(mate-mateir SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/external/nlohmann)
target_include_directories(mate-mateir PRIVATE ${MATE_VERSION_HEADER_DIR})
add_dependencies(mate-mateir mate_version_header)
target_link_libraries(mate-mateir PUBLIC mate-bit-vector-value PRIVATE slang::slang)
mate_configure_project_target(mate-mateir)

add_library(mate-systemverilog-frontend STATIC ${SYSTEMVERILOG_FRONTEND_SOURCES})
target_include_directories(mate-systemverilog-frontend
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/external/yaml-cpp/include
)
target_link_libraries(mate-systemverilog-frontend
    PUBLIC mate-mateir
    PRIVATE slang::slang yaml-cpp
)
mate_configure_project_target(mate-systemverilog-frontend)

add_library(mate-bit-vector-value STATIC ${BIT_VECTOR_VALUE_SOURCES})
target_include_directories(mate-bit-vector-value PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
mate_configure_project_target(mate-bit-vector-value)

add_library(mate-rtl-runtime STATIC ${RTL_RUNTIME_SOURCES})
target_include_directories(mate-rtl-runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mate-rtl-runtime PUBLIC mate-mateir mate-bit-vector-value)
mate_configure_project_target(mate-rtl-runtime)

add_library(mate-rtl-runtime-compiler STATIC ${RTL_RUNTIME_COMPILER_SOURCES})
target_include_directories(mate-rtl-runtime-compiler PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mate-rtl-runtime-compiler PUBLIC
    mate-systemverilog-frontend
    mate-rtl-runtime
)
mate_configure_project_target(mate-rtl-runtime-compiler)

# No mateir/frontend/yaml-cpp/slang dependency by design: this is the ABI
# backend linked into DPI simulation binaries (tests/common/verilator.mk),
# and Phase 2E requires those to be absent from that link.
add_library(mate-abi-native STATIC ${ABI_NATIVE_SOURCES})
target_include_directories(mate-abi-native PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
mate_configure_project_target(mate-abi-native)

add_library(mate-vcd-tracer STATIC external/cpp-vcd-tracer/src/vcd_tracer.cpp)
target_include_directories(mate-vcd-tracer PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/external/cpp-vcd-tracer/src
)
mate_configure_project_target(mate-vcd-tracer)

# Only depends on the public Mate ABI header (mate_model_abi.h) and
# mate-vcd-tracer (itself dependency-free), same no-compiler-internals rule
# as mate-abi-native: any ABI consumer (a Verilator shell, a cocotb/taxi DPI
# backend, a standalone driver) can link this without pulling in
# mateir/frontend/yaml-cpp/slang.
add_library(mate-tracer STATIC ${TRACER_SOURCES})
target_include_directories(mate-tracer PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(mate-tracer PUBLIC mate-vcd-tracer)
mate_configure_project_target(mate-tracer)

# Offline reconstruction of +MATE_DPI_RECORD recordings (src/replay). The model comes from the
# per-test generated archive: tests/common/verilator.mk links replay_entry.cpp with this library
# and <top>_dpi.a (which carries the native ABI and the tracer objects this library calls).
add_library(mate-replay STATIC
    src/replay/name_table.cpp
    src/replay/rec_reader.cpp
    src/replay/rec_index.cpp
    src/replay/replay_engine.cpp
    src/replay/compare.cpp
    src/replay/query.cpp
    src/replay/replay_main.cpp
)
target_include_directories(mate-replay PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(mate-replay PUBLIC mate-tracer mate-rtl-runtime mate-mateir mate-bit-vector-value Threads::Threads)
mate_configure_project_target(mate-replay)

add_library(mate-dpi-codegen STATIC src/dpi_codegen/dpi_codegen.cpp src/dpi_codegen/dpi_lib_link.cpp)
target_include_directories(mate-dpi-codegen PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(mate-dpi-codegen PUBLIC
    mate-rtl-runtime-compiler
    Threads::Threads
    slang::slang
)
mate_configure_project_target(mate-dpi-codegen)

add_executable(mate src/main.cpp)
target_include_directories(mate PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mate PRIVATE
    mate-rtl-runtime-compiler
    mate-dpi-codegen
    slang::slang
    Threads::Threads
)
mate_configure_project_target(mate)

# mateq: MateIR query CLI (docs/mateq_spec.md). nlohmann is PRIVATE to mate-mateir, so its
# include dir is added here.
add_executable(mateq
    src/tools/mateq/main.cpp
    src/tools/mateq/index.cpp
    src/tools/mateq/refs.cpp
    src/tools/mateq/output.cpp
    src/tools/mateq/commands_objects.cpp
    src/tools/mateq/commands_traversal.cpp
    src/tools/mateq/commands_domains.cpp
    src/tools/mateq/path_report.cpp
    src/tools/mateq/loader.cpp
    src/tools/mateq/commands_expr.cpp
    src/tools/mateq/commands_diff.cpp
    src/tools/mateq/commands_resources.cpp
    src/tools/mateq/traversal.cpp
    src/tools/mateq/sha256.cpp)
target_include_directories(mateq PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(mateq SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/external/nlohmann)
target_link_libraries(mateq PRIVATE mate-mateir)
mate_configure_project_target(mateq)

foreach(tool IN ITEMS mate mateq)
    target_include_directories(${tool} PRIVATE ${MATE_VERSION_HEADER_DIR})
    add_dependencies(${tool} mate_version_header)
endforeach()

install(TARGETS mate mateq RUNTIME DESTINATION bin COMPONENT mate-dist)
install(FILES skills/mateq/SKILL.md DESTINATION skills/mateq COMPONENT mate-dist)
install(PROGRAMS scripts/mate-use DESTINATION . COMPONENT mate-dist)

add_executable(mate-fixed-value-diff-test tests/unit/fixed_value_diff_test.cpp)
target_include_directories(mate-fixed-value-diff-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mate-fixed-value-diff-test PRIVATE mate-bit-vector-value)
mate_configure_project_target(mate-fixed-value-diff-test)

add_executable(mate-bit-vector-value-test tests/unit/bit_vector_value_test.cpp)
target_include_directories(mate-bit-vector-value-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mate-bit-vector-value-test PRIVATE mate-bit-vector-value)
mate_configure_project_target(mate-bit-vector-value-test)

add_executable(mate-pass-unit-test tests/unit/constant_fold_test.cpp)
target_include_directories(mate-pass-unit-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mate-pass-unit-test PRIVATE mate-systemverilog-frontend)
mate_configure_project_target(mate-pass-unit-test)

# Print build configuration
message(STATUS "")
message(STATUS "Mate Configuration:")
message(STATUS "  Version: ${MATE_RELEASE_VERSION}")
message(STATUS "  Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "  C++ Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  C++ Standard: C++${CMAKE_CXX_STANDARD}")
message(STATUS "")
