#include "board_activity.h"
#include "board_flat_memory.h"
#include "board_memory.h"
#include "board_ps1_gpu.h"
#include "board_spc700.h"

#include <cstdio>
#include <map>

using namespace boothush::board;

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

int main() {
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
}
