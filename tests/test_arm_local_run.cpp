#include "board_local_run.h"
#include "board_scheduler.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace boothush::board;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed at %d\n", __LINE__); return 1; } } while (0)

struct Window {
    std::string target_id;
    uint64_t base, size;
    std::string via_id = {};
    uint64_t target_offset = 0;
    bool allow_write = true, allow_read = true;
    uint8_t width_mask = 7;
    uint32_t wait_states = 0;
    std::string byte_lane = {};
    uint64_t alias_mask = 0, bank_register = 0, bank_size = 0, bank_count = 0;
    bool master_endian_registers = false;
    enum class Cart { None } cartridge = Cart::None;
};

// A window into the middle of a bank, as the board maps it for a processor.
struct Guest {
    static constexpr uint32_t base = 0x2000, size = 0x4000, offset = 0x1000;
    std::map<std::string, MemoryBank> banks;
    FlatMemory memory;
    CpuArm32 cpu;
    uint64_t stores = 0, decoded = 0;

    Guest() {
        auto &bank = banks["ram"];
        bank.data.resize(0x8000);
        bank.activity.capacity = bank.usable_bytes = bank.data.size();
        memory.init(std::vector<Window>{{"ram", base, size, {}, offset}}, banks, &stores, &decoded);
        cpu.plain = &memory;
        const auto outside = [this] {
            cpu.faulted = true;
            return 0u;
        };
        cpu.read8 = cpu.read16 = cpu.read32 = [outside](uint32_t) { return outside(); };
        cpu.write8 = cpu.write16 = cpu.write32 = [outside](uint32_t, uint32_t) { outside(); };
    }
    MemoryBank &bank() { return banks.at("ram"); }
};

static bool same_registers(const ArmState &a, const ArmState &b) {
    return a.r == b.r && a.instruction_pc == b.instruction_pc && a.cpsr == b.cpsr &&
           a.fault_opcode == b.fault_opcode && a.instructions == b.instructions && a.cycles == b.cycles;
}

static bool same(Guest &a, Guest &b) {
    const auto &x = a.bank(), &y = b.bank();
    const auto &m = x.activity, &n = y.activity;
    return same_registers(a.cpu, b.cpu) && x.data == y.data && a.stores == b.stores &&
           x.any_read == y.any_read && x.read_count == y.read_count && x.write_count == y.write_count &&
           m.read_bytes == n.read_bytes && m.read_end == n.read_end && m.written_bytes == n.written_bytes &&
           m.write_end == n.write_end && m.written == n.written && m.populated == n.populated &&
           std::ranges::equal(m.blocks, n.blocks, [](auto &p, auto &q) { return p.stores == q.stores && p.loads == q.loads; });
}

// Mostly valid code around two pointers into the memory. A few words are
// anything at all, and some transfers miss the window.
static uint32_t instruction(std::mt19937 &random) {
    const auto pick = [&](unsigned n) { return static_cast<uint32_t>(random() % n); };
    const uint32_t cond = pick(4) ? 14u << 28 : pick(15) << 28;
    const uint32_t rd = pick(10) << 12, rn = (10 + pick(2)) << 16, load = pick(2) << 20;
    switch (pick(16)) {
    case 0: case 1: case 2: case 3: // Data processing with an immediate or a shifted register
        return cond | (pick(16) << 21) | (1u << 20) | (pick(12) << 16) | rd |
               (pick(2) ? 1u << 25 | pick(4096) : pick(32) << 7 | pick(4) << 5 | pick(12));
    case 4: case 5: // Without flags, never a comparison
        return cond | ((12 + pick(4)) << 21) | (pick(12) << 16) | rd | (1u << 25) | pick(4096);
    case 6: case 7: case 8: // LDR and STR, words and bytes
        return cond | 0x05800000u | load | (pick(2) << 22) | rn | rd | pick(pick(8) ? 1024 : 4096);
    case 9: case 10: // Halfwords and signed loads
        return cond | 0x01c00090u | load | rn | rd | ((load ? 1 + pick(3) : 1) << 5) | (pick(4) << 8) | (pick(8) << 1);
    case 11: // LDMIA and STMIA
        return cond | 0x08800000u | load | rn | (1 + pick(1023));
    case 12: // MUL
        return cond | 0x00000090u | (pick(5) << 16) | (pick(10) << 8) | (5 + pick(5));
    case 13: case 14: // A short branch
        return cond | 0x0a000000u | ((pick(40) - 12) & 0xffffffu);
    default:
        return pick(8) ? 0xe28aa004u | pick(2) << 12 : random(); // ADD r10,r10,#4 or r11
    }
}

static int stretches() {
    std::mt19937 random(20261224);
    uint64_t longest = 0, total = 0, undone = 0;
    for (unsigned round = 0; round < 400; ++round) {
        Guest stepped, ahead;
        std::vector<uint32_t> words(0x800);
        for (auto &word : words) word = instruction(random);
        for (auto *guest : {&stepped, &ahead}) {
            std::memcpy(guest->bank().data.data() + Guest::offset, words.data(), words.size() * 4);
            guest->cpu.reset(Guest::base);
            for (unsigned i = 0; i < 10; ++i) guest->cpu.r[i] = i * 0x01234567u;
            guest->cpu.r[10] = Guest::base + 0x2400;
            guest->cpu.r[11] = Guest::base + 0x3000;
        }
        const auto window = ahead.memory.window(ahead.cpu.r[15]);
        CHECK(window.bank == &ahead.bank() && window.base == Guest::base &&
              window.size == Guest::size && window.offset == Guest::offset);
        ArmLocalRun run(ahead.cpu, window);
        const uint64_t idle = Guest::base + 4 * (random() % 0x800);
        for (unsigned turn = 0; turn < 200 && !stepped.cpu.faulted; ++turn) {
            stepped.cpu.step();
            ahead.cpu.step();
            CHECK(stepped.cpu.faulted == ahead.cpu.faulted && same(stepped, ahead));
            if (stepped.cpu.faulted) break;
            const uint64_t cycles = 1 + random() % (random() % 8 ? 300 : 20000), limit = 1 + random() % 5000;
            const auto start = stepped.cpu.cycles;
            run.run(cycles, limit, idle, idle + 16);
            CHECK(run.instructions() <= limit && (!run.instructions() || run.last_start() < cycles));
            longest = std::max(longest, run.instructions());
            total += run.instructions();
            if (random() % 3 == 0) {
                run.undo();
                ++undone;
                CHECK(!run.instructions() && same(stepped, ahead));
                continue;
            }
            for (uint64_t i = 0; i < run.instructions(); ++i) {
                if (i + 1 == run.instructions()) CHECK(stepped.cpu.cycles - start == run.last_start());
                stepped.cpu.step();
                CHECK(!stepped.cpu.faulted);
                CHECK(stepped.cpu.instruction_pc < idle || stepped.cpu.instruction_pc >= idle + 16);
            }
            CHECK(stepped.cpu.cycles - start == run.cycles());
            run.commit(&ahead.stores);
            CHECK(!run.instructions() && same(stepped, ahead));
        }
    }
    CHECK(longest > 100 && total > 100000 && undone > 1000);
    return 0;
}

// Windows behind the 68000's decoder count their transactions. Without the
// counter they stay on the ordinary bus, as do windows into a bank.
static int decoder() {
    std::map<std::string, MemoryBank> banks;
    auto &bank = banks["ram"];
    bank.data.resize(4096);
    bank.usable_bytes = bank.data.size();
    const std::vector<Window> windows{{"ram", 0x1000, 256, "board.addr_decoder_m68k"},
                                      {"ram", 0x9000, 512, {}, 1024},
                                      {"ram", 0xa000, 256, "board.bank_selector"},
                                      {"ram", 0xb000, 512, {}, 3800}};
    uint64_t writes = 0, decoded = 0;
    uint32_t value = 0;
    FlatMemory memory;
    memory.init(windows, banks, &writes, &decoded);
    CHECK(memory.write(0x1010, 2, 0x1234) && memory.read(0x1010, 4, value) && value == 0x1234 && decoded == 2);
    CHECK(memory.write(0x9004, 4, 0xcafef00d) && bank.data[1028] == 0x0d && decoded == 2 && writes == 2);
    CHECK(memory.read(0x91ff, 1, value) && !memory.read(0x91ff, 2, value) && !memory.read(0x9200, 1, value));
    CHECK(!memory.read(0xa000, 1, value) && !memory.read(0xb000, 1, value));
    CHECK(memory.window(0x9010).offset == 1024 && !memory.window(0xb000).bank);
    memory.init(windows, banks, &writes);
    CHECK(!memory.read(0x1010, 4, value) && !memory.read(0x9004, 4, value) && !memory.write(0x1010, 2, 0) && decoded == 2);
    return 0;
}

// A clock that ran ahead can move on or go back while another one wins.
static int schedule() {
    std::mt19937 random(5);
    constexpr uint64_t rates[] = {21477272, 12500000, 1789773, 45158400, 7670454};
    for (const uint64_t start : {uint64_t{0}, uint64_t{4000000000}}) {
        std::array<RationalClock, 5> clocks;
        BoardScheduler scheduler;
        std::array<size_t, 5> leaf{};
        for (size_t i = 0; i < clocks.size(); ++i) {
            clocks[i] = {start * rates[i], rates[i]};
            leaf[i] = scheduler.add(static_cast<int>(i), clocks[i]);
        }
        scheduler.start();
        for (unsigned step = 0; step < 20000; ++step) {
            size_t expected = 0;
            for (size_t i = 1; i < clocks.size(); ++i)
                if (RationalClock::less(clocks[i], clocks[expected])) expected = i;
            const auto master = scheduler.next();
            CHECK(master.id == static_cast<int>(expected) && master.index == leaf[expected]);
            const size_t moved = random() % 3 ? expected : random() % clocks.size();
            if (moved != expected && random() % 2) clocks[moved].cycles -= random() % 5000 % (clocks[moved].cycles - start * rates[moved] + 1);
            else clocks[moved].cycles += 1 + random() % 9000;
            scheduler.refresh(leaf[moved]);
        }
    }
    return 0;
}

int main() { return stretches() || decoder() || schedule(); }
