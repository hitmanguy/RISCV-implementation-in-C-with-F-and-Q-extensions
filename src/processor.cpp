#include "processor.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>

Processor::Processor() : data_memory(MEMORY_SIZE, 0) {
    reset();
}

void Processor::reset() {
    pc = 0;
    std::fill(regs.begin(), regs.end(), 0);
    std::fill(fregs.begin(), fregs.end(), 0.0f);
    regs[2] = static_cast<int32>(MEMORY_SIZE - 4);  // Initialize stack pointer to top word

    data_memory.assign(MEMORY_SIZE, 0);
    instruction_memory.clear();

    if_id_reg = {};
    if_id_reg.instruction = NOP_INSTRUCTION;

    id_ex_reg = {};
    id_ex_reg.raw_instruction = NOP_INSTRUCTION;
    id_ex_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);

    ex_mem_reg = {};
    ex_mem_reg.raw_instruction = NOP_INSTRUCTION;
    ex_mem_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);

    mem_wb_reg = {};
    mem_wb_reg.raw_instruction = NOP_INSTRUCTION;
    mem_wb_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);

    if_id_write_reg = if_id_reg;
    id_ex_write_reg = id_ex_reg;
    ex_mem_write_reg = ex_mem_reg;
    mem_wb_write_reg = mem_wb_reg;

    stall_if = false;
    flush_ifid = false;
    flush_idex = false;
    flush_exmem = false;

    cycle_count = 0;
    halted = false;
    pc_next_update = 0;
    has_pc_next_update = false;

    branch_count = 0;
    branch_taken = 0;
    load_stall_count = 0;
    control_hazard_count = 0;
}

void Processor::load_program(const std::vector<uint32>& program) {
    reset();
    if (program.empty()) {
        instruction_memory.assign(INSTR_MEMORY_SIZE, HALT_INSTRUCTION);
        return;
    }
    if (program.size() > INSTR_MEMORY_SIZE) {
        halted = true;
        std::cerr << "Error: Program size (" << program.size()
                  << ") exceeds instruction memory capacity (" << INSTR_MEMORY_SIZE << ").\n";
        return;
    }
    instruction_memory.assign(program.begin(), program.end());
    instruction_memory.resize(INSTR_MEMORY_SIZE, HALT_INSTRUCTION);
}

void Processor::write_word(uint32 addr, uint32 value) {
    if (addr % 4 != 0 || addr > MEMORY_SIZE - 4) {
        throw std::out_of_range("write_word: misaligned or out-of-bounds address");
    }
    for (uint32 i = 0; i < 4; ++i) {
        data_memory.at(addr + i) = static_cast<uint8>((value >> (i * 8)) & 0xFFU);
    }
}

uint32 Processor::read_word(uint32 addr) const {
    if (addr % 4 != 0 || addr > MEMORY_SIZE - 4) {
        throw std::out_of_range("read_word: misaligned or out-of-bounds address");
    }
    uint32 value = 0;
    for (uint32 i = 0; i < 4; ++i) {
        value |= static_cast<uint32>(data_memory.at(addr + i)) << (i * 8);
    }
    return value;
}

void Processor::fetch() {
    if (halted || stall_if) {
        if_id_write_reg = if_id_reg;
        return;
    }

    if (pc % 4 != 0) {
        halted = true;
        if_id_write_reg.instruction = HALT_INSTRUCTION;
    } else if (pc >= instruction_memory.size() * 4) {
        if_id_write_reg.instruction = HALT_INSTRUCTION;
    } else {
        if_id_write_reg.instruction = instruction_memory[pc / 4];
    }
    if_id_write_reg.pc = pc;
}

void Processor::decode() {
    if (halted) {
        id_ex_write_reg = {};
        id_ex_write_reg.raw_instruction = NOP_INSTRUCTION;
        id_ex_write_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);
        return;
    }

    const uint32 instr = if_id_reg.instruction;
    const uint32 current_pc = if_id_reg.pc;

    id_ex_write_reg = {};
    id_ex_write_reg.raw_instruction = instr;
    id_ex_write_reg.pc = current_pc;
    id_ex_write_reg.disasm_instr = disassemble(instr, current_pc);

    if (instr == NOP_INSTRUCTION || instr == HALT_INSTRUCTION) {
        return;
    }

    const uint32 opcode = get_opcode(instr);
    const uint32 funct3 = get_funct3(instr);
    const uint32 funct7 = get_funct7(instr);
    const uint32 rd_idx = get_rd(instr);
    const uint32 rs1_idx = get_rs1(instr);
    const uint32 rs2_idx = get_rs2(instr);
    const uint32 rs3_idx = get_rs3(instr);

    id_ex_write_reg.rd = rd_idx;
    id_ex_write_reg.rs1 = rs1_idx;
    id_ex_write_reg.rs2 = rs2_idx;
    id_ex_write_reg.rs3 = rs3_idx;

    regs[0] = 0;  // x0 is hardwired to zero
    id_ex_write_reg.read_data1 = regs[rs1_idx];
    id_ex_write_reg.read_data2 = regs[rs2_idx];
    id_ex_write_reg.read_data_fp1 = fregs[rs1_idx];
    id_ex_write_reg.read_data_fp2 = fregs[rs2_idx];
    id_ex_write_reg.read_data_fp3 = fregs[rs3_idx];

    auto squash_to_nop = [&]() {
        id_ex_write_reg.control = {};
        id_ex_write_reg.raw_instruction = NOP_INSTRUCTION;
        id_ex_write_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);
    };

    ControlSignals& ctrl = id_ex_write_reg.control;
    ctrl = {};
    ctrl.ALUOperation = ALUOps::ADD;

    switch (opcode) {
        case 0x37:  // LUI
            ctrl.RegWrite = true;
            ctrl.writesIntRd = true;
            ctrl.ALUSrc = true;
            ctrl.ALUOperation = ALUOps::PASSB;
            id_ex_write_reg.immediate = get_imm_u(instr);
            break;

        case 0x17:  // AUIPC
            ctrl.RegWrite = true;
            ctrl.writesIntRd = true;
            ctrl.ALUSrc = true;
            ctrl.ALUOperation = ALUOps::PASSPC;
            id_ex_write_reg.immediate = get_imm_u(instr);
            break;

        case 0x6F:  // JAL
            ctrl.RegWrite = true;
            ctrl.writesIntRd = true;
            ctrl.Jump = true;
            ctrl.ALUOperation = ALUOps::ADD;
            id_ex_write_reg.immediate = get_imm_j(instr);
            break;

        case 0x67:  // JALR
            if (funct3 == 0) {
                ctrl.RegWrite = true;
                ctrl.writesIntRd = true;
                ctrl.Jump = true;
                ctrl.usesRS1 = true;
                ctrl.ALUSrc = true;
                ctrl.ALUOperation = ALUOps::ADD;
                id_ex_write_reg.immediate = get_imm_i(instr);
            } else {
                squash_to_nop();
            }
            break;

        case 0x63:  // Branches (BEQ/BNE/BLT/BGE/BLTU/BGEU)
            if (funct3 == 0x0 || funct3 == 0x1 || funct3 == 0x4 ||
                funct3 == 0x5 || funct3 == 0x6 || funct3 == 0x7) {
                ctrl.Branch = true;
                ctrl.usesRS1 = true;
                ctrl.usesRS2 = true;
                ctrl.ALUSrc = false;
                ctrl.ALUOperation = ALUOps::SUB;
                id_ex_write_reg.immediate = get_imm_b(instr);
            } else {
                squash_to_nop();
            }
            break;

        case 0x03:  // LW
            if (funct3 == 0x2) {
                ctrl.RegWrite = true;
                ctrl.writesIntRd = true;
                ctrl.MemRead = true;
                ctrl.MemToReg = true;
                ctrl.usesRS1 = true;
                ctrl.ALUSrc = true;
                ctrl.ALUOperation = ALUOps::ADD;
                id_ex_write_reg.immediate = get_imm_i(instr);
            } else {
                squash_to_nop();
            }
            break;

        case 0x23:  // SW
            if (funct3 == 0x2) {
                ctrl.MemWrite = true;
                ctrl.usesRS1 = true;
                ctrl.usesRS2 = true;
                ctrl.ALUSrc = true;
                ctrl.ALUOperation = ALUOps::ADD;
                id_ex_write_reg.immediate = get_imm_s(instr);
            } else {
                squash_to_nop();
            }
            break;

        case 0x13:  // OP-IMM
            ctrl.RegWrite = true;
            ctrl.writesIntRd = true;
            ctrl.usesRS1 = true;
            ctrl.ALUSrc = true;
            id_ex_write_reg.immediate = get_imm_i(instr);
            switch (funct3) {
                case 0: ctrl.ALUOperation = ALUOps::ADD; break;
                case 1:
                    ctrl.ALUOperation = ALUOps::SLL;
                    id_ex_write_reg.immediate = static_cast<int32>(get_shamt_i(instr));
                    break;
                case 2: ctrl.ALUOperation = ALUOps::SLT; break;
                case 3: ctrl.ALUOperation = ALUOps::SLTU; break;
                case 4: ctrl.ALUOperation = ALUOps::XOR; break;
                case 5:
                    ctrl.ALUOperation = (((instr >> 30) & 1U) == 0) ? ALUOps::SRL : ALUOps::SRA;
                    id_ex_write_reg.immediate = static_cast<int32>(get_shamt_i(instr));
                    break;
                case 6: ctrl.ALUOperation = ALUOps::OR; break;
                case 7: ctrl.ALUOperation = ALUOps::AND; break;
                default: squash_to_nop(); break;
            }
            break;

        case 0x33:  // OP (RV32I + RV32M)
            ctrl.RegWrite = true;
            ctrl.writesIntRd = true;
            ctrl.usesRS1 = true;
            ctrl.usesRS2 = true;
            ctrl.ALUSrc = false;
            if (funct7 == 0x01) {
                switch (funct3) {
                    case 0: ctrl.ALUOperation = ALUOps::MUL; break;
                    case 1: ctrl.ALUOperation = ALUOps::MULH; break;
                    case 2: ctrl.ALUOperation = ALUOps::MULHSU; break;
                    case 3: ctrl.ALUOperation = ALUOps::MULHU; break;
                    case 4: ctrl.ALUOperation = ALUOps::DIV; break;
                    case 5: ctrl.ALUOperation = ALUOps::DIVU; break;
                    case 6: ctrl.ALUOperation = ALUOps::REM; break;
                    case 7: ctrl.ALUOperation = ALUOps::REMU; break;
                    default: squash_to_nop(); break;
                }
            } else {
                const bool alt = (funct7 == 0x20);
                switch (funct3) {
                    case 0: ctrl.ALUOperation = alt ? ALUOps::SUB : ALUOps::ADD; break;
                    case 1: ctrl.ALUOperation = ALUOps::SLL; break;
                    case 2: ctrl.ALUOperation = ALUOps::SLT; break;
                    case 3: ctrl.ALUOperation = ALUOps::SLTU; break;
                    case 4: ctrl.ALUOperation = ALUOps::XOR; break;
                    case 5: ctrl.ALUOperation = alt ? ALUOps::SRA : ALUOps::SRL; break;
                    case 6: ctrl.ALUOperation = ALUOps::OR; break;
                    case 7: ctrl.ALUOperation = ALUOps::AND; break;
                    default: squash_to_nop(); break;
                }
            }
            break;

        case 0x07:  // FLW
            if (funct3 == 0x2) {
                ctrl.isFP = true;
                ctrl.fpRegWrite = true;
                ctrl.writesFpFd = true;
                ctrl.fpMemRead = true;
                ctrl.fpMemToReg = true;
                ctrl.usesRS1 = true;
                ctrl.ALUSrc = true;
                ctrl.ALUOperation = ALUOps::ADD;
                id_ex_write_reg.immediate = get_imm_i(instr);
            } else {
                squash_to_nop();
            }
            break;

        case 0x27:  // FSW
            if (funct3 == 0x2) {
                ctrl.isFP = true;
                ctrl.fpMemWrite = true;
                ctrl.usesRS1 = true;
                ctrl.usesFS2 = true;
                ctrl.ALUSrc = true;
                ctrl.ALUOperation = ALUOps::ADD;
                id_ex_write_reg.immediate = get_imm_s(instr);
            } else {
                squash_to_nop();
            }
            break;

        case 0x43:  // FMADD.S
        case 0x47:  // FMSUB.S
        case 0x4B:  // FNMSUB.S
        case 0x4F:  // FNMADD.S
            ctrl.isFP = true;
            ctrl.fpRegWrite = true;
            ctrl.writesFpFd = true;
            ctrl.usesFS1 = true;
            ctrl.usesFS2 = true;
            ctrl.usesFS3 = true;
            if (opcode == 0x43) ctrl.FPUOperation = FPUOps::FMADD_S;
            else if (opcode == 0x47) ctrl.FPUOperation = FPUOps::FMSUB_S;
            else if (opcode == 0x4B) ctrl.FPUOperation = FPUOps::FNMSUB_S;
            else ctrl.FPUOperation = FPUOps::FNMADD_S;
            break;

        case 0x53:  // OP-FP (RV32F)
            ctrl.isFP = true;
            ctrl.usesFS1 = true;
            switch (funct7) {
                case 0b0000000:
                    ctrl.FPUOperation = FPUOps::FADD_S;
                    ctrl.fpRegWrite = true;
                    ctrl.writesFpFd = true;
                    ctrl.usesFS2 = true;
                    break;
                case 0b0000100:
                    ctrl.FPUOperation = FPUOps::FSUB_S;
                    ctrl.fpRegWrite = true;
                    ctrl.writesFpFd = true;
                    ctrl.usesFS2 = true;
                    break;
                case 0b0001000:
                    ctrl.FPUOperation = FPUOps::FMUL_S;
                    ctrl.fpRegWrite = true;
                    ctrl.writesFpFd = true;
                    ctrl.usesFS2 = true;
                    break;
                case 0b0001100:
                    ctrl.FPUOperation = FPUOps::FDIV_S;
                    ctrl.fpRegWrite = true;
                    ctrl.writesFpFd = true;
                    ctrl.usesFS2 = true;
                    break;
                case 0b0101100:
                    if (rs2_idx == 0) {
                        ctrl.FPUOperation = FPUOps::FSQRT_S;
                        ctrl.fpRegWrite = true;
                        ctrl.writesFpFd = true;
                    } else {
                        squash_to_nop();
                    }
                    break;
                case 0b0010000:
                    ctrl.FPUOperation = FPUOps::FSGNJ_S;
                    ctrl.fpRegWrite = true;
                    ctrl.writesFpFd = true;
                    ctrl.usesFS2 = true;
                    break;
                case 0b0010100:
                    ctrl.FPUOperation = FPUOps::FMINMAX_S;
                    ctrl.fpRegWrite = true;
                    ctrl.writesFpFd = true;
                    ctrl.usesFS2 = true;
                    break;
                case 0b1100000:
                    ctrl.FPUOperation = FPUOps::FCVT_W_S;
                    ctrl.RegWrite = true;
                    ctrl.writesIntRd = true;
                    ctrl.fpResultIsInt = true;
                    break;
                case 0b1110000:
                    if (funct3 == 0) {
                        ctrl.FPUOperation = FPUOps::FMV_X_W;
                        ctrl.RegWrite = true;
                        ctrl.writesIntRd = true;
                        ctrl.fpResultIsInt = true;
                    } else if (funct3 == 1) {
                        ctrl.FPUOperation = FPUOps::FCLASS_S;
                        ctrl.RegWrite = true;
                        ctrl.writesIntRd = true;
                        ctrl.fpResultIsInt = true;
                    } else {
                        squash_to_nop();
                    }
                    break;
                case 0b1010000:
                    ctrl.FPUOperation = FPUOps::FCMP_S;
                    ctrl.RegWrite = true;
                    ctrl.writesIntRd = true;
                    ctrl.usesFS2 = true;
                    ctrl.fpResultIsInt = true;
                    break;
                case 0b1101000:
                    ctrl.FPUOperation = FPUOps::FCVT_S_W;
                    ctrl.fpRegWrite = true;
                    ctrl.writesFpFd = true;
                    ctrl.usesRS1 = true;
                    ctrl.usesFS1 = false;
                    break;
                case 0b1111000:
                    if (funct3 == 0) {
                        ctrl.FPUOperation = FPUOps::FMV_W_X;
                        ctrl.fpRegWrite = true;
                        ctrl.writesFpFd = true;
                        ctrl.usesRS1 = true;
                        ctrl.usesFS1 = false;
                    } else {
                        squash_to_nop();
                    }
                    break;
                default:
                    squash_to_nop();
                    break;
            }
            if (ctrl.writesIntRd) {
                ctrl.fpRegWrite = false;
                ctrl.writesFpFd = false;
            } else if (ctrl.writesFpFd) {
                ctrl.RegWrite = false;
                ctrl.writesIntRd = false;
            } else if (id_ex_write_reg.raw_instruction != NOP_INSTRUCTION) {
                squash_to_nop();
            }
            break;

        default:
            std::cerr << "Warning [DECODE]: Unknown opcode 0x" << std::hex << opcode
                      << " at PC 0x" << current_pc << std::dec << ". Treating as NOP.\n";
            squash_to_nop();
            break;
    }
}

void Processor::execute() {
    if (halted) {
        ex_mem_write_reg = {};
        ex_mem_write_reg.raw_instruction = NOP_INSTRUCTION;
        ex_mem_write_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);
        return;
    }

    ex_mem_write_reg = {};
    ex_mem_write_reg.control = id_ex_reg.control;
    ex_mem_write_reg.rd = id_ex_reg.rd;
    ex_mem_write_reg.raw_instruction = id_ex_reg.raw_instruction;
    ex_mem_write_reg.pc = id_ex_reg.pc;
    ex_mem_write_reg.disasm_instr = id_ex_reg.disasm_instr;

    ControlSignals& ctrl = id_ex_reg.control;

    int32 forward_val1_int = id_ex_reg.read_data1;
    int32 forward_val2_int = id_ex_reg.read_data2;
    float forward_val1_fp = id_ex_reg.read_data_fp1;
    float forward_val2_fp = id_ex_reg.read_data_fp2;
    float forward_val3_fp = id_ex_reg.read_data_fp3;

    // Data forwarding priority:
    //   Apply MEM/WB FIRST, then EX/MEM SECOND so the fresher EX/MEM result
    //   always overrides an older MEM/WB write to the same register.
    //   Note: x0 is hardwired to 0 (rd != 0), while f0 (ft0) is writable in RV32F.
    if (mem_wb_reg.control.RegWrite && mem_wb_reg.rd != 0) {
        const int32 wb_data_int =
            mem_wb_reg.control.MemToReg ? mem_wb_reg.mem_read_data_int : mem_wb_reg.alu_result;
        if (ctrl.usesRS1 && mem_wb_reg.rd == id_ex_reg.rs1) forward_val1_int = wb_data_int;
        if (ctrl.usesRS2 && mem_wb_reg.rd == id_ex_reg.rs2) forward_val2_int = wb_data_int;
    }
    if (mem_wb_reg.control.fpRegWrite) {
        const float wb_data_fp =
            mem_wb_reg.control.fpMemToReg ? mem_wb_reg.mem_read_data_fp : mem_wb_reg.fp_alu_result;
        if (ctrl.usesFS1 && mem_wb_reg.rd == id_ex_reg.rs1) forward_val1_fp = wb_data_fp;
        if (ctrl.usesFS2 && mem_wb_reg.rd == id_ex_reg.rs2) forward_val2_fp = wb_data_fp;
        if (ctrl.usesFS3 && mem_wb_reg.rd == id_ex_reg.rs3) forward_val3_fp = wb_data_fp;
    }

    const bool ex_mem_is_load = ex_mem_reg.control.MemRead || ex_mem_reg.control.fpMemRead;
    if (!ex_mem_is_load) {
        if (ex_mem_reg.control.RegWrite && ex_mem_reg.rd != 0) {
            if (ctrl.usesRS1 && ex_mem_reg.rd == id_ex_reg.rs1) forward_val1_int = ex_mem_reg.alu_result;
            if (ctrl.usesRS2 && ex_mem_reg.rd == id_ex_reg.rs2) forward_val2_int = ex_mem_reg.alu_result;
        }
        if (ex_mem_reg.control.fpRegWrite) {
            if (ctrl.usesFS1 && ex_mem_reg.rd == id_ex_reg.rs1) forward_val1_fp = ex_mem_reg.fp_alu_result;
            if (ctrl.usesFS2 && ex_mem_reg.rd == id_ex_reg.rs2) forward_val2_fp = ex_mem_reg.fp_alu_result;
            if (ctrl.usesFS3 && ex_mem_reg.rd == id_ex_reg.rs3) forward_val3_fp = ex_mem_reg.fp_alu_result;
        }
    }

    const int32 alu_in1 = forward_val1_int;
    const int32 alu_in2 = ctrl.ALUSrc ? id_ex_reg.immediate : forward_val2_int;
    const float fpu_in1 = forward_val1_fp;
    const float fpu_in2 = forward_val2_fp;
    const float fpu_in3 = forward_val3_fp;

    int32 result_int = 0;
    float result_fp = 0.0f;

    if (ctrl.isFP) {
        const uint32 instr_bits = id_ex_reg.raw_instruction;
        const uint32 funct3 = get_funct3(instr_bits);
        const uint32 rs2_idx = get_rs2(instr_bits);

        if (ctrl.fpMemRead || ctrl.fpMemWrite) {
            // Effective address calculation for FLW / FSW uses the integer ALU path.
            result_int = alu_in1 + alu_in2;
            ex_mem_write_reg.alu_result = result_int;
        } else {
            switch (ctrl.FPUOperation) {
                case FPUOps::FADD_S: result_fp = fpu_in1 + fpu_in2; break;
                case FPUOps::FSUB_S: result_fp = fpu_in1 - fpu_in2; break;
                case FPUOps::FMUL_S: result_fp = fpu_in1 * fpu_in2; break;
                case FPUOps::FMADD_S: result_fp = std::fma(fpu_in1, fpu_in2, fpu_in3); break;
                case FPUOps::FMSUB_S: result_fp = std::fma(fpu_in1, fpu_in2, -fpu_in3); break;
                case FPUOps::FNMADD_S: result_fp = std::fma(-fpu_in1, fpu_in2, -fpu_in3); break;
                case FPUOps::FNMSUB_S: result_fp = std::fma(-fpu_in1, fpu_in2, fpu_in3); break;
                case FPUOps::FDIV_S:
                    result_fp = (fpu_in2 == 0.0f) ? std::copysign(INFINITY, fpu_in1) : (fpu_in1 / fpu_in2);
                    break;
                case FPUOps::FSQRT_S:
                    result_fp = (fpu_in1 < 0.0f && !std::isnan(fpu_in1)) ? NAN : std::sqrt(fpu_in1);
                    break;
                case FPUOps::FSGNJ_S:
                    switch (funct3) {
                        case 0: result_fp = std::copysign(std::abs(fpu_in1), fpu_in2); break;
                        case 1: result_fp = std::copysign(std::abs(fpu_in1), -fpu_in2); break;
                        case 2:
                            result_fp = std::copysign(
                                std::abs(fpu_in1),
                                bits_to_float(float_to_bits(fpu_in1) ^ float_to_bits(fpu_in2)));
                            break;
                        default: result_fp = NAN; break;
                    }
                    break;
                case FPUOps::FMINMAX_S:
                    switch (funct3) {
                        case 0:
                            result_fp = (std::isnan(fpu_in1) || std::isnan(fpu_in2))
                                            ? NAN
                                            : std::fmin(fpu_in1, fpu_in2);
                            break;
                        case 1:
                            result_fp = (std::isnan(fpu_in1) || std::isnan(fpu_in2))
                                            ? NAN
                                            : std::fmax(fpu_in1, fpu_in2);
                            break;
                        default: result_fp = NAN; break;
                    }
                    break;
                case FPUOps::FCVT_W_S:
                    if (rs2_idx == 0) {
                        if (std::isnan(fpu_in1) || std::isinf(fpu_in1)) {
                            result_int = std::numeric_limits<int32>::max();
                        } else {
                            result_int = static_cast<int32>(std::lrint(fpu_in1));
                        }
                    } else {
                        if (std::isnan(fpu_in1) || std::isinf(fpu_in1) || fpu_in1 < 0.0f) {
                            result_int = static_cast<int32>(std::numeric_limits<uint32>::max());
                        } else {
                            result_int = static_cast<int32>(static_cast<uint32>(std::lrint(fpu_in1)));
                        }
                    }
                    break;
                case FPUOps::FCVT_S_W:
                    if (rs2_idx == 0) {
                        result_fp = static_cast<float>(forward_val1_int);
                    } else {
                        result_fp = static_cast<float>(static_cast<uint32>(forward_val1_int));
                    }
                    break;
                case FPUOps::FMV_X_W:
                    result_int = static_cast<int32>(float_to_bits(fpu_in1));
                    break;
                case FPUOps::FMV_W_X:
                    result_fp = bits_to_float(static_cast<uint32>(forward_val1_int));
                    break;
                case FPUOps::FCLASS_S: {
                    const int c = std::fpclassify(fpu_in1);
                    uint32 mask = 0;
                    if (c == FP_INFINITE) mask = std::signbit(fpu_in1) ? (1U << 0) : (1U << 7);
                    else if (c == FP_NAN) mask = (1U << 9);
                    else if (c == FP_ZERO) mask = std::signbit(fpu_in1) ? (1U << 3) : (1U << 4);
                    else if (c == FP_SUBNORMAL) mask = std::signbit(fpu_in1) ? (1U << 2) : (1U << 5);
                    else if (c == FP_NORMAL) mask = std::signbit(fpu_in1) ? (1U << 1) : (1U << 6);
                    result_int = static_cast<int32>(mask);
                    break;
                }
                case FPUOps::FCMP_S:
                    // Standard RV32F funct3 encoding: 0=FLE.S, 1=FLT.S, 2=FEQ.S
                    switch (funct3) {
                        case 0x0:
                            result_int = (!std::isnan(fpu_in1) && !std::isnan(fpu_in2) && fpu_in1 <= fpu_in2) ? 1 : 0;
                            break;
                        case 0x1:
                            result_int = (!std::isnan(fpu_in1) && !std::isnan(fpu_in2) && fpu_in1 < fpu_in2) ? 1 : 0;
                            break;
                        case 0x2:
                            result_int = (!std::isnan(fpu_in1) && !std::isnan(fpu_in2) && fpu_in1 == fpu_in2) ? 1 : 0;
                            break;
                        default:
                            result_int = 0;
                            break;
                    }
                    break;
                case FPUOps::UNKNOWN:
                    std::cerr << "Error [EXECUTE]: Encountered unknown FPU operation. Treating as NOP.\n";
                    ctrl = {};
                    ex_mem_write_reg.control = {};
                    break;
            }

            if (ctrl.fpResultIsInt) {
                ex_mem_write_reg.alu_result = result_int;
            } else {
                ex_mem_write_reg.fp_alu_result = result_fp;
            }
        }
    } else {
        uint32 shamt = 0;
        if (ctrl.ALUOperation >= ALUOps::SLL && ctrl.ALUOperation <= ALUOps::SRA) {
            shamt = ctrl.ALUSrc ? static_cast<uint32>(id_ex_reg.immediate & 0x1F)
                                : static_cast<uint32>(alu_in2 & 0x1F);
        }
        switch (ctrl.ALUOperation) {
            case ALUOps::ADD:    result_int = alu_in1 + alu_in2; break;
            case ALUOps::SUB:    result_int = alu_in1 - alu_in2; break;
            case ALUOps::AND:    result_int = alu_in1 & alu_in2; break;
            case ALUOps::OR:     result_int = alu_in1 | alu_in2; break;
            case ALUOps::XOR:    result_int = alu_in1 ^ alu_in2; break;
            case ALUOps::SLT:    result_int = (alu_in1 < alu_in2) ? 1 : 0; break;
            case ALUOps::SLTU:   result_int = (static_cast<uint32>(alu_in1) < static_cast<uint32>(alu_in2)) ? 1 : 0; break;
            case ALUOps::SLL:    result_int = static_cast<int32>(static_cast<uint32>(alu_in1) << shamt); break;
            case ALUOps::SRL:    result_int = static_cast<int32>(static_cast<uint32>(alu_in1) >> shamt); break;
            case ALUOps::SRA:    result_int = alu_in1 >> shamt; break;  // Arithmetic shift right
            case ALUOps::PASSB:  result_int = alu_in2; break;
            case ALUOps::PASSPC: result_int = static_cast<int32>(id_ex_reg.pc) + alu_in2; break;
            case ALUOps::MUL:
                result_int = static_cast<int32>(
                    (static_cast<int64>(alu_in1) * static_cast<int64>(alu_in2)) & 0xFFFFFFFFLL);
                break;
            case ALUOps::MULH:
                result_int = static_cast<int32>(
                    (static_cast<int64>(alu_in1) * static_cast<int64>(alu_in2)) >> 32);
                break;
            case ALUOps::MULHSU:
                result_int = static_cast<int32>(
                    (static_cast<int64>(alu_in1) * static_cast<int64>(static_cast<uint32>(alu_in2))) >> 32);
                break;
            case ALUOps::MULHU:
                result_int = static_cast<int32>(
                    (static_cast<uint64>(static_cast<uint32>(alu_in1)) *
                     static_cast<uint64>(static_cast<uint32>(alu_in2))) >> 32);
                break;
            case ALUOps::DIV:
                if (alu_in2 == 0) result_int = -1;
                else if (alu_in1 == std::numeric_limits<int32>::min() && alu_in2 == -1) result_int = alu_in1;
                else result_int = alu_in1 / alu_in2;
                break;
            case ALUOps::DIVU:
                // RV32M spec: unsigned divide by zero returns 2^32 - 1 (0xFFFFFFFF)
                if (alu_in2 == 0) result_int = static_cast<int32>(0xFFFFFFFFU);
                else result_int = static_cast<int32>(static_cast<uint32>(alu_in1) / static_cast<uint32>(alu_in2));
                break;
            case ALUOps::REM:
                if (alu_in2 == 0) result_int = alu_in1;
                else if (alu_in1 == std::numeric_limits<int32>::min() && alu_in2 == -1) result_int = 0;
                else result_int = alu_in1 % alu_in2;
                break;
            case ALUOps::REMU:
                if (alu_in2 == 0) result_int = alu_in1;
                else result_int = static_cast<int32>(static_cast<uint32>(alu_in1) % static_cast<uint32>(alu_in2));
                break;
            default:
                std::cerr << "Error [EXECUTE]: Unhandled ALU operation ("
                          << static_cast<int>(ctrl.ALUOperation) << ").\n";
                result_int = 0;
                break;
        }
        ex_mem_write_reg.alu_result = result_int;
    }

    // Branch / Jump resolution (always-not-taken policy; taken targets flush IF/ID and ID/EX)
    ex_mem_write_reg.branch_taken = false;
    uint32 calculated_target_pc = 0;
    bool perform_jump_or_branch = false;

    if (ctrl.Branch) {
        bool condition_met = false;
        const uint32 current_funct3 = get_funct3(id_ex_reg.raw_instruction);
        switch (current_funct3) {
            case 0x0: condition_met = (forward_val1_int == forward_val2_int); break;
            case 0x1: condition_met = (forward_val1_int != forward_val2_int); break;
            case 0x4: condition_met = (forward_val1_int < forward_val2_int); break;
            case 0x5: condition_met = (forward_val1_int >= forward_val2_int); break;
            case 0x6: condition_met = (static_cast<uint32>(forward_val1_int) < static_cast<uint32>(forward_val2_int)); break;
            case 0x7: condition_met = (static_cast<uint32>(forward_val1_int) >= static_cast<uint32>(forward_val2_int)); break;
            default: break;
        }
        branch_count++;
        if (condition_met) {
            calculated_target_pc = id_ex_reg.pc + static_cast<uint32>(id_ex_reg.immediate);
            perform_jump_or_branch = true;
            branch_taken++;
        }
    } else if (ctrl.Jump) {
        perform_jump_or_branch = true;
        branch_count++;
        branch_taken++;
        if (get_opcode(id_ex_reg.raw_instruction) == 0x6F) {
            calculated_target_pc = id_ex_reg.pc + static_cast<uint32>(id_ex_reg.immediate);
        } else {
            calculated_target_pc = static_cast<uint32>(forward_val1_int + id_ex_reg.immediate) & ~1U;
        }
        ex_mem_write_reg.alu_result = static_cast<int32>(id_ex_reg.pc + 4);
    }

    if (perform_jump_or_branch) {
        ex_mem_write_reg.branch_taken = true;
        ex_mem_write_reg.pc_branch_target = calculated_target_pc;
    }

    ex_mem_write_reg.store_data_int = forward_val2_int;
    ex_mem_write_reg.store_data_fp = forward_val2_fp;
}

void Processor::memory_access() {
    if (halted) {
        mem_wb_write_reg = {};
        mem_wb_write_reg.raw_instruction = NOP_INSTRUCTION;
        mem_wb_write_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);
        return;
    }

    mem_wb_write_reg = {};
    mem_wb_write_reg.control = ex_mem_reg.control;
    mem_wb_write_reg.rd = ex_mem_reg.rd;
    mem_wb_write_reg.alu_result = ex_mem_reg.alu_result;
    mem_wb_write_reg.fp_alu_result = ex_mem_reg.fp_alu_result;
    mem_wb_write_reg.raw_instruction = ex_mem_reg.raw_instruction;
    mem_wb_write_reg.disasm_instr = ex_mem_reg.disasm_instr;

    ControlSignals& ctrl = ex_mem_reg.control;
    if (ex_mem_reg.branch_taken) {
        pc_next_update = ex_mem_reg.pc_branch_target;
        has_pc_next_update = true;
        control_hazard_count++;
    }

    const uint32 address = static_cast<uint32>(ex_mem_reg.alu_result);
    constexpr uint32 access_size = 4;

    if (ctrl.MemRead || ctrl.MemWrite || ctrl.fpMemRead || ctrl.fpMemWrite) {
        bool memory_access_error = false;
        if (address % access_size != 0) {
            std::cerr << "Error [MEM]: Misaligned memory access Addr=0x" << std::hex << address
                      << " Size=" << std::dec << access_size << " PC=0x" << std::hex << ex_mem_reg.pc
                      << std::dec << ". Halting.\n";
            memory_access_error = true;
        } else if (address > MEMORY_SIZE - access_size) {
            std::cerr << "Error [MEM]: Out-of-bounds memory access Addr=0x" << std::hex << address
                      << " Size=" << std::dec << access_size << " MemSize=" << MEMORY_SIZE
                      << " PC=0x" << std::hex << ex_mem_reg.pc << std::dec << ". Halting.\n";
            memory_access_error = true;
        }
        if (memory_access_error) {
            halted = true;
            mem_wb_write_reg = {};
            mem_wb_write_reg.raw_instruction = NOP_INSTRUCTION;
            mem_wb_write_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);
            return;
        }
    }

    try {
        if (ctrl.MemRead) {
            mem_wb_write_reg.mem_read_data_int = static_cast<int32>(read_word(address));
        } else if (ctrl.fpMemRead) {
            mem_wb_write_reg.mem_read_data_fp = bits_to_float(read_word(address));
        }

        if (ctrl.MemWrite) {
            write_word(address, static_cast<uint32>(ex_mem_reg.store_data_int));
        } else if (ctrl.fpMemWrite) {
            write_word(address, float_to_bits(ex_mem_reg.store_data_fp));
        }
    } catch (const std::out_of_range&) {
        std::cerr << "Fatal Error [MEM]: Out-of-range access at address 0x"
                  << std::hex << address << std::dec << ". Halting.\n";
        halted = true;
        mem_wb_write_reg = {};
        mem_wb_write_reg.raw_instruction = NOP_INSTRUCTION;
        mem_wb_write_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);
    }
}

void Processor::writeback() {
    if (halted) return;

    ControlSignals& ctrl = mem_wb_reg.control;
    const uint32 rd_idx = mem_wb_reg.rd;

    if (ctrl.RegWrite && rd_idx != 0) {
        const int32 write_value =
            ctrl.MemToReg ? mem_wb_reg.mem_read_data_int : mem_wb_reg.alu_result;
        regs[rd_idx] = write_value;
    } else if (ctrl.fpRegWrite) {
        // RV32F allows writing to f0 (ft0); only integer x0 is hardwired to zero.
        const float write_value_fp =
            ctrl.fpMemToReg ? mem_wb_reg.mem_read_data_fp : mem_wb_reg.fp_alu_result;
        fregs[rd_idx] = write_value_fp;
    }

    regs[0] = 0;

    if (mem_wb_reg.raw_instruction == HALT_INSTRUCTION) {
        halted = true;
    }
}

void Processor::detect_hazards() {
    stall_if = false;
    flush_ifid = false;
    flush_idex = false;
    flush_exmem = false;

    // A taken branch/jump resolved in EX/MEM invalidates the three younger instructions
    // currently in EX (id_ex_reg), ID (if_id_reg), and IF.
    if (ex_mem_reg.branch_taken) {
        flush_ifid = true;
        flush_idex = true;
        flush_exmem = true;
        return;
    }

    const bool load_in_idex = (id_ex_reg.control.MemRead || id_ex_reg.control.fpMemRead);
    const uint32 load_dest_reg = id_ex_reg.rd;

    // Only integer loads targeting x0 are hazard-free; flw targeting f0 MUST stall.
    const bool valid_load_dest =
        (id_ex_reg.control.writesIntRd && load_dest_reg != 0) ||
        id_ex_reg.control.writesFpFd;

    if (load_in_idex && valid_load_dest) {
        const uint32 instr_in_decode = if_id_reg.instruction;
        const uint32 decode_rs1 = get_rs1(instr_in_decode);
        const uint32 decode_rs2 = get_rs2(instr_in_decode);
        const uint32 decode_rs3 = get_rs3(instr_in_decode);
        const uint32 decode_opcode = get_opcode(instr_in_decode);
        const uint32 decode_funct7 = get_funct7(instr_in_decode);

        // Determine register-file operand requirements accurately for RV32I/M/F
        const bool d_needs_irs1 =
            (decode_opcode == 0x63 || decode_opcode == 0x03 || decode_opcode == 0x23 ||
             decode_opcode == 0x13 || decode_opcode == 0x33 || decode_opcode == 0x67 ||
             decode_opcode == 0x07 || decode_opcode == 0x27);
        const bool d_needs_irs2 =
            (decode_opcode == 0x63 || decode_opcode == 0x23 || decode_opcode == 0x33);

        const bool decode_int_to_fp =
            (decode_opcode == 0x53) && (decode_funct7 == 0b1101000 || decode_funct7 == 0b1111000);
        const bool decode_fp_unary_rs1 =
            (decode_opcode == 0x53) &&
            (decode_funct7 == 0b0101100 || decode_funct7 == 0b1100000 || decode_funct7 == 0b1110000);

        const bool d_needs_fprs1 =
            (decode_opcode == 0x43 || decode_opcode == 0x47 || decode_opcode == 0x4B ||
             decode_opcode == 0x4F || (decode_opcode == 0x53 && !decode_int_to_fp));
        const bool d_needs_fprs2 =
            (decode_opcode == 0x27 || decode_opcode == 0x43 || decode_opcode == 0x47 ||
             decode_opcode == 0x4B || decode_opcode == 0x4F ||
             (decode_opcode == 0x53 && !decode_int_to_fp && !decode_fp_unary_rs1));
        const bool d_needs_fprs3 =
            (decode_opcode == 0x43 || decode_opcode == 0x47 || decode_opcode == 0x4B ||
             decode_opcode == 0x4F);

        bool dependency = false;
        if (id_ex_reg.control.writesIntRd) {
            if (d_needs_irs1 && load_dest_reg == decode_rs1) dependency = true;
            if (d_needs_irs2 && load_dest_reg == decode_rs2) dependency = true;
            if (decode_int_to_fp && load_dest_reg == decode_rs1) dependency = true;
        } else if (id_ex_reg.control.writesFpFd) {
            if (d_needs_fprs1 && load_dest_reg == decode_rs1) dependency = true;
            if (d_needs_fprs2 && load_dest_reg == decode_rs2) dependency = true;
            if (d_needs_fprs3 && load_dest_reg == decode_rs3) dependency = true;
        }

        if (dependency) {
            stall_if = true;
            flush_idex = true;
            load_stall_count++;
        }
    }
}

void Processor::tick() {
    if (halted) return;

    // Evaluate all five stages against the current cycle's pipeline registers.
    writeback();
    memory_access();
    execute();
    decode();
    fetch();

    detect_hazards();

    // Commit next-cycle pipeline registers.
    mem_wb_reg = mem_wb_write_reg;
    if (flush_exmem) {
        ex_mem_reg = {};
        ex_mem_reg.raw_instruction = NOP_INSTRUCTION;
        ex_mem_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);
    } else {
        ex_mem_reg = ex_mem_write_reg;
    }

    if (flush_idex) {
        id_ex_reg = {};
        id_ex_reg.raw_instruction = NOP_INSTRUCTION;
        id_ex_reg.disasm_instr = disassemble(NOP_INSTRUCTION, 0);
    } else {
        id_ex_reg = id_ex_write_reg;
    }

    if (flush_ifid) {
        if_id_reg = {};
        if_id_reg.instruction = NOP_INSTRUCTION;
    } else if (!stall_if) {
        if_id_reg = if_id_write_reg;
    }

    if (has_pc_next_update) {
        pc = pc_next_update;
        pc_next_update = 0;
        has_pc_next_update = false;
    } else if (!stall_if) {
        pc += 4;
    }

    cycle_count++;
}

bool Processor::step() {
    if (halted) return false;
    tick();
    return !halted;
}

void Processor::run_until_halt(uint64_t max_cycles, bool verbose) {
    if (verbose) {
        std::cout << "Starting simulation (Max cycles: " << max_cycles << ")...\n";
    }
    while (!halted) {
        if (cycle_count >= max_cycles) {
            if (verbose) {
                std::cout << "\nReached max cycle limit (" << max_cycles << "). Stopping simulation.\n";
                print_pipeline_state();
            }
            halted = true;
            break;
        }
        if (verbose) {
            print_pipeline_state();
        }
        if (!step()) {
            if (verbose) {
                std::cout << "\nProcessor Halted by instruction.\n";
            }
            break;
        }
    }
    if (verbose) {
        std::cout << "\nSimulation finished or halted after " << cycle_count << " cycles.\n";
        print_performance_counters();
    }
}

void Processor::print_pipeline_state() const {
    std::cout << "Cycle: " << std::dec << cycle_count << "\n";
    std::cout << "PC: 0x" << std::hex << pc << std::dec;
    if (has_pc_next_update) {
        std::cout << " (Pending Target: 0x" << std::hex << pc_next_update << std::dec << ")";
    }
    std::cout << "\n";

    std::cout << "IF/ID : PC=0x" << std::hex << if_id_reg.pc << std::dec
              << " | Instr=" << disassemble(if_id_reg.instruction, if_id_reg.pc) << "\n";

    std::cout << "ID/EX : " << std::left << std::setw(18) << id_ex_reg.disasm_instr
              << " | rs1(" << std::setw(2) << id_ex_reg.rs1 << ")=" << std::setw(4) << id_ex_reg.read_data1
              << " | rs2(" << std::setw(2) << id_ex_reg.rs2 << ")=" << std::setw(4) << id_ex_reg.read_data2
              << " | rd(" << std::setw(2) << id_ex_reg.rd << ")"
              << " | imm=" << id_ex_reg.immediate;
    if (id_ex_reg.control.isFP) {
        std::cout << " | fs1=" << std::fixed << std::setprecision(3) << id_ex_reg.read_data_fp1
                  << " | fs2=" << std::fixed << std::setprecision(3) << id_ex_reg.read_data_fp2;
        if (id_ex_reg.control.usesFS3) {
            std::cout << " | fs3=" << id_ex_reg.read_data_fp3;
        }
    }
    std::cout << "\n";

    std::cout << "EX/MEM: " << std::left << std::setw(18) << ex_mem_reg.disasm_instr
              << " | ALURes=0x" << std::hex << ex_mem_reg.alu_result << std::dec
              << "(" << std::setw(4) << ex_mem_reg.alu_result << ")";
    if (ex_mem_reg.control.isFP && !ex_mem_reg.control.fpResultIsInt) {
        std::cout << " | FPRes=" << std::fixed << std::setprecision(3) << ex_mem_reg.fp_alu_result;
    }
    std::cout << " | StoreInt=" << std::setw(4) << ex_mem_reg.store_data_int;
    if (ex_mem_reg.control.fpMemWrite) {
        std::cout << " | StoreFP=" << std::fixed << std::setprecision(3) << ex_mem_reg.store_data_fp;
    }
    std::cout << " | rd(" << std::setw(2) << ex_mem_reg.rd << ")";
    if (ex_mem_reg.branch_taken) {
        std::cout << " | Branch=Taken (Target=0x" << std::hex << ex_mem_reg.pc_branch_target << std::dec << ")";
    }
    std::cout << "\n";

    std::cout << "MEM/WB: " << std::left << std::setw(18) << mem_wb_reg.disasm_instr
              << " | ALURes=0x" << std::hex << mem_wb_reg.alu_result << std::dec
              << "(" << std::setw(4) << mem_wb_reg.alu_result << ")";
    if (mem_wb_reg.control.isFP && !mem_wb_reg.control.fpResultIsInt) {
        std::cout << " | FPRes=" << std::fixed << std::setprecision(3) << mem_wb_reg.fp_alu_result;
    }
    std::cout << " | MemInt=" << std::setw(4) << mem_wb_reg.mem_read_data_int;
    if (mem_wb_reg.control.fpMemRead) {
        std::cout << " | MemFP=" << std::fixed << std::setprecision(3) << mem_wb_reg.mem_read_data_fp;
    }
    std::cout << " | rd(" << std::setw(2) << mem_wb_reg.rd << ")\n";

    std::cout << "Ctrl ->: ";
    bool any_signal = false;
    if (stall_if) { std::cout << "STALL-IF "; any_signal = true; }
    if (flush_ifid) { std::cout << "FLUSH-IFID "; any_signal = true; }
    if (flush_idex) { std::cout << "FLUSH-IDEX "; any_signal = true; }
    if (flush_exmem) { std::cout << "FLUSH-EXMEM "; any_signal = true; }
    if (!any_signal) { std::cout << "None"; }
    std::cout << "\n--------------------------------------------------------------------------------\n";
}

void Processor::dump_memory(uint32 start_addr, uint32 words_to_dump) const {
    if (start_addr >= MEMORY_SIZE) {
        std::cout << "Start address out of bounds.\n";
        return;
    }
    uint32 end_addr = start_addr + words_to_dump * 4;
    if (end_addr > MEMORY_SIZE || end_addr < start_addr) {
        end_addr = MEMORY_SIZE;
    }
    std::cout << "--- Data Memory Dump (Addr: 0x" << std::hex << start_addr
              << " - 0x" << (end_addr - 4) << std::dec << ") ---\n";
    for (uint32 addr = start_addr; addr < end_addr; addr += 4) {
        if (addr > MEMORY_SIZE - 4) break;
        const uint32 value = read_word(addr);
        std::cout << "0x" << std::hex << std::setw(8) << std::setfill('0') << addr
                  << ": 0x" << std::setw(8) << std::setfill('0') << value
                  << std::dec << std::setfill(' ') << " (" << static_cast<int32>(value) << ")\n";
    }
    std::cout << "--- End Memory Dump ---\n";
}

void Processor::dump_registers() const {
    std::cout << "--- Integer Register Dump ---\n";
    std::cout << std::setfill(' ');
    for (int i = 0; i < 32; ++i) {
        std::cout << std::left << std::setw(3) << REG_NAMES[i]
                  << " (x" << std::setw(2) << i << "): "
                  << std::right << std::setw(11) << regs[i]
                  << " (0x" << std::hex << std::setw(8) << std::setfill('0') << regs[i]
                  << std::dec << std::setfill(' ') << ")";
        if ((i + 1) % 4 == 0) std::cout << "\n";
        else std::cout << " | ";
    }
    std::cout << "--- End Register Dump ---\n";
}

void Processor::dump_fregisters() const {
    std::cout << "--- FP Register Dump ---\n";
    std::cout << std::setfill(' ');
    for (int i = 0; i < 32; ++i) {
        std::cout << std::left << std::setw(4) << FREG_NAMES[i]
                  << " (f" << std::setw(2) << i << "): "
                  << std::right << std::fixed << std::setprecision(6) << std::setw(14) << fregs[i]
                  << " (0x" << std::hex << std::setw(8) << std::setfill('0') << float_to_bits(fregs[i])
                  << std::dec << std::setfill(' ') << ")";
        if ((i + 1) % 2 == 0) std::cout << "\n";
        else std::cout << " | ";
    }
    std::cout << "--- End FP Register Dump ---\n";
}

void Processor::print_performance_counters() const {
    std::cout << "--- Performance Counters ---\n";
    std::cout << "Total Cycles Executed:    " << cycle_count << "\n";
    std::cout << "Total Branches & Jumps:   " << branch_count << "\n";
    std::cout << "Branches/Jumps Taken:     " << branch_taken << "\n";
    std::cout << "Load-Use Hazard Stalls:   " << load_stall_count << "\n";
    std::cout << "Control Hazard Flushes:   " << control_hazard_count << "\n";
    if (branch_count > 0) {
        const double rate = static_cast<double>(control_hazard_count) / static_cast<double>(branch_count) * 100.0;
        std::cout << "Branch Misprediction Rate: " << std::fixed << std::setprecision(2) << rate
                  << "% (flush-on-taken)\n";
    } else {
        std::cout << "Branch Misprediction Rate: N/A\n";
    }
    std::cout << "--- End Performance Counters ---\n";
}

bool Processor::is_halted() const { return halted; }
uint64_t Processor::get_cycle_count() const { return cycle_count; }
size_t Processor::get_memory_size() const { return data_memory.size(); }
size_t Processor::get_instruction_memory_size() const { return instruction_memory.size(); }
