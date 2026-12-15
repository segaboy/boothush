#include "board_arm.h"
#include <cstdio>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed at %d\n", __LINE__); return 1; } } while (0)
int main() {
    boothush::board::CpuArm32 c;
    unsigned op = 0, addr = 0, data = 0, reads = 0;
    c.read32 = [&](uint32_t) { return op; };
    c.read16 = [&](uint32_t a) { ++reads; addr = a; return uint16_t(0xffab); };
    c.read8 = [&](uint32_t a) { ++reads; addr = a; return uint8_t(0x82); };
    c.write16 = [&](uint32_t a, uint16_t v) { addr = a; data = v; };
    auto run = [&](unsigned cmd) { op = cmd; return c.step(); };
    c.r[1] = 256; c.r[2] = 8;
    CHECK(run(0xe1d103b4) && c.r[0] == 0xffab && addr == 308); // LDRH +52
    CHECK(run(0xe11100f2) && c.r[0] == 0xffffffab && addr == 248); // LDRSH -r2
    CHECK(run(0xe0d100d1) && c.r[0] == 0xffffff82 && addr == 256 && c.r[1] == 257);
    CHECK(run(0xe16100b1) && data == 0xff82 && addr == 256 && c.r[1] == 256);
    CHECK(run(0x01d100b0) && reads == 3);
    CHECK(!run(0xe1d100b1) && reads == 3 && c.faulted);
    c.reset();
    CHECK(!run(0xe1c100d0) && c.faulted); // not an ARMv4 store
    c.reset();
    c.r[2] = 0xffffffff; c.r[3] = 2;
    CHECK(run(0xe0810392) && c.r[0] == 0xfffffffe && c.r[1] == 1);
    CHECK(run(0xe0d10392) && c.r[1] == 0xffffffff && (c.cpsr >> 30) == 2);
    c.r[2] = 1;
    CHECK(run(0xe0f10392) && c.r[0] == 0 && !c.r[1] && (c.cpsr >> 30) == 1);
    CHECK(!run(0xe0800392) && c.faulted);
    c.reset();
    c.read16 = [&](uint32_t) { c.faulted = true; return uint16_t(4); };
    CHECK(!run(0xe0d100b2) && !c.r[0] && !c.r[1] && !c.r[15]);
}
