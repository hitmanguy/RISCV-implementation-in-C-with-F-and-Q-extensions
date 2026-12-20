#include "processor.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::vector<uint32> builtin_demo_program() {
    return {
        // Basic arithmetic and register dependencies
        0x00500093,  // addi ra, x0, 5
        0x00100113,  // addi sp, x0, 1
        0x002081B3,  // add  gp, ra, sp
        0x00300213,  // addi tp, x0, 3
        0x00418233,  // add  tp, gp, tp

        // Load-use hazard test
        0x00002283,  // lw   t0, 0(x0)
        0x00128293,  // addi t0, t0, 1

        // Store after load
        0x0050A023,  // sw   t0, 0(x0)

        // Back-to-back forwarding dependency chain
        0x00100293,  // addi t0, x0, 1
        0x00128313,  // addi t1, t0, 1
        0x00130393,  // addi t2, t1, 1
        0x00138413,  // addi s0, t2, 1

        // Branch not taken
        0x00200293,  // addi t0, x0, 2
        0x00300313,  // addi t1, x0, 3
        0x00628463,  // beq  t0, t1, +8
        0x00100393,  // addi t2, x0, 1

        // Branch taken (control hazard)
        0x00400413,  // addi s0, x0, 4
        0x00800493,  // addi s1, x0, 8
        0x00940463,  // beq  s0, s1, +8 (not taken)
        0x00100513,  // addi a0, x0, 1
        0x00400513,  // addi a0, x0, 4
        0x00800593,  // addi a1, x0, 8
        0x00B50463,  // beq  a0, a1, +8 (not taken)
        0x00900613,  // addi a2, x0, 9

        // JAL test (control hazard)
        0x008000EF,  // jal  ra, +8
        0xFF000693,  // addi a3, x0, -16 (flushed)
        0x00F00713,  // addi a4, x0, 15 (target)

        // JALR test (control hazard)
        0x00000793,  // addi a5, x0, 0
        0x07C78067,  // jalr x0, a5, 0x7C
        0xFF000813,  // addi a6, x0, -16 (flushed)
        0xFF000893,  // addi a7, x0, -16 (flushed)
        0x01000893,  // addi a7, x0, 16 (target)

        // ADD / SUB
        0x00300F13,  // addi t5, x0, 3
        0x00500F93,  // addi t6, x0, 5
        0x01FF0FB3,  // add  t6, t5, t6
        0x41FF0F33,  // sub  t5, t5, t6

        // AND / OR / XOR
        0x0FF00813,  // addi a6, x0, 0xFF
        0x0F000893,  // addi a7, x0, 0xF0
        0x0108F8B3,  // and  a7, a7, a6
        0x0108E833,  // or   a6, a7, a6
        0x01184833,  // xor  a6, a6, a7

        // Shifts
        0x00400513,  // addi a0, x0, 4
        0x00151513,  // slli a0, a0, 1
        0x00255513,  // srli a0, a0, 2
        0x40155513,  // srai a0, a0, 1

        // SLT / SLTU
        0xFFF00A93,  // addi s5, x0, -1
        0x00100B13,  // addi s6, x0, 1
        0x016AAB33,  // slt  s6, s5, s6
        0x016ABB33,  // sltu s6, s5, s6

        // Store and load back
        0x01000C13,  // addi s8, x0, 16
        0x018A2023,  // sw   s8, 0(s4)
        0x000A2C83,  // lw   s9, 0(s4)

        // LUI / AUIPC
        0x12345DB7,  // lui   s11, 0x12345
        0x00001D17,  // auipc s10, 0x1

        // Halt
        HALT_INSTRUCTION,
    };
}

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        start++;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        end--;
    }
    return s.substr(start, end - start);
}

std::vector<uint32> load_hex_file(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) {
        throw std::runtime_error("Could not open program file: " + path);
    }

    std::vector<uint32> words;
    std::string line;
    size_t line_no = 0;
    while (std::getline(in, line)) {
        line_no++;
        // Strip '#' or '//' comments
        const size_t hash_pos = line.find('#');
        if (hash_pos != std::string::npos) line = line.substr(0, hash_pos);
        const size_t slash_pos = line.find("//");
        if (slash_pos != std::string::npos) line = line.substr(0, slash_pos);

        line = trim(line);
        if (line.empty()) continue;

        size_t consumed = 0;
        const unsigned long val = std::stoul(line, &consumed, 16);
        if (consumed != line.size() || val > 0xFFFFFFFFUL) {
            throw std::runtime_error("Invalid hex instruction at line " + std::to_string(line_no) + ": " + line);
        }
        words.push_back(static_cast<uint32>(val));
    }
    return words;
}

void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "Options:\n"
              << "  --program <file.hex>   Load 32-bit hex instructions from file (default: built-in RV32I demo)\n"
              << "  --max-cycles <N>       Maximum simulation cycles before stopping (default: 200)\n"
              << "  --dump-mem <words>     Number of 32-bit words to dump from 0x0 (default: 16)\n"
              << "  --quiet                Suppress per-cycle pipeline trace output\n"
              << "  --help                 Show this help message\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    std::string program_path;
    uint64_t max_cycles = 200;
    uint32 dump_words = 16;
    bool verbose = true;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--quiet" || arg == "-q") {
            verbose = false;
        } else if (arg == "--program" && i + 1 < argc) {
            program_path = argv[++i];
        } else if (arg == "--max-cycles" && i + 1 < argc) {
            max_cycles = std::strtoull(argv[++i], nullptr, 10);
        } else if (arg == "--dump-mem" && i + 1 < argc) {
            dump_words = static_cast<uint32>(std::strtoul(argv[++i], nullptr, 10));
        } else {
            std::cerr << "Unknown or incomplete argument: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    Processor processor;
    try {
        if (program_path.empty()) {
            processor.load_program(builtin_demo_program());
            // Seed initial words expected by the built-in RV32I demo program.
            processor.write_word(0x00, 10);
            processor.write_word(0x04, 0xAA);
            processor.write_word(0x08, 0xBB);
        } else {
            processor.load_program(load_hex_file(program_path));
        }
    } catch (const std::exception& ex) {
        std::cerr << "Error: " << ex.what() << "\n";
        return 1;
    }

    processor.run_until_halt(max_cycles, verbose);

    if (!verbose) {
        processor.print_performance_counters();
    }

    std::cout << "\n--- Final State ---\n";
    processor.dump_registers();
    processor.dump_fregisters();
    if (dump_words > 0) {
        processor.dump_memory(0, dump_words);
    }

    return 0;
}
