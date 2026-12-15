#include "board_activity.h"
#include "board_addons.h"
#include "board_flat_memory.h"
#include "board_memory.h"
#include "board_ps1_gpu.h"
#include "board_spc700.h"

#include <cstdio>
#include <map>

using namespace boothush::board;

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

int main() {
    // ALT1 accesses exactly one byte when enabled. The legacy word mode
    // retains both lanes. The prefix expires after the transfer.
    for (bool narrow : {false, true}) {
        CpuSuperFx g;
        uint8_t mem[] = {0x3d, 0x41, 0x3d, 0x32, 0x41, 0, 0xba, 0xdc, 0, 0xa5};
        g.read8 = [&](uint32_t a) { return mem[a]; };
        g.write8 = [&](uint32_t a, uint8_t b) { mem[a] = b; };
        g.reset(0);
        g.byte_transfers = narrow;
        g.r[1] = 6;
        g.r[2] = 8;
        CHECK(g.step() && g.step() && g.r[0] == (narrow ? 0xba : 0xdcba));
        CHECK(g.step() && g.step() && mem[8] == 0xba && mem[9] == (narrow ? 0xa5 : 0xdc));
        CHECK(g.step() && g.r[0] == 0xdcba);
    }
    // Byte-only mirrors share one backing store. Protect both read-only
    // windows and ROM banks, and leave ambiguous decoding to the full bus.
    struct Window {
        std::string target_id;
        uint64_t base, size, alias_mask;
        bool allow_write = true, allow_read = true;
        uint8_t width_mask = 1;
        uint32_t wait_states = 0;
        std::string via_id = {}, byte_lane = {};
        uint64_t target_offset = 0, bank_register = 0, bank_size = 0, bank_count = 0;
        bool master_endian_registers = false;
        enum class Cart { None } cartridge = Cart::None;
    };
    std::map<std::string, MemoryBank> banks;
    auto &ram = banks["ram"];
    ram.data.resize(2048);
    ram.activity.capacity = ram.usable_bytes = ram.data.size();
    std::vector<Window> windows{{"ram", 0, 8192, 2047}, {"ram", 32768, 2048, 0, false}};
    uint64_t writes = 0;
    uint32_t value = 0;
    FlatMemory memory;
    memory.init(windows, banks, &writes);
    CHECK(memory.write(8191, 1, 99) && memory.write(4095, 1, 77));
    CHECK(memory.read(2047, 1, value) && value == 77);
    CHECK(memory.read(32768 + 2047, 1, value) && value == 77);
    CHECK(!memory.write(32768, 1, 1) && !memory.read(2047, 2, value));
    CHECK(ram.activity.written == 1 && ram.activity.write_end == 2048 && writes == 2);
    ram.read_only = true;
    memory.init(windows, banks, &writes);
    CHECK(memory.read(8191, 1, value) && value == 77 && !memory.write(8191, 1, 1));
    windows[0].width_mask = 3;
    memory.init(windows, banks, &writes);
    CHECK(!memory.read(0, 1, value));
    windows.push_back({"other", 32768, 1, 0});
    memory.init(windows, banks, &writes);
    CHECK(!memory.read(32768, 1, value));

    // MIPS and SH-2 fetches must agree on physical bytes, including
    // unaligned bus reads. Endianness belongs to the master, not the bank.
    windows = {{"ram", 0x06000000, 2048, 0, false, true, 7}};
    memory.init(windows, banks, &writes);
    ram.data[1] = 0x81;
    ram.data[2] = 0xfe;
    ram.data[3] = 0x4c;
    ram.data[4] = 0x20;
    const auto before_bytes = ram.activity.read_bytes;
    CHECK(memory.read(0x06000001, 4, value, true) && value == 0x81fe4c20u);
    CHECK(memory.read(0x06000001, 4, value) && value == 0x204cfe81u);
    CHECK(memory.read(0x06000001, 2, value, true) && value == 0x81feu);
    CHECK(memory.read(0x06000001, 1, value, true) && value == 0x81u);
    CHECK(!memory.read(0x060007fd, 4, value, true));
    windows[0].wait_states = 1;
    memory.init(windows, banks, &writes);
    CHECK(!memory.read(0x06000001, 2, value, true));
    CHECK(ram.activity.read_bytes - before_bytes == 11);

    // Sparse word maps can be unsorted, share pages or straddle a page.
    // Invalid widths and waits always fall through to the full decoder.
    ram.read_only = false;
    windows = {{"ram", 0xffffffff, 1, 0}, {"ram", 0x12001000, 2048, 0, true, true, 4},
               {"ram", 0x11fffc00, 2048, 0, true, true, 4}, {"ram", 0x12002000, 512, 0, true, true, 4, 1},
               {"ram", 0, 512, 0, false, true, 4}};
    memory.init(windows, banks, &writes);
    CHECK(memory.write(0x11fffffe, 4, 0xabcdef01));
    CHECK(memory.read(0x120013fe, 4, value) && value == 0xabcdef01);
    CHECK(memory.write(0x12000020, 4, 0x34561234));
    CHECK(memory.read(0x12001420, 4, value) && value == 0x34561234);
    CHECK(memory.read(0xffffffff, 1, value));
    CHECK(!memory.read(0x12001420, 2, value) && !memory.write(0, 4, 0));
    CHECK(!memory.read(0x12002000, 4, value) && !memory.read(0x88000000, 4, value));
    windows.resize(1);
    memory.init(windows, banks, &writes);
    CHECK(memory.read(0xffffffff, 1, value) && !memory.read(0x12001000, 4, value));

    MemoryBank bank;
    auto &a = bank.activity;
    // Counters can be disabled without allocating any bitmaps.
    mark_bank_write(bank, 7, 2);
    CHECK(a.blocks.empty() && !a.written);

    a.capacity = 65537;
    a.mark(31, 67, true);
    a.mark(32, 66, true);
    a.mark(64, 64, true);
    CHECK(a.loaded == 97 && a.populated == 97 && a.written == 0);
    mark_bank_write(bank, 63, 4);
    mark_bank_write(bank, 65536, 1);
    mark_bank_write(bank, 65536, 1);
    mark_bank_read(bank, 50000, 4);
    CHECK(a.loaded == 97 && a.written == 5 && a.populated == 98);
    CHECK(a.write_end == 65537 && a.read_end == 50004);
    CHECK(a.read_bytes == 4 && a.written_bytes == 6);
    CHECK(a.blocks.size() == 1025);
    // Malformed ranges must never resize storage or count a partial update.
    a.mark(UINT64_MAX, 4);
    a.mark(5, UINT64_MAX);
    a.mark(65535, 3);
    a.mark(1, 0);
    CHECK(a.populated == 98 && a.written == 5 && a.blocks.size() == 1025);
    // Validate the reverse order of overlapping loads and stores too.
    a.mark(65535, 2, true);
    CHECK(a.loaded == 99 && a.populated == 99);
    mark_bank_read(bank);
    CHECK(!a.read_end_known);

    std::vector<uint8_t> bytes(65536);
    ActivityProbe p{bytes.data() + 1, {0, 0}};
    bytes[0] = 0xc0;
    p.sample();
    bytes[0] = 0x40;
    p.sample();
    CHECK(p.changes == 0);
    bytes[2] = 1;
    p.sample();
    p.sample();
    bytes[2] = 0;
    p.sample();
    CHECK(p.changes == 2);
    JobProbe job{{bytes.data(), 1}, {bytes.data()+1, 1}};
    bytes[0] = 42;
    job.sample(10);
    job.sample(11);
    CHECK(job.state.pending && job.state.pending_since_ns == 10 && !job.state.changes);
    bytes[1] = 42;
    job.sample(12);
    job.sample(13);
    CHECK(!job.state.pending && job.state.last_reply_ns == 12 && job.state.changes == 1);
    JobProbe packed{{bytes.data(), 1}, {bytes.data()+1, 1}};
    packed.tag_mask = 0xc0;
    bytes[0] = 0x4e;
    bytes[1] = 0x43;
    packed.sample(14);
    CHECK(!packed.state.pending && packed.state.changes == 1);
    bytes[1] = 0x47;
    packed.sample(15);
    CHECK(!packed.state.pending && packed.state.changes == 1);
    bytes[0] = 0x83;
    bytes[1] = 0;
    packed.sample(16);
    CHECK(packed.state.pending && packed.state.changes == 1);
    bytes[1] = 0x81;
    packed.sample(17);
    CHECK(!packed.state.pending && packed.state.changes == 2 && packed.state.last_reply_ns == 17);
    bytes[0] = bytes[1] = 0;

    // A real SPC700 store and the DSP echo ring touch overlapping ARAM.
    ByteFootprint aram;
    aram.capacity = bytes.size();
    Spc700Cpu spc;
    spc.dsp.activity = &aram;
    spc.reset(bytes.data());
    spc.wr(0xff00, 1);
    spc.wr(0xff00, 1);
    spc.wr(0xf4, 7);
    CHECK(spc.store_count == 3 && spc.aram_writes == 2 && aram.written == 1);
    spc.dsp.regs[0x7d] = 1;
    spc.dsp.regs[0x2c] = 1;
    spc.dsp.regs[0x6d] = 0xff;
    spc.dsp.step_native_sample(bytes.data());
    CHECK(spc.dsp.aram_reads == 1 && spc.dsp.aram_writes == 1 && aram.written == 2);
    CHECK(aram.write_end == 0xff02 && aram.read_end == 65536);

    // Re-upload two zero-valued pixels spanning the last column of VRAM.
    std::vector<uint8_t> pixels(Ps1Gpu::kVramBytes);
    Ps1Gpu gpu;
    ByteFootprint vram;
    vram.capacity = pixels.size();
    gpu.reset(pixels.data(), nullptr, &vram);
    for (int i = 0; i < 2; ++i) {
        for (auto word : {0xa0000000u, 0x01ff03ffu, 0x00010002u, 0u})
            CHECK(gpu.write(0, word));
    }
    CHECK(vram.written == 4 && gpu.pixels_written == 4 && vram.write_end == pixels.size());
    CHECK(gpu.write(4, 0x08000001u) && gpu.write(4, 0x03000000u));
    gpu.render_rgb24();
    CHECK(vram.read_end == 2 * (239 * 1024 + 320) && gpu.vram_reads == 320 * 240);
    CHECK(vram.populated == 4);
    CHECK(gpu.gp0_submitted == 2 && gpu.gp0_completed == 2 && !gpu.pending());
    CHECK(gpu.write(0, 0x20000000));
    CHECK(gpu.gp0_submitted == 3 && gpu.gp0_completed == 2 && gpu.pending());
    CHECK(gpu.write(4, 0x01000000));
    CHECK(!gpu.pending() && gpu.gp0_aborted == 1);
    for (auto w : {0xa0000000u, 0u, 0x00010003u, 0u}) CHECK(gpu.write(0, w));
    CHECK(gpu.pending() && gpu.gp0_completed == 2);
    CHECK(gpu.write(0, 0));
    CHECK(!gpu.pending() && gpu.gp0_completed == 3);
    for (auto w : {0xe403bd3fu, 0x20ffffffu, 0u, 7u, 0x00070000u,
                   0x65000000u, 0u, 0u, 0x00010002u}) CHECK(gpu.write(0, w));
    CHECK(gpu.triangles == 1 && gpu.rectangles == 1 && gpu.texture_words == 4);
    CHECK(gpu.gp0_completed == 6 && gpu.gp0_submitted == 7 && !gpu.pending());
    for (auto w : {0xe1000100u, 0x65000000u, 0u, 0u, 0x00010002u}) CHECK(gpu.write(0, w));
    CHECK(gpu.texture_words == 6 && gpu.gp0_completed == 8);
}
