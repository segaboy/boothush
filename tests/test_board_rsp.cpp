#include "board_rsp.h"

#include <array>
#include <cstdio>
#include <cstring>

using boothush::board::CpuRsp;

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main() {
    CpuRsp sp;
    std::array<uint32_t, 1024> im{};
    std::array<uint8_t, 4096> dm{};
    unsigned fetches = 0;
    bool bad_address = false;
    sp.read32 = [&](uint32_t address) {
        ++fetches;
        if ((address & 3) || address >= 0x1000) bad_address = true;
        return im.at(address >> 2);
    };
    sp.read8 = [&](uint32_t address) { return dm.at(address - 0x1000); };
    sp.write8 = [&](uint32_t address, uint8_t v) { dm.at(address - 0x1000) = v; };
    sp.reset();
    sp.standby_cycles = 256;
    CHECK(sp.status() == 1 && sp.step() == 256 && sp.cycles == 256);
    CHECK(!sp.instructions && !fetches);

    // A custom packet program. LBU the command, cap at 7, post twice
    // its magnitude in the next byte. Resume at J 0 after BREAK.
    im = {
        0x90010f00, // LBU r1,0xf00(zero)
        0x2c220008, // SLTIU r2,r1,8
        0x14400002, // BNE r2,zero,scale
        0x24630001, // ADDIU r3,r3,1  count both branch outcomes
        0x24010007, // ADDIU r1,zero,7
        0x00010840, // scale: SLL r1,r1,1
        0xa0010f01, // SB r1,0xf01(zero)
        0x0000000d, // BREAK
        0x08000000, // J 0
        0x2400ffff, // ADDIU zero,zero,-1
    };
    sp.write_status(3);
    CHECK(sp.halted);
    for (unsigned i = 0; i < 256; ++i) {
        dm[0xf00] = uint8_t(i);
        sp.write_status(5);
        CHECK(sp.status() == 0);
        for (unsigned j = 0; !sp.halted && j < 10; ++j) CHECK(sp.step() == 1);
        CHECK(sp.status() == 3 && sp.pc == 32 && sp.instruction_pc == 28);
        CHECK(!sp.r[0] && sp.r[3] == i + 1);
        CHECK(dm[0xf01] == 2 * (i > 7 ? 7 : i));
    }
    CHECK(sp.instructions == 256 * 10 - 2 - 8 && sp.instructions == fetches);
    sp.write_status(1);
    CHECK(sp.status() == 2);
    CHECK(sp.step() && sp.in_delay_slot);
    sp.write_status(2);
    CHECK(sp.step() == 256 && sp.pc == 36 && sp.status() == 3);
    sp.write_status(4);
    CHECK(sp.status() == 1);
    sp.write_status(1);
    CHECK(sp.step() && sp.pc == 0);

    // High address bits are ignored independently on instruction and
    // scalar data paths. The word crosses 0xfff in big-endian order.
    sp.reset(0xffc);
    im = {
        0x34211234, // ORI r1,r1,0x1234
        0xac01fffe, // SW r1,-2(zero)
        0x8c020ffe, // LW r2,4094(zero)
        0x8403ffff, // LH r3,-1(zero)
        0x94040fff, // LHU r4,4095(zero)
        0x80050ffe, // LB r5,4094(zero)
        0x0000000d,
    };
    im.back() = 0x3c0180ab; // LUI r1,0x80ab
    sp.write_status(1);
    for (unsigned i = 0; i < 8; ++i) CHECK(sp.step() == 1);
    CHECK(sp.broke && sp.pc == 28 && !bad_address);
    CHECK(dm[4094] == 0x80 && dm[4095] == 0xab && dm[0] == 0x12 && dm[1] == 0x34);
    CHECK(sp.r[2] == 0x80ab1234 && sp.r[3] == 0xffffab12);
    CHECK(sp.r[4] == 0xab12 && sp.r[5] == 0xffffff80);

    // Unsupported operations fault before retirement. Reset clears faults.
    for (uint32_t op : {0x00000018u, 0x48000000u, 0x42000020u, 0x0000000cu}) {
        sp.reset();
        im[0] = op;
        sp.write_status(1);
        CHECK(!sp.step() && sp.faulted && sp.fault_opcode == op && !sp.pc);
        CHECK(!sp.instructions && !sp.cycles && sp.fault_reason && !sp.step());
    }
    sp.reset();
    sp.write_status(0x81);
    CHECK(sp.faulted && !std::strcmp(sp.fault_reason, "unsupported_rsp_status_command"));
    sp.reset();
    sp.write_status(1);
    im[0] = im[1] = 0x1000ffff;
    CHECK(sp.step() && !sp.step() && sp.faulted && sp.pc == 4);
    CHECK(!std::strcmp(sp.fault_reason, "unsupported_rsp_nested_branch"));
    return 0;
}
