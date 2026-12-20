# RISC-V 5-Stage Pipelined Processor Simulator (`RV32IMF`)

[![CI](https://github.com/hitmanguy/RISCV-implementation-in-C-with-F-and-Q-extensions/actions/workflows/ci.yml/badge.svg)](https://github.com/hitmanguy/RISCV-implementation-in-C-with-F-and-Q-extensions/actions/workflows/ci.yml)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-blue.svg)](https://en.cppreference.com/w/cpp/17)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

A cycle-accurate 5-stage pipelined RISC-V processor simulator written in C++17. Models `IF`, `ID`, `EX`, `MEM`, and `WB` with explicit inter-stage pipeline registers, priority-ordered data forwarding (`EX/MEM` over `MEM/WB`), load-use stall insertion, flush-on-taken branch/jump handling, disassembly, cycle-by-cycle tracing, and architectural state dumps.

---

## Pipeline Architecture

```mermaid
flowchart LR
    IF["IF<br/>Instruction Fetch"] --> IFID[("IF/ID")]
    IFID --> ID["ID<br/>Decode & Reg Read<br/>(x0–x31, f0–f31)"]
    ID --> IDEX[("ID/EX")]
    IDEX --> EX["EX<br/>ALU / M-Unit / FPU<br/>Branch & Jump Resolve"]
    EX --> EXMEM[("EX/MEM")]
    EXMEM --> MEM["MEM<br/>64 KiB Data Memory<br/>LW / SW / FLW / FSW"]
    MEM --> MEMWB[("MEM/WB")]
    MEMWB --> WB["WB<br/>Writeback<br/>(x0=0, f0 writable)"]

    EXMEM -. "Forward (Priority 1)" .-> EX
    MEMWB -. "Forward (Priority 2)" .-> EX
    HZ["Hazard & Flush Unit<br/>• Load-use stall (IF + bubble ID/EX)<br/>• Taken branch/jump flush<br/>(IF/ID, ID/EX, EX/MEM)"]
    IDEX -.-> HZ
    IFID -.-> HZ
    EXMEM -.-> HZ
    HZ -. "STALL-IF" .-> IF
    HZ -. "FLUSH" .-> IFID
    HZ -. "FLUSH" .-> IDEX
    HZ -. "FLUSH" .-> EXMEM
```

**Microarchitecture highlights:**
- **Forwarding priority:** `MEM/WB` forwarding is evaluated first and overridden by `EX/MEM` forwarding so back-to-back RAW hazards always consume the freshest result (bypassing loads in `EX/MEM`).
- **Load-use hazard stalling:** Detects dependencies from both `lw` and `flw` (including `flw f0, ...`), stalls `IF/ID` & `PC` for one cycle, and inserts a NOP bubble into `ID/EX`.
- **Control hazards:** Static always-not-taken policy; taken branches, `jal`, and `jalr` resolve in `EX`, update `PC` on `MEM`, and flush all three younger pipeline slots (`IF/ID`, `ID/EX`, `EX/MEM`).
- **Separate register-file rules:** Integer `x0` is hardwired to `0`; floating-point `f0` (`ft0`) is writable, forwardable, and stall-checked per the RV32F spec.

---

## ISA Support Matrix

| Extension | Status | Implemented Instructions |
| :--- | :--- | :--- |
| **RV32I** | Implemented & tested | `lui`, `auipc`, `jal`, `jalr`, `beq`/`bne`/`blt`/`bge`/`bltu`/`bgeu`, `lw`, `sw`, `addi`/`slti`/`sltiu`/`xori`/`ori`/`andi`/`slli`/`srli`/`srai`, `add`/`sub`/`sll`/`slt`/`sltu`/`xor`/`srl`/`sra`/`or`/`and` |
| **RV32M** | Implemented & tested | `mul`, `mulh`, `mulhsu`, `mulhu`, `div`, `divu`, `rem`, `remu` (including spec-compliant divide-by-zero and `INT32_MIN / -1` overflow behavior) |
| **RV32F** | Implemented & tested | `flw`, `fsw`, `fmadd.s`, `fmsub.s`, `fnmsub.s`, `fnmadd.s`, `fadd.s`, `fsub.s`, `fmul.s`, `fdiv.s`, `fsqrt.s`, `fsgnj.s`/`fsgnjn.s`/`fsgnjx.s`, `fmin.s`/`fmax.s`, `fcvt.w.s`/`fcvt.wu.s`, `fcvt.s.w`/`fcvt.s.wu`, `fmv.x.w`, `fmv.w.x`, `fclass.s`, `fle.s`/`flt.s`/`feq.s` |
| **RV32Q** | Scaffold only | `float128` typedef placeholder in [`include/riscv_constants.h`](include/riscv_constants.h); quad-precision execution is not yet implemented |

> Note: Memory accesses model aligned 32-bit words (`lw`/`sw`/`flw`/`fsw`). Unaligned or out-of-bounds accesses halt cleanly with diagnostics.

---

## Build & Run

### Option 1: CMake (recommended)

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

### Option 2: Direct `g++`

```bash
# Build simulator
g++ -std=c++17 -Wall -Wextra -Werror -Iinclude \
    src/processor.cpp src/riscv_utils.cpp src/main.cpp -o simulator

# Build and run unit tests
g++ -std=c++17 -Wall -Wextra -Werror -Iinclude \
    src/processor.cpp src/riscv_utils.cpp tests/test_simulator.cpp -o test_simulator
./test_simulator
```

### CLI Options

```text
Usage: ./simulator [options]
  --program <file.hex>   Load 32-bit hex instructions (default: built-in RV32I demo)
  --max-cycles <N>       Maximum simulation cycles before stopping (default: 200)
  --dump-mem <words>     Number of 32-bit words to dump from 0x0 (default: 16)
  --quiet                Suppress per-cycle pipeline trace output
  --help                 Show help message
```

Run the bundled programs:

```bash
./simulator                                          # Built-in RV32I trace demo
./simulator --program programs/demo_rv32i.hex --quiet
./simulator --program programs/demo_rv32mf.hex --quiet
```

---

## Verified Output

### Built-in RV32I Demo (`./simulator --quiet --dump-mem 4`)

```text
--- Performance Counters ---
Total Cycles Executed:    63
Total Branches & Jumps:   5
Branches/Jumps Taken:     2
Load-Use Hazard Stalls:   1
Control Hazard Flushes:   2
Branch Misprediction Rate: 40.00% (flush-on-taken)
--- End Performance Counters ---
```

Key final state: `ra = 100`, `gp = 6`, `tp = 9`, `t5 = -5`, `t6 = 8`, `a6 = 15`, `a7 = 240`, `s11 = 0x12345000`, `mem[0x00] = 16`, `mem[0x04] = 170`, `mem[0x08] = 187`.

### Sample Pipeline Trace Events (from `./simulator`)

```text
PC: 0x1c
IF/ID : PC=0x18 | Instr=addi     t0, t0, 1
ID/EX : nop                | rs1(0 )=0    | rs2(0 )=0    | rd(0 ) | imm=0
EX/MEM: lw       t0, 0(x0) | ALURes=0x0(0   ) | StoreInt=0    | rd(5 )
MEM/WB: add      tp, gp, tp | ALURes=0x9(9   ) | MemInt=0    | rd(4 )
Ctrl ->: STALL-IF FLUSH-IDEX

PC: 0x68
IF/ID : PC=0x0 | Instr=nop
ID/EX : nop                | rs1(0 )=0    | rs2(0 )=0    | rd(0 ) | imm=0
EX/MEM: nop                | ALURes=0x0(0   ) | StoreInt=0    | rd(0 )
MEM/WB: jal      ra, 0x68  | ALURes=0x64(100 ) | MemInt=0    | rd(1 )
Ctrl ->: FLUSH-IFID FLUSH-IDEX FLUSH-EXMEM
```

### RV32MF Hex Demo (`./simulator --program programs/demo_rv32mf.hex --quiet --dump-mem 4`)

```text
--- Performance Counters ---
Total Cycles Executed:    27
Total Branches & Jumps:   0
Branches/Jumps Taken:     0
Load-Use Hazard Stalls:   1
Control Hazard Flushes:   0
Branch Misprediction Rate: N/A
--- End Performance Counters ---
```

Key final state: `x3 = 42` (`mul`), `x4 = 7` (`div`), `x5 = 0xFFFFFFFF` (`divu` by zero), `x8 = 1` (`flt.s -7 < 7`), `x9 = 1` (`feq.s 7 == 7`), `f0 = 48.0` (`flw`), `f1 = -7.0` (`fcvt.s.w`), `f5 = 48.0` (`fmadd.s`), `f7 = 4.0` (`fsqrt.s`), `f8 = 52.0` (after `flw f0` load-use stall), `mem[0x00] = 0x42400000` (`48.0f`).

---

## Automated Tests

`tests/test_simulator.cpp` runs **46 assertions** across 6 test groups (zero external dependencies):
- RV32I ALU, shifts, `lui`, `auipc`, `lw`/`sw`, and `x0` immutability
- Forwarding priority (`EX/MEM` overriding `MEM/WB` on back-to-back writes)
- Load-use stall insertion and stall counter accuracy
- Branch taken/not-taken, `jal`, `jalr`, 3-stage control-hazard flush verification, and flush counters
- RV32M multiplication, division, remainder, overflow, and divide-by-zero spec semantics
- RV32F conversions (signed/unsigned), `fadd.s`, `fmul.s`, `fmadd.s`, `fsqrt.s`, `fle.s`/`flt.s`/`feq.s`, `fsw`/`flw`, and writable `f0` forwarding/stalling

---

## Repository Layout

```text
include/
  riscv_constants.h     Type aliases, memory sizes, NOP/halt constants
  riscv_utils.h         Bit-field extraction, sign-extension, disassembly API
  pipeline_defs.h       ControlSignals and IF/ID, ID/EX, EX/MEM, MEM/WB latches
  processor.h           Processor class interface and performance counters
src/
  riscv_utils.cpp       Instruction decoders, register names, disassembler
  processor.cpp         5-stage pipeline implementation, forwarding, hazard unit
  main.cpp              CLI driver and hex program loader
programs/
  demo_rv32i.hex        Commented RV32I pipeline demo program
  demo_rv32mf.hex       Commented RV32M + RV32F demo program
tests/
  test_simulator.cpp    Standalone unit test suite (46 assertions)
CMakeLists.txt          CMake build and CTest configuration
.github/workflows/
  ci.yml                GitHub Actions build, CTest, and demo smoke checks
```

---

## License

Released under the [MIT License](LICENSE). Copyright (c) 2026 Sahil Chauhan.
