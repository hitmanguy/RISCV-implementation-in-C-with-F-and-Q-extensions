#ifndef RISCV_CONSTANTS_H
#define RISCV_CONSTANTS_H

#include <array>
#include <cstdint>
#include <string>

using int32 = int32_t;
using uint32 = uint32_t;
using int64 = int64_t;
using uint64 = uint64_t;
using uint8 = uint8_t;

// Quad-precision (RV32Q) type scaffold reserved for future extension work.
#ifdef __GNUC__
using float128 = __float128;
#else
struct float128 {
    uint64 low;
    uint64 high;
};
#endif

constexpr uint32 MEMORY_SIZE = 64 * 1024;   // 64 KiB byte-addressed data memory
constexpr uint32 INSTR_MEMORY_SIZE = 1024;  // 1024 x 32-bit instruction slots

constexpr uint32 NOP_INSTRUCTION = 0x00000013;   // addi x0, x0, 0
constexpr uint32 HALT_INSTRUCTION = 0x00000000;  // simulator halt sentinel

extern const std::array<std::string, 32> REG_NAMES;
extern const std::array<std::string, 32> FREG_NAMES;

#endif  // RISCV_CONSTANTS_H
