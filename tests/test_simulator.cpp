#include "processor.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void expect_eq_i32(const std::string& name, int32 actual, int32 expected) {
    if (actual == expected) {
        g_passed++;
    } else {
        g_failed++;
        std::cerr << "[FAIL] " << name << ": expected " << expected << " (0x" << std::hex
                  << static_cast<uint32>(expected) << "), got " << std::dec << actual << " (0x"
                  << std::hex << static_cast<uint32>(actual) << std::dec << ")\n";
    }
}

void expect_eq_u64(const std::string& name, uint64_t actual, uint64_t expected) {
    if (actual == expected) {
        g_passed++;
    } else {
        g_failed++;
        std::cerr << "[FAIL] " << name << ": expected " << expected << ", got " << actual << "\n";
    }
}

void expect_near_f32(const std::string& name, float actual, float expected, float eps = 1e-5f) {
    if (std::fabs(actual - expected) <= eps) {
        g_passed++;
    } else {
        g_failed++;
        std::cerr << "[FAIL] " << name << ": expected " << expected << ", got " << actual << "\n";
    }
}

// Minimal RV32I/M/F instruction encoders for readable, exact tests
uint32 enc_r(uint32 f7, uint32 rs2, uint32 rs1, uint32 f3, uint32 rd, uint32 op = 0x33) {
    return ((f7 & 0x7FU) << 25) | ((rs2 & 0x1FU) << 20) | ((rs1 & 0x1FU) << 15) |
           ((f3 & 0x7U) << 12) | ((rd & 0x1FU) << 7) | (op & 0x7FU);
}

uint32 enc_i(int32 imm, uint32 rs1, uint32 f3, uint32 rd, uint32 op = 0x13) {
    return ((static_cast<uint32>(imm) & 0xFFFU) << 20) | ((rs1 & 0x1FU) << 15) |
           ((f3 & 0x7U) << 12) | ((rd & 0x1FU) << 7) | (op & 0x7FU);
}

uint32 enc_s(int32 imm, uint32 rs2, uint32 rs1, uint32 f3, uint32 op = 0x23) {
    const uint32 u = static_cast<uint32>(imm) & 0xFFFU;
    return (((u >> 5) & 0x7FU) << 25) | ((rs2 & 0x1FU) << 20) | ((rs1 & 0x1FU) << 15) |
           ((f3 & 0x7U) << 12) | ((u & 0x1FU) << 7) | (op & 0x7FU);
}

uint32 enc_b(int32 imm, uint32 rs2, uint32 rs1, uint32 f3) {
    const uint32 u = static_cast<uint32>(imm);
    return (((u >> 12) & 0x1U) << 31) | (((u >> 5) & 0x3FU) << 25) | ((rs2 & 0x1FU) << 20) |
           ((rs1 & 0x1FU) << 15) | ((f3 & 0x7U) << 12) | (((u >> 1) & 0xFU) << 8) |
           (((u >> 11) & 0x1U) << 7) | 0x63U;
}

uint32 enc_u(uint32 imm20, uint32 rd, uint32 op) {
    return ((imm20 & 0xFFFFFU) << 12) | ((rd & 0x1FU) << 7) | (op & 0x7FU);
}

uint32 enc_j(int32 imm, uint32 rd) {
    const uint32 u = static_cast<uint32>(imm);
    return (((u >> 20) & 0x1U) << 31) | (((u >> 1) & 0x3FFU) << 21) |
           (((u >> 11) & 0x1U) << 20) | (((u >> 12) & 0xFFU) << 12) |
           ((rd & 0x1FU) << 7) | 0x6FU;
}

uint32 enc_r4(uint32 rs3, uint32 fmt, uint32 rs2, uint32 rs1, uint32 rm, uint32 rd, uint32 op) {
    return ((rs3 & 0x1FU) << 27) | ((fmt & 0x3U) << 25) | ((rs2 & 0x1FU) << 20) |
           ((rs1 & 0x1FU) << 15) | ((rm & 0x7U) << 12) | ((rd & 0x1FU) << 7) | (op & 0x7FU);
}

void test_rv32i_alu_and_x0() {
    Processor cpu;
    cpu.load_program({
        enc_i(12, 0, 0, 0),            // addi x0, x0, 12  (ignored)
        enc_i(10, 0, 0, 1),            // addi x1, x0, 10
        enc_i(-3, 0, 0, 2),            // addi x2, x0, -3
        enc_r(0x00, 2, 1, 0, 3),       // add  x3, x1, x2  = 7
        enc_r(0x20, 2, 1, 0, 4),       // sub  x4, x1, x2  = 13
        enc_i(2, 1, 1, 5),             // slli x5, x1, 2   = 40
        enc_i(1, 2, 5, 6),             // srli x6, x2, 1   = 0x7FFFFFFE
        enc_i(0x401, 2, 5, 7),         // srai x7, x2, 1   = -2
        enc_u(0x12345, 8, 0x37),       // lui  x8, 0x12345
        enc_u(0x1, 9, 0x17),           // auipc x9, 0x1    (PC=0x24 -> 0x1024)
        enc_s(0, 4, 0, 2),             // sw   x4, 0(x0)   = 13
        enc_i(0, 0, 2, 10, 0x03),      // lw   x10, 0(x0)  = 13
        HALT_INSTRUCTION,
    });
    cpu.run_until_halt(100, false);

    expect_eq_i32("x0 hardwired zero", cpu.regs[0], 0);
    expect_eq_i32("add", cpu.regs[3], 7);
    expect_eq_i32("sub", cpu.regs[4], 13);
    expect_eq_i32("slli", cpu.regs[5], 40);
    expect_eq_i32("srli", cpu.regs[6], static_cast<int32>(0x7FFFFFFEU));
    expect_eq_i32("srai", cpu.regs[7], -2);
    expect_eq_i32("lui", cpu.regs[8], 0x12345000);
    expect_eq_i32("auipc", cpu.regs[9], 0x1024);
    expect_eq_i32("lw/sw roundtrip", cpu.regs[10], 13);
}

void test_forwarding_priority_exmem_over_memwb() {
    Processor cpu;
    // Both MEM/WB (first addi x1 = 1) and EX/MEM (second addi x1 = 99) target x1
    // when `add x2, x1, x1` enters EX. Fresher EX/MEM value (99) MUST win.
    cpu.load_program({
        enc_i(1, 0, 0, 1),             // addi x1, x0, 1   (MEM/WB during add)
        enc_i(99, 0, 0, 1),            // addi x1, x0, 99  (EX/MEM during add)
        enc_r(0x00, 1, 1, 0, 2),       // add  x2, x1, x1  -> must be 198, NOT 2
        enc_i(5, 2, 0, 3),             // addi x3, x2, 5   -> 203
        HALT_INSTRUCTION,
    });
    cpu.run_until_halt(50, false);

    expect_eq_i32("EX/MEM beats MEM/WB forwarding", cpu.regs[2], 198);
    expect_eq_i32("chained forwarding after priority", cpu.regs[3], 203);
}

void test_load_use_stall() {
    Processor cpu;
    cpu.load_program({
        enc_i(0, 0, 2, 1, 0x03),       // lw   x1, 0(x0)  -> 42
        enc_i(8, 1, 0, 2),             // addi x2, x1, 8  -> load-use stall, x2 = 50
        HALT_INSTRUCTION,
    });
    cpu.write_word(0, 42);
    cpu.run_until_halt(50, false);

    expect_eq_i32("load-use forwarded result", cpu.regs[2], 50);
    expect_eq_u64("load-use stall count", cpu.load_stall_count, 1);
}

void test_branches_and_jumps() {
    Processor cpu;
    cpu.load_program({
        enc_i(5, 0, 0, 1),             // 0x00: addi x1, x0, 5
        enc_i(5, 0, 0, 2),             // 0x04: addi x2, x0, 5
        enc_b(8, 2, 1, 0),             // 0x08: beq  x1, x2, +8 -> 0x10 (taken)
        enc_i(111, 0, 0, 3),           // 0x0C: flushed
        enc_i(10, 0, 0, 4),            // 0x10: addi x4, x0, 10
        enc_b(8, 2, 1, 1),             // 0x14: bne  x1, x2, +8 (not taken)
        enc_i(20, 0, 0, 5),            // 0x18: addi x5, x0, 20
        enc_j(8, 6),                   // 0x1C: jal  x6, +8 -> 0x24 (x6 = 0x20)
        enc_i(222, 0, 0, 7),           // 0x20: flushed
        enc_i(0x2C, 0, 0, 8),          // 0x24: addi x8, x0, 0x2C
        enc_i(0, 8, 0, 9, 0x67),       // 0x28: jalr x9, x8, 0 -> 0x2C (x9 = 0x2C)
        enc_i(333, 0, 0, 10),          // 0x2C? wait PC=0x2C is target!
        enc_i(77, 0, 0, 11),           // 0x30: addi x11, x0, 77
        HALT_INSTRUCTION,
    });
    cpu.run_until_halt(100, false);

    expect_eq_i32("beq flushed younger instr", cpu.regs[3], 0);
    expect_eq_i32("beq target executed", cpu.regs[4], 10);
    expect_eq_i32("bne not-taken fallthrough", cpu.regs[5], 20);
    expect_eq_i32("jal link addr", cpu.regs[6], 0x20);
    expect_eq_i32("jal flushed younger instr", cpu.regs[7], 0);
    expect_eq_i32("jalr link addr", cpu.regs[9], 0x2C);
    expect_eq_i32("jalr target executed", cpu.regs[10], 333);
    expect_eq_i32("post-jalr instr", cpu.regs[11], 77);
    expect_eq_u64("branch count", cpu.branch_count, 4);
    expect_eq_u64("branch taken count", cpu.branch_taken, 3);
    expect_eq_u64("control hazard flush count", cpu.control_hazard_count, 3);
}

void test_rv32m_extension() {
    Processor cpu;
    cpu.load_program({
        enc_i(7, 0, 0, 1),             // x1 = 7
        enc_i(-6, 0, 0, 2),            // x2 = -6
        enc_r(0x01, 2, 1, 0, 3),       // mul  x3, x1, x2   = -42
        enc_r(0x01, 2, 1, 1, 4),       // mulh x4, x1, x2   = -1
        enc_r(0x01, 1, 3, 4, 5),       // div  x5, x3, x1   = -6
        enc_r(0x01, 0, 1, 4, 6),       // div  x6, x1, x0   = -1 (spec)
        enc_r(0x01, 0, 1, 5, 7),       // divu x7, x1, x0   = 0xFFFFFFFF (spec)
        enc_r(0x01, 1, 2, 6, 8),       // rem  x8, x2, x1   = -6
        enc_r(0x01, 0, 1, 7, 9),       // remu x9, x1, x0   = 7 (spec)
        enc_u(0x80000, 10, 0x37),      // x10 = INT32_MIN (0x80000000)
        enc_i(-1, 0, 0, 11),           // x11 = -1
        enc_r(0x01, 11, 10, 4, 12),    // div x12, INT32_MIN, -1 = INT32_MIN
        enc_r(0x01, 11, 10, 6, 13),    // rem x13, INT32_MIN, -1 = 0
        HALT_INSTRUCTION,
    });
    cpu.run_until_halt(100, false);

    expect_eq_i32("mul", cpu.regs[3], -42);
    expect_eq_i32("mulh", cpu.regs[4], -1);
    expect_eq_i32("div", cpu.regs[5], -6);
    expect_eq_i32("div by zero spec", cpu.regs[6], -1);
    expect_eq_i32("divu by zero spec", cpu.regs[7], static_cast<int32>(0xFFFFFFFFU));
    expect_eq_i32("rem", cpu.regs[8], -6);
    expect_eq_i32("remu by zero spec", cpu.regs[9], 7);
    expect_eq_i32("div overflow spec", cpu.regs[12], std::numeric_limits<int32>::min());
    expect_eq_i32("rem overflow spec", cpu.regs[13], 0);
}

void test_rv32f_and_f0_hazards() {
    Processor cpu;
    cpu.load_program({
        enc_i(7, 0, 0, 1),                      // x1 = 7
        enc_i(-7, 0, 0, 2),                     // x2 = -7
        enc_i(16, 0, 0, 3),                     // x3 = 16
        enc_r(0x68, 0, 1, 0, 0, 0x53),          // fcvt.s.w f0, x1        -> f0 = 7.0
        enc_r(0x68, 0, 2, 0, 1, 0x53),          // fcvt.s.w f1, x2        -> f1 = -7.0
        enc_r(0x68, 0, 3, 0, 2, 0x53),          // fcvt.s.w f2, x3        -> f2 = 16.0
        enc_r(0x00, 1, 0, 0, 3, 0x53),          // fadd.s f3, f0, f1      -> 0.0 (uses f0!)
        enc_r(0x08, 0, 1, 0, 4, 0x53),          // fmul.s f4, f1, f0      -> -49.0
        enc_r4(0, 0, 0, 2, 0, 5, 0x43),         // fmadd.s f5, f2, f0, f0 -> 16*7 + 7 = 119.0
        enc_r(0x2C, 0, 2, 0, 6, 0x53),          // fsqrt.s f6, f2         -> 4.0
        enc_r(0x60, 0, 1, 0, 4, 0x53),          // fcvt.w.s x4, f1        -> -7
        enc_r(0x50, 0, 1, 0, 5, 0x53),          // fle.s x5, f1, f0       -> 1 (-7 <= 7)
        enc_r(0x50, 0, 1, 1, 6, 0x53),          // flt.s x6, f1, f0       -> 1 (-7 < 7)
        enc_r(0x50, 0, 1, 2, 7, 0x53),          // feq.s x7, f1, f0       -> 0 (-7 == 7)
        enc_r(0x50, 0, 0, 2, 8, 0x53),          // feq.s x8, f0, f0       -> 1 (7 == 7)
        enc_s(0, 5, 0, 2, 0x27),                // fsw f5, 0(x0)          -> mem[0] = 119.0
        enc_i(0, 0, 2, 0, 0x07),                // flw f0, 0(x0)          -> f0 = 119.0
        enc_r(0x00, 6, 0, 0, 7, 0x53),          // fadd.s f7, f0, f6      -> load-use stall on f0! 123.0
        HALT_INSTRUCTION,
    });
    cpu.run_until_halt(120, false);

    expect_near_f32("fcvt.s.w positive into f0", cpu.fregs[0], 119.0f);
    expect_near_f32("fcvt.s.w negative", cpu.fregs[1], -7.0f);
    expect_near_f32("fadd.s forwarding f0", cpu.fregs[3], 0.0f);
    expect_near_f32("fmul.s", cpu.fregs[4], -49.0f);
    expect_near_f32("fmadd.s", cpu.fregs[5], 119.0f);
    expect_near_f32("fsqrt.s", cpu.fregs[6], 4.0f);
    expect_eq_i32("fcvt.w.s negative", cpu.regs[4], -7);
    expect_eq_i32("fle.s", cpu.regs[5], 1);
    expect_eq_i32("flt.s", cpu.regs[6], 1);
    expect_eq_i32("feq.s false", cpu.regs[7], 0);
    expect_eq_i32("feq.s true", cpu.regs[8], 1);
    expect_near_f32("flw f0 load-use stall result", cpu.fregs[7], 123.0f);
    expect_eq_u64("f0 load-use stall triggered", cpu.load_stall_count, 1);
}

}  // namespace

int main() {
    test_rv32i_alu_and_x0();
    test_forwarding_priority_exmem_over_memwb();
    test_load_use_stall();
    test_branches_and_jumps();
    test_rv32m_extension();
    test_rv32f_and_f0_hazards();

    std::cout << "Tests passed: " << g_passed << ", failed: " << g_failed << "\n";
    return (g_failed == 0) ? 0 : 1;
}
