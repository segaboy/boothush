#include "board_mips.h"
#include <cstdio>
#include <string_view>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "GTE check failed at %d\n", __LINE__); return 1; } } while (0)
int main() {
    boothush::board::CpuMips cpu;
    uint32_t opcode = 0;
    cpu.read32 = [&](uint32_t) { return opcode; };
    auto run = [&](uint32_t word) { opcode = word; return cpu.step(); };
    auto put = [&](unsigned rd, int value) {
        cpu.r[1] = uint32_t(value);
        return run(0x48810000u | rd << 11);
    };
    auto get = [&](unsigned rd) { return run(0x48020000u | rd << 11); };
    constexpr uint32_t gpf = 0x4b90003d;
    CHECK(!run(gpf) && std::string_view(cpu.fault_reason) == "unsupported_mips_opcode");
    cpu.reset(0, 0, true);
    cpu.gte_enabled = true;
    CHECK(!run(gpf) && !cpu.gte.commands);
    cpu.reset(0,0);
    CHECK(!cpu.gte_enabled);
    cpu.gte_enabled = true;
    CHECK(put(6, 0x35010203) && put(8, 2048));
    CHECK(put(9, 4096) && put(10, 2048) && put(11, 512));
    CHECK(run(gpf | (1u << 19)) == 5);
    auto &g = cpu.gte;
    CHECK(g.rgb[2] == 0x35104080 && !g.flag && g.ir[1] == 2048 && g.mac[1] == 1024);
    CHECK(g.commands == 1 && g.writes == 5 && cpu.cycles == 15 && g.cycles == 5);
    cpu.r[2] = 123;
    CHECK(get(22) && cpu.r[2] == 123);
    CHECK(run(0x24430001) && cpu.r[2] == 0x35104080 && cpu.r[3] == 124); // ADDIU in load delay
    CHECK(get(9) && run(0x24020007) && cpu.r[2] == 7); // same-destination conflict
    CHECK(put(8, -1) && put(9, 17) && put(10, -16) && put(11, 0));
    CHECK(run(gpf) && g.ir[1] == -17 && g.rgb[2] == 0x35000100);
    CHECK(g.flag == (1u << 21) && g.rgb[1] == 0x35104080);
    CHECK(get(9) && run(0) && cpu.r[2] == uint32_t(-17));
    CHECK(put(8, 32767) && put(9, -2) && put(10, 2) && put(11, -1));
    CHECK(run(gpf | 1024) && g.ir[1] == 0 && g.ir[2] == 32767 && g.ir[3] == 0);
    CHECK(g.mac[0] == -65534 && g.rgb[2] == 0x3500ff00 && g.rgb[0] == 0x35104080);
    CHECK(g.flag == 0x81f80000u);
    CHECK(run(0x4842f800) && run(0) && cpu.r[2] == g.flag); // CFC2 FLAG
    CHECK(put(8, 0) && run(0x4a00003d) && !g.flag && g.rgb[2] == 0x35000000);
    CHECK(g.commands == 4 && g.cycles == 20 && g.reads == 4);
    CHECK(!run(0x4a000001) && std::string_view(cpu.fault_reason) == "unsupported_mips_cop2");
    cpu.reset(0, 0);
    CHECK(!g.commands && !g.cycles && !g.reads && !g.writes && !g.rgb[2]);
    cpu.gte_enabled = true;
    CHECK(!get(0) && g.reads == 0);
    return 0;
}
