cmake_minimum_required(VERSION 3.15)
project(CustomHDL VERSION 0.1.0 LANGUAGES CXX)

# Set C++20 standard
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Add some useful compiler flags
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -pedantic)
endif()

# Check if slang submodule is initialized
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/slang/CMakeLists.txt")
    message(FATAL_ERROR
        "Slang submodule not found. Please run:\n"
        "  git submodule update --init --recursive"
    )
endif()

# Add slang as a subdirectory
# This builds slang as part of your project
message(STATUS "Adding slang from external/slang")
add_subdirectory(external/slang)

# Create the main executable
add_executable(custom_hdl_compiler
    src/main.cpp
    src/types.cpp
    src/ir_nodes.cpp
    src/ir_expression.cpp
    src/expression_parser.cpp
    src/syntax_extract.cpp
    src/ir_builder.cpp
)

# Link against slang
target_link_libraries(custom_hdl_compiler PRIVATE
    slang_slang
    boost_unordered
)

# Include directories
target_include_directories(custom_hdl_compiler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/external/slang/include
    ${CMAKE_CURRENT_SOURCE_DIR}/external/slang/external
    ${CMAKE_CURRENT_BINARY_DIR}/external/slang/source
)

# Optional: Add install target
install(TARGETS custom_hdl_compiler
    RUNTIME DESTINATION bin
)

# Print build configuration
message(STATUS "")
message(STATUS "Custom HDL Compiler Configuration:")
message(STATUS "  Version: ${PROJECT_VERSION}")
message(STATUS "  Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "  C++ Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  C++ Standard: C++${CMAKE_CXX_STANDARD}")
message(STATUS "")
