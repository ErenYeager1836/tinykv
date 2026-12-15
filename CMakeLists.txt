cmake_minimum_required(VERSION 3.20)
project(tinykv VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Export compile commands for language servers
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Build configuration options
option(ENABLE_SANITIZERS "Enable Address and UndefinedBehavior sanitizers" OFF)
option(ENABLE_WERROR "Treat warnings as errors" ON)
option(ENABLE_STATIC "Build statically linked binary" OFF)
option(BUILD_TESTS "Build test suite" ON)
option(BUILD_BENCHMARKS "Build benchmark helper binaries" ON)
option(BUILD_FUZZERS "Build libFuzzer targets (requires Clang)" OFF)

# Strict warnings and language dialect flags
set(TINYKV_COMMON_FLAGS
    -Wall
    -Wextra
    -Wpedantic
    -Wconversion
    -Wsign-conversion
    -Wshadow
    -fno-exceptions
    -fno-rtti
)

if(ENABLE_WERROR)
    list(APPEND TINYKV_COMMON_FLAGS -Werror)
endif()

if(ENABLE_SANITIZERS)
    list(APPEND TINYKV_COMMON_FLAGS
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
    )
    set(TINYKV_LINK_FLAGS -fsanitize=address,undefined)
endif()

# Extreme binary size optimization flags for MinSizeRel
if(CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
    list(APPEND TINYKV_COMMON_FLAGS
        -Os
        -flto
        -ffunction-sections
        -fdata-sections
    )
    list(APPEND TINYKV_LINK_FLAGS
        -flto
        -Wl,--gc-sections
        -s
    )
endif()

if(ENABLE_STATIC)
    list(APPEND TINYKV_LINK_FLAGS -static)
endif()

# Core server executable
add_executable(tinykv
    src/main.cpp
    src/server.cpp
    src/resp.cpp
    src/commands.cpp
    src/hashtable.cpp
)

target_compile_options(tinykv PRIVATE ${TINYKV_COMMON_FLAGS})
if(TINYKV_LINK_FLAGS)
    target_link_options(tinykv PRIVATE ${TINYKV_LINK_FLAGS})
endif()
target_include_directories(tinykv PRIVATE src)

# Tests
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# Fuzz targets. With BUILD_FUZZERS=ON (Clang) they link libFuzzer plus
# ASan/UBSan; otherwise they link a small replay driver and the seed corpus
# runs as an ordinary regression test under any compiler.
foreach(target resp hashtable)
    if(target STREQUAL "resp")
        set(fuzz_src src/resp.cpp)
    else()
        set(fuzz_src src/hashtable.cpp)
    endif()
    if(BUILD_FUZZERS)
        add_executable(fuzz_${target} fuzz/fuzz_${target}.cpp ${fuzz_src})
        target_include_directories(fuzz_${target} PRIVATE src)
        target_compile_options(fuzz_${target} PRIVATE -g -O1 -fsanitize=fuzzer,address,undefined
                               -fno-sanitize-recover=undefined)
        target_link_options(fuzz_${target} PRIVATE -fsanitize=fuzzer,address,undefined)
    elseif(BUILD_TESTS)
        add_executable(fuzz_${target}_replay fuzz/fuzz_${target}.cpp fuzz/replay_main.cpp ${fuzz_src})
        target_include_directories(fuzz_${target}_replay PRIVATE src)
        target_compile_options(fuzz_${target}_replay PRIVATE ${TINYKV_COMMON_FLAGS})
        if(TINYKV_LINK_FLAGS)
            target_link_options(fuzz_${target}_replay PRIVATE ${TINYKV_LINK_FLAGS})
        endif()
        add_test(NAME fuzz_${target}_corpus
                 COMMAND fuzz_${target}_replay ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/${target})
    endif()
endforeach()

# Benchmarks
if(BUILD_BENCHMARKS)
    add_executable(startup_bench bench/startup_bench.cpp)
    target_compile_options(startup_bench PRIVATE ${TINYKV_COMMON_FLAGS})
    if(TINYKV_LINK_FLAGS)
        target_link_options(startup_bench PRIVATE ${TINYKV_LINK_FLAGS})
    endif()
endif()
