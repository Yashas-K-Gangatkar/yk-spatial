cmake_minimum_required(VERSION 3.16)
project(yk_spatial LANGUAGES CXX)

option(YK_SANITIZE "Build with ASan+UBSan" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Hardened flag set (mirrors build.sh — keep the two in sync)
set(YK_HARDEN_FLAGS
    -Wall -Wextra -Wpedantic
    -fstack-protector-strong
    -D_FORTIFY_SOURCE=2)

if(YK_SANITIZE)
    # -O1 so fortify actually instruments; keep frame pointers for reports
    add_compile_options(-O1 -g -fsanitize=address,undefined
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
else()
    add_compile_options(-O2)
endif()

add_link_options(-Wl,-z,relro,-z,now)

enable_testing()

add_executable(test_engine test_engine.cpp)
target_compile_options(test_engine PRIVATE ${YK_HARDEN_FLAGS})
add_test(NAME engine COMMAND test_engine)

find_package(Python3 COMPONENTS Interpreter Development)
if(Python3_FOUND)
    find_package(pybind11 QUIET)
    if(pybind11_FOUND)
        pybind11_add_module(yk_spatial bindings.cpp)
        target_compile_options(yk_spatial PRIVATE ${YK_HARDEN_FLAGS})
    else()
        message(STATUS "pybind11 not found — Python extension skipped "
                       "(pip install pybind11, then re-run cmake)")
    endif()
endif()

# V2 Mechanical Sympathy Native Benchmark
add_executable(benchmark_v2_fast benchmark_v2_fast.cpp)
target_compile_features(benchmark_v2_fast PRIVATE cxx_std_20)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|AppleClang|GNU")
    target_compile_options(benchmark_v2_fast PRIVATE -O3 -march=native)
endif()
