cmake_minimum_required(VERSION 3.16)
project(riscv_pipeline_simulator LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(riscv_core STATIC
    src/processor.cpp
    src/riscv_utils.cpp
)
target_include_directories(riscv_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(riscv_core PRIVATE -Wall -Wextra -Werror)
endif()

add_executable(simulator src/main.cpp)
target_link_libraries(simulator PRIVATE riscv_core)

enable_testing()
add_executable(test_simulator tests/test_simulator.cpp)
target_link_libraries(test_simulator PRIVATE riscv_core)
add_test(NAME simulator_unit_tests COMMAND test_simulator)
