#include "board_jag_gpu.h"
#include <array>
#include <cstdio>
#include <string_view>

using boothush::board::JaguarGpu;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "TOM check failed at %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main() {
    JaguarGpu gpu;
    constexpr auto base = JaguarGpu::local_base, end = JaguarGpu::local_limit;
    std::array<uint16_t, 2048> ram{};
    unsigned fetches = 0, loads = 0, stores = 0;
    gpu.read16 = [&](uint32_t a) { ++fetches; return ram.at((a-base)/2); };
    gpu.read32 = [&](uint32_t a) {
        ++loads;
        return (uint32_t(ram.at((a-base)/2)) << 16) | ram.at((a-base)/2+1);
    };
    gpu.write32 = [&](uint32_t a, uint32_t data) {
        ++stores;
        ram.at((a-base)/2) = uint16_t(data >> 16);
        ram.at((a-base)/2+1) = uint16_t(data);
    };
    auto go = [&](uint32_t addr = JaguarGpu::local_base) {
        return gpu.write_control(16, 4, addr) && gpu.write_control(20, 4, 1);
    };

    uint32_t value = 0;
    gpu.reset();
    CHECK(!gpu.running && gpu.pc == base && gpu.step() == 64);
    CHECK(!gpu.instructions && !gpu.cycles && gpu.standby_cycles == 64 && !fetches);
    CHECK(!gpu.write_control(20, 4, 1)); // PC must be programmed
    CHECK(!gpu.write_control(18, 2, 0x3000)); // orphan lower half
    CHECK(!gpu.write_control(16, 4, base+1) && !gpu.write_control(16, 4, end));
    CHECK(!gpu.write_control(12, 4, 1) && !gpu.read_control(12, 4, value));
    CHECK(!gpu.read_control(16, 1, value) && !gpu.write_control(17, 2, 0));
    CHECK(!gpu.read_control(32, 4, value) && !gpu.write_control(18, 4, 0));
    CHECK(gpu.write_control(12, 2, 7) && gpu.write_control(14, 2, 7));
    CHECK(gpu.write_control(16, 2, 0x00f0) && gpu.write_control(18, 2, 0x3000));
    CHECK(gpu.read_control(16, 2, value) && value == 0xf0);
    CHECK(gpu.read_control(18, 2, value) && value == 0x3000);
    CHECK(!gpu.write_control(20, 4, 3));
    CHECK(gpu.write_control(20, 2, 0) && !gpu.running);
    CHECK(gpu.write_control(22, 2, 1) && gpu.running && gpu.starts == 1);
    CHECK(gpu.read_control(20, 4, value) && value == 0x2001);
    CHECK(!gpu.write_control(16, 4, base) && !gpu.write_control(20, 4, 0));

    // Literal BE instruction stream. Register 1 is an address, register 2
    // is data. The immediate is low word followed by high word.
    ram = {
        0x9801, 0x3ffc, 0x00f0,  // MOVEI #$f03ffc,r1
        0xa422,                  // LOAD (r1),r2
        0x8c63,                  // MOVEQ #3,r3
        0x4062,                  // MULT r3,r2
        0x8002,                  // SAT8 r2
        0xbc22,                  // STORE r2,(r1)
        0x9800, 0x2114, 0x00f0,  // MOVEI #G_CTRL,r0
        0x8c04,                  // MOVEQ #0,r4
        0xbc04,                  // STORE r4,(r0)
    };
    ram[2046] = 0x4321;
    ram[2047] = 100;
    CHECK(gpu.step() == 3 && gpu.pc == base+6 && gpu.r[1] == end-4);
    CHECK(gpu.step() == 3 && gpu.r[2] == 0x43210064 && loads == 1);
    CHECK(gpu.step() && gpu.step() && gpu.r[2] == 300);
    CHECK(gpu.step() && gpu.step() && ram[2046] == 0 && ram[2047] == 255 && stores == 1);
    CHECK(gpu.step() && gpu.step() && gpu.step() && !gpu.running);
    CHECK(gpu.halts == 1 && gpu.starts == 1 && gpu.instructions == 9 && gpu.cycles == 15);
    CHECK(gpu.read_control(22, 2, value) && value == 0x2000);
    CHECK(!gpu.write_control(20, 4, 1) && gpu.step() == 64 && gpu.instructions == 9);
    CHECK(go() && gpu.starts == 2 && gpu.r[2] == 255);

    // ALU carry, borrow, signed saturation, shift-32 and register order.
    auto issue = [&](unsigned op, unsigned a, unsigned b) {
        ram[(gpu.pc-base)/2] = uint16_t(op << 10 | a << 5 | b);
        return gpu.step();
    };
    auto flags = [&](uint32_t expected) {
        return gpu.read_control(0, 4, value) && value == expected;
    };
    gpu.r[1] = 0;
    CHECK(issue(6, 1, 1) && gpu.r[1] == 0xffffffffu && flags(6));
    CHECK(issue(0x20, 0, 1) && !gpu.r[1] && flags(3));
    CHECK(issue(2, 0, 1) && gpu.r[1] == 32 && flags(0));
    CHECK(issue(0x22, 1, 2) && issue(0, 2, 1) && gpu.r[1] == 64);
    CHECK(issue(0x18, 7, 1) && gpu.r[1] == 0x80000000u && flags(4));
    CHECK(issue(0x18, 0, 1) && !gpu.r[1] && flags(3));
    CHECK(issue(0x0c, 0, 2) && issue(0x19, 0, 2) && !gpu.r[2] && flags(3));
    CHECK(issue(0x23, 31, 3) && issue(0x19, 2, 3) && gpu.r[3] == 7);
    CHECK(issue(0x0a, 3, 1) && issue(0x09, 2, 1) && !gpu.r[1]);
    CHECK(issue(0x39, 0, 0) && flags(3));

    gpu.r[1] = base+2;
    CHECK(!issue(0x29, 1, 2) && gpu.faulted && loads == 1 && !gpu.step());
    CHECK(std::string_view(gpu.fault_reason) == "jag_gpu_bad_load");
    gpu.reset();
    CHECK(!gpu.faulted && !gpu.halts && !gpu.cycles && !gpu.standby_cycles && !gpu.r[3]);
    CHECK(go(end-4) && !issue(0x26, 0, 1) && gpu.faulted);
    CHECK(std::string_view(gpu.fault_reason) == "jag_gpu_short_immediate");
    gpu.reset();
    CHECK(go() && !issue(0x2f, 1, 2) && gpu.faulted && stores == 1);
    gpu.reset();
    CHECK(go() && !issue(0x15, 0, 0) && gpu.faulted && gpu.fault_opcode == 0x5400);
    CHECK(!gpu.instructions && gpu.instruction_pc == base && !gpu.running);
    return 0;
}
