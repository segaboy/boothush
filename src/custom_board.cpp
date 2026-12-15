#include "custom_board.h"

#include "board_addons.h"
#include "board_arm.h"
#include "board_atari2600.h"
#include "board_audio_chips.h"
#include "board_audio_extra.h"
#include "board_cpu6502.h"
#include "board_gb.h"
#include "board_json.h"
#include "board_mips.h"
#include "board_model.h"
#include "board_retro_cpus.h"
#include "board_sh4.h"
#include "board_spc700.h"
#include "board_vdp.h"
#include "board_z80.h"
#include "nes_apu.h"
#include "Moira.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace boothush::board {
namespace {

constexpr size_t kMaxTraceEvents = 65536;
constexpr uint32_t kAudioSampleRate = 44100;

struct MemoryBank {
    std::string instance_id;
    std::string role;
    bool read_only = false;
    uint64_t capacity_bytes = 0;
    uint64_t usable_bytes = 0;
    std::vector<uint8_t> data;
    uint64_t read_count = 0;
    uint64_t write_count = 0;
    uint64_t fetch_count = 0;
    uint64_t max_offset_written = 0;
    bool any_written = false;
    bool any_read = false;
    std::vector<uint8_t> live_written_bitmap; // 1 bit per 16 bytes for compact live-byte accounting
};

struct AddrWindow {
    std::string master_id;
    std::string target_id;
    std::string via_id;
    uint64_t base = 0;
    uint64_t size = 0;
    uint64_t target_offset = 0;
    uint64_t alias_mask = 0;
    uint64_t bank_register = 0;
    uint64_t bank_size = 0;
    uint64_t bank_count = 0;
    bool allow_read = false;
    bool allow_write = false;
    bool allow_exec = false;
    uint8_t width_mask = 0x07; // bit0=1B, bit1=2B, bit2=4B
    std::string byte_lane;     // "", "odd", "even"
    uint32_t wait_states = 0;
};

struct HandshakeLatch {
    uint8_t data = 0;
    uint8_t seq = 0;
    bool ready = false;
    uint64_t writes_from_2600 = 0;
    uint64_t reads_by_m68k = 0;
    uint64_t acks_by_m68k = 0;
    uint64_t backpressure_stalls = 0;
};

struct SimpleMailbox {
    uint8_t host_to_dev = 0;
    uint8_t dev_to_host = 0;
    uint64_t host_writes = 0;
    uint64_t dev_reads = 0;
    uint64_t dev_writes = 0;
    uint64_t host_reads = 0;
};

struct TraceEvent {
    uint64_t id = 0;
    uint64_t time_ns = 0;
    std::string master;
    std::string device;
    std::string op;
    uint32_t pc = 0;
    uint32_t address = 0;
    uint32_t value = 0;
    uint8_t width = 1;
    uint32_t waits = 0;
    std::string note;
};

struct InputEvent {
    uint64_t time_ns = 0;
    std::string device_id;
    std::string pin;
    uint8_t value = 0;
    bool delivered = false;
};

struct BusFault {
    bool active = false;
    std::string code;
    std::string master_id;
    std::string device_id;
    std::string route;
    std::string op;
    std::string reason;
    uint32_t pc = 0;
    uint32_t address = 0;
    uint8_t width = 0;
    uint64_t time_ns = 0;
};

struct BoardAccessFaultException {};

// Exact rational timestamp in cycles / clock_hz compared using __uint128_t (zero drift, zero overflow).
struct RationalClock {
    uint64_t cycles = 0;
    uint64_t hz = 1;

    uint64_t to_ns() const {
        __uint128_t num = static_cast<__uint128_t>(cycles) * 1000000000ULL;
        return static_cast<uint64_t>(num / hz);
    }

    static bool less(const RationalClock &a, const RationalClock &b) {
        __uint128_t lhs = static_cast<__uint128_t>(a.cycles) * b.hz;
        __uint128_t rhs = static_cast<__uint128_t>(b.cycles) * a.hz;
        return lhs < rhs;
    }
};

struct AudioStats {
    uint64_t samples = 0;
    int32_t peak = 0;
    double rms = 0.0;
    uint64_t clipped = 0;
    uint64_t nonzero = 0;
    double nonzero_duration_ms = 0.0;
    std::string wav_sha256;
};

static bool write_ppm_file(const fs::path &path, uint32_t w, uint32_t h, const std::vector<uint8_t> &rgb, std::string &sha_out) {
    std::ostringstream hdr;
    hdr << "P6\n" << w << " " << h << "\n255\n";
    std::string hstr = hdr.str();
    std::vector<uint8_t> full;
    full.reserve(hstr.size() + rgb.size());
    full.insert(full.end(), hstr.begin(), hstr.end());
    full.insert(full.end(), rgb.begin(), rgb.end());
    sha_out = Sha256::hex(full.data(), full.size());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char *>(full.data()), static_cast<std::streamsize>(full.size()));
    return out.good();
}

static bool write_wav_file(const fs::path &path, const std::vector<int16_t> &samples, uint32_t sample_rate, AudioStats &stats) {
    stats = AudioStats{};
    stats.samples = samples.size();
    double sum_sq = 0.0;
    for (int16_t s : samples) {
        int32_t a = s < 0 ? -static_cast<int32_t>(s) : static_cast<int32_t>(s);
        if (a > stats.peak) stats.peak = a;
        if (a >= 32767) ++stats.clipped;
        if (a > 8) ++stats.nonzero;
        sum_sq += static_cast<double>(s) * static_cast<double>(s);
    }
    if (!samples.empty()) {
        stats.rms = std::sqrt(sum_sq / static_cast<double>(samples.size()));
        stats.nonzero_duration_ms = (static_cast<double>(stats.nonzero) * 1000.0) / static_cast<double>(sample_rate);
    }

    uint32_t data_bytes = static_cast<uint32_t>(samples.size() * 2);
    uint32_t riff_size = 36 + data_bytes;
    uint32_t byte_rate = sample_rate * 2;
    uint16_t block_align = 2;
    uint16_t bits = 16;
    uint16_t channels = 1;
    uint16_t pcm_fmt = 1;
    uint32_t fmt_size = 16;

    std::vector<uint8_t> buf;
    buf.reserve(44 + data_bytes);
    auto push_str = [&](const char *s) { buf.insert(buf.end(), s, s + 4); };
    auto push_u32 = [&](uint32_t v) {
        buf.push_back(static_cast<uint8_t>(v & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    };
    auto push_u16 = [&](uint16_t v) {
        buf.push_back(static_cast<uint8_t>(v & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    push_str("RIFF");
    push_u32(riff_size);
    push_str("WAVE");
    push_str("fmt ");
    push_u32(fmt_size);
    push_u16(pcm_fmt);
    push_u16(channels);
    push_u32(sample_rate);
    push_u32(byte_rate);
    push_u16(block_align);
    push_u16(bits);
    push_str("data");
    push_u32(data_bytes);
    for (int16_t s : samples) {
        push_u16(static_cast<uint16_t>(s));
    }
    stats.wav_sha256 = Sha256::hex(buf.data(), buf.size());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char *>(buf.data()), static_cast<std::streamsize>(buf.size()));
    return out.good();
}

static bool hex_to_bytes(const std::string &hex, std::vector<uint8_t> &out) {
    if (hex.size() % 2 != 0 || hex.empty()) return false;
    out.clear();
    out.reserve(hex.size() / 2);
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (size_t i = 0; i < hex.size(); i += 2) {
        int hi = nib(hex[i]), lo = nib(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

class CustomBoardMachine;

// Completely independent Moira 68000 adapter for custom boards (zero Mac overlay/VIA assumptions).
class BoardM68k final : public moira::Moira {
public:
    BoardM68k(CustomBoardMachine &board, std::string master_id)
        : board_(board), master_id_(std::move(master_id)) {}

    uint64_t instructions = 0;
    uint64_t wait_cycles = 0;
    uint32_t last_pc = 0;

    void reset_cpu();
    unsigned step_one();

private:
    CustomBoardMachine &board_;
    std::string master_id_;
    int last_sync_cycles_ = 0;

    void sync(int cycles) override {
        clock += cycles;
        last_sync_cycles_ += cycles;
    }
    moira::u8 read8(moira::u32 addr) const override;
    moira::u16 read16(moira::u32 addr) const override;
    moira::u32 read32(moira::u32 addr) const override;
    void write8(moira::u32 addr, moira::u8 val) const override;
    void write16(moira::u32 addr, moira::u16 val) const override;
    void write32(moira::u32 addr, moira::u32 val) const override;
};

struct ExtraCpu {
    std::string instance_id;
    std::string backend_kind;
    RationalClock clock{0, 1000000};
    bool active = false;
    bool big_endian = false;
    std::string paired_audio_id;
    std::vector<std::string> extra_audio_ids;
    std::unique_ptr<BoardM68k> m68k;
    std::unique_ptr<CpuMips> mips;
    std::unique_ptr<CpuSh4> sh;
    std::unique_ptr<CpuArm32> arm;
    std::unique_ptr<CpuZ80> z80;
    std::unique_ptr<Cpu6502> c6502;
    std::unique_ptr<CpuLr35902> lr35902;
    std::unique_ptr<CpuV30mz> v30mz;
    std::unique_ptr<Cpu8048> c8048;
    std::unique_ptr<CpuCp1610> cp1610;
    std::unique_ptr<CpuTlcs900h> tlcs900h;
    std::unique_ptr<CpuSuperFx> superfx;

    uint32_t current_pc() const {
        if (m68k) return m68k->last_pc;
        if (mips) return mips->instruction_pc;
        if (sh) return sh->instruction_pc;
        if (arm) return arm->instruction_pc;
        if (z80) return z80->instruction_pc;
        if (c6502) return c6502->instruction_pc;
        if (lr35902) return lr35902->instruction_pc;
        if (v30mz) return v30mz->instruction_pc;
        if (c8048) return c8048->instruction_pc;
        if (cp1610) return cp1610->instruction_pc;
        if (tlcs900h) return tlcs900h->instruction_pc;
        if (superfx) return superfx->instruction_pc;
        return 0;
    }
    uint32_t live_pc() const {
        if (m68k) return m68k->getPC();
        if (mips) return mips->pc;
        if (sh) return sh->pc;
        if (arm) return arm->r[15];
        if (z80) return z80->pc;
        if (c6502) return c6502->pc;
        if (lr35902) return lr35902->pc;
        if (v30mz) return v30mz->ip;
        if (c8048) return c8048->pc;
        if (cp1610) return cp1610->r[7];
        if (tlcs900h) return tlcs900h->pc;
        if (superfx) return superfx->r[15];
        return 0;
    }
    uint64_t instructions() const {
        if (m68k) return m68k->instructions;
        if (mips) return mips->instructions;
        if (sh) return sh->instructions;
        if (arm) return arm->instructions;
        if (z80) return z80->instructions;
        if (c6502) return c6502->instructions;
        if (lr35902) return lr35902->instructions;
        if (v30mz) return v30mz->instructions;
        if (c8048) return c8048->instructions;
        if (cp1610) return cp1610->instructions;
        if (tlcs900h) return tlcs900h->instructions;
        if (superfx) return superfx->instructions;
        return 0;
    }
    bool faulted() const {
        if (mips) return mips->faulted;
        if (sh) return sh->faulted;
        if (arm) return arm->faulted;
        if (z80) return z80->faulted;
        if (c6502) return c6502->faulted;
        if (lr35902) return lr35902->faulted;
        if (v30mz) return v30mz->faulted;
        if (c8048) return c8048->faulted;
        if (cp1610) return cp1610->faulted;
        if (tlcs900h) return tlcs900h->faulted;
        if (superfx) return superfx->faulted;
        return false;
    }
    const char *fault_reason() const {
        if (mips && mips->fault_reason) return mips->fault_reason;
        if (sh && sh->fault_reason) return sh->fault_reason;
        if (arm && arm->fault_reason) return arm->fault_reason;
        if (z80 && z80->fault_reason) return z80->fault_reason;
        if (c6502 && c6502->fault_reason) return c6502->fault_reason;
        if (lr35902 && lr35902->fault_reason) return lr35902->fault_reason;
        if (v30mz && v30mz->fault_reason) return v30mz->fault_reason;
        if (c8048 && c8048->fault_reason) return c8048->fault_reason;
        if (cp1610 && cp1610->fault_reason) return cp1610->fault_reason;
        if (tlcs900h && tlcs900h->fault_reason) return tlcs900h->fault_reason;
        if (superfx && superfx->fault_reason) return superfx->fault_reason;
        return "cpu_fault";
    }
    unsigned step() {
        if (m68k) return m68k->step_one();
        if (mips) return mips->step();
        if (sh) return sh->step();
        if (arm) return arm->step();
        if (z80) return z80->step();
        if (c6502) return c6502->step();
        if (lr35902) return lr35902->step();
        if (v30mz) return v30mz->step();
        if (c8048) return c8048->step();
        if (cp1610) return cp1610->step();
        if (tlcs900h) return tlcs900h->step();
        if (superfx) return superfx->step();
        return 0;
    }
};

class CustomBoardMachine {
public:
    JsonValue lock_doc;
    std::string lock_sha256;
    std::string board_id;
    std::string boot_cpu;

    std::map<std::string, MemoryBank> banks;
    std::map<std::string, std::vector<AddrWindow>> master_windows;
    std::map<std::string, uint32_t> bank_selectors; // controller_id -> selected bank index

    // Active executable cores
    std::unique_ptr<BoardM68k> m68k;
    std::string m68k_id;
    RationalClock m68k_clock{0, 7670454};
    bool m68k_active = false;

    Cpu6502 cpu_6507;
    std::string cpu_6507_id;
    RationalClock cpu_6507_clock{0, 1193182};
    bool cpu_6507_active = false;
    Atari2600Riot riot;
    Atari2600Tia tia;

    Cpu6502 cpu_nes;
    std::string cpu_nes_id;
    RationalClock cpu_nes_clock{0, 1789773};
    bool cpu_nes_active = false;

    Spc700Cpu spc700;
    std::string spc700_id;
    RationalClock spc700_clock{0, 1024000};
    bool spc700_active = false;

    CpuSh4 sh4;
    std::string sh4_id;
    RationalClock sh4_clock{0, 200000000};
    bool sh4_active = false;
    uint32_t sh4_entry_pc = 0x0C000000;
    uint32_t sh4_init_sp = 0x0CFFF000;
    uint64_t sh4_reset_releases = 0;
    uint64_t tmu0_reads = 0;

    CpuZ80 z80;
    std::string z80_id;
    RationalClock z80_clock{0, 3579545};
    bool z80_active = false;

    FmYm2612 ym2612;
    PsgSn76489 psg;
    NesApu nes_apu;
    bool nes_apu_present = false;
    bool nes_apu_active = false;
    bool nes_apu_muted = false;

    SimpleMailbox mbox_m68k_to_z80;
    SimpleMailbox mbox_m68k_to_nes;

    // Multi-instance pools for expanded console families (v3+: MIPS, SH-2, LR35902, extra Z80/6502C, extra audio & mailboxes)
    std::map<std::string, std::unique_ptr<ExtraCpu>> extra_cpus;
    std::vector<ExtraCpu *> extra_cpu_order;
    std::map<std::string, PsgSn76489> extra_psgs;
    std::map<std::string, GbApu> gb_apus;
    std::map<std::string, PokeyAudio> pokeys;
    std::map<std::string, Pwm32xAudio> pwms;
    std::map<std::string, Ps1Spu> ps1_spus;
    std::map<std::string, Ay38914Audio> ay_psgs;
    std::map<std::string, WavetablePsgAudio> wave_psgs;
    std::map<std::string, MikeyAudio> mikey_audios;
    std::map<std::string, Odyssey2Audio> o2_audios;
    std::map<std::string, ConsoleDspAudio> dsp_audios;
    std::map<std::string, Atari2600Tia> extra_tias;
    std::map<std::string, CartridgeCoprocUnit> coproc_addons;
    std::map<std::string, Vrc6Audio> vrc6_audios;
    std::map<std::string, OpllYm2413Audio> opll_audios;
    std::map<std::string, DpcPitfallAudio> dpc_audios;
    std::map<std::string, SimpleMailbox> extra_mailboxes;

    GenesisVdp vdp;
    bool vdp_present = false;
    HandshakeLatch latch_2600_to_m68k;

    // Input schedule & trace
    std::vector<InputEvent> inputs;
    size_t next_input = 0;
    std::vector<TraceEvent> trace;
    uint64_t trace_next_id = 1;
    uint64_t trace_dropped = 0;
    BusFault fault;

    // Helper counters
    uint64_t decoder_transactions = 0;
    uint64_t spc_bridge_transactions = 0;
    uint64_t bank_selector_writes = 0;

    // Optional live video frame capture (--video-fps N)
    uint32_t video_capture_fps = 0;
    uint64_t next_video_capture_ns = 0;
    fs::path video_frames_dir;
    uint32_t captured_video_frames = 0;

    // Image hashes loaded
    std::map<std::string, std::string> loaded_image_hashes;

    bool init_from_lock(const JsonValue &lock, std::string &err) {
        lock_doc = lock;
        lock_sha256 = lock.at("lock_sha256").as_string();
        board_id = lock.at("board_id").as_string();
        boot_cpu = lock.at("boot_cpu").as_string();

        // 1. Allocate all physical memory banks (single backing store per physical bank!).
        for (const auto &inst : lock.at("instances").as_array()) {
            if (inst.at("disabled").as_bool(false)) continue;
            const std::string id = inst.at("instance_id").as_string();
            const std::string role = inst.at("role").as_string();
            const std::string bk = inst.at("backend_kind").as_string();
            if (bk == "memory_bank" || bk == "memory_rom") {
                MemoryBank b;
                b.instance_id = id;
                b.role = role;
                b.read_only = (bk == "memory_rom");
                b.capacity_bytes = inst.at("capacity_bytes").as_u64(0);
                b.usable_bytes = inst.at("usable_bytes").as_u64(b.capacity_bytes);
                if (b.usable_bytes > 256ULL * 1024 * 1024) {
                    err = "memory bank exceeds 256 MiB runner limit: " + id;
                    return false;
                }
                b.data.assign(static_cast<size_t>(b.usable_bytes), 0);
                b.live_written_bitmap.assign((static_cast<size_t>(b.usable_bytes) + 127) / 128, 0);
                banks.emplace(id, std::move(b));
            } else if (bk == "m68000_moira") {
                if (id == boot_cpu || (m68k_id.empty() && id == "genesis.cpu_m68000")) {
                    m68k_id = id;
                    m68k_clock = {0, inst.at("clock_hz").as_u64(7670454)};
                } else {
                    auto ec = std::make_unique<ExtraCpu>();
                    ec->instance_id = id;
                    ec->backend_kind = bk;
                    ec->clock = {0, inst.at("clock_hz").as_u64(12000000)};
                    ec->big_endian = true;
                    extra_cpu_order.push_back(ec.get());
                    extra_cpus.emplace(id, std::move(ec));
                }
            } else if (bk == "cpu_6507") {
                cpu_6507_id = id;
                cpu_6507_clock = {0, inst.at("clock_hz").as_u64(1193182)};
            } else if (bk == "cpu_6502") {
                if (cpu_nes_id.empty() && id == "nes.cpu_2a03") {
                    cpu_nes_id = id;
                    cpu_nes_clock = {0, inst.at("clock_hz").as_u64(1789773)};
                } else {
                    auto ec = std::make_unique<ExtraCpu>();
                    ec->instance_id = id;
                    ec->backend_kind = bk;
                    ec->clock = {0, inst.at("clock_hz").as_u64(1789773)};
                    ec->c6502 = std::make_unique<Cpu6502>();
                    extra_cpu_order.push_back(ec.get());
                    extra_cpus.emplace(id, std::move(ec));
                }
            } else if (bk == "snes_spc700") {
                spc700_id = id;
                spc700_clock = {0, inst.at("clock_hz").as_u64(1024000)};
            } else if (bk == "sh4_core") {
                sh4_id = id;
                sh4_clock = {0, inst.at("clock_hz").as_u64(200000000)};
            } else if (bk == "sh2_core") {
                auto ec = std::make_unique<ExtraCpu>();
                ec->instance_id = id;
                ec->backend_kind = bk;
                ec->clock = {0, inst.at("clock_hz").as_u64(23011361)};
                ec->big_endian = (inst.has("endianness") && inst.at("endianness").as_string() == "big");
                ec->sh = std::make_unique<CpuSh4>();
                extra_cpu_order.push_back(ec.get());
                extra_cpus.emplace(id, std::move(ec));
            } else if (bk == "mips_r3000a" || bk == "mips_vr4300") {
                auto ec = std::make_unique<ExtraCpu>();
                ec->instance_id = id;
                ec->backend_kind = bk;
                ec->clock = {0, inst.at("clock_hz").as_u64(33868800)};
                ec->big_endian = (inst.has("endianness") && inst.at("endianness").as_string() == "big");
                ec->mips = std::make_unique<CpuMips>();
                extra_cpu_order.push_back(ec.get());
                extra_cpus.emplace(id, std::move(ec));
            } else if (bk == "cpu_z80") {
                if (z80_id.empty() && id == "genesis.cpu_z80a") {
                    z80_id = id;
                    z80_clock = {0, inst.at("clock_hz").as_u64(3579545)};
                } else {
                    auto ec = std::make_unique<ExtraCpu>();
                    ec->instance_id = id;
                    ec->backend_kind = bk;
                    ec->clock = {0, inst.at("clock_hz").as_u64(3579545)};
                    ec->z80 = std::make_unique<CpuZ80>();
                    extra_cpu_order.push_back(ec.get());
                    extra_cpus.emplace(id, std::move(ec));
                }
            } else if (bk == "cpu_lr35902") {
                auto ec = std::make_unique<ExtraCpu>();
                ec->instance_id = id;
                ec->backend_kind = bk;
                ec->clock = {0, inst.at("clock_hz").as_u64(4194304)};
                ec->lr35902 = std::make_unique<CpuLr35902>();
                extra_cpu_order.push_back(ec.get());
                extra_cpus.emplace(id, std::move(ec));
            } else if (bk == "cpu_arm32") {
                auto ec = std::make_unique<ExtraCpu>();
                ec->instance_id = id;
                ec->backend_kind = bk;
                ec->clock = {0, inst.at("clock_hz").as_u64(12500000)};
                ec->big_endian = (inst.has("endianness") && inst.at("endianness").as_string() == "big");
                ec->arm = std::make_unique<CpuArm32>();
                extra_cpu_order.push_back(ec.get());
                extra_cpus.emplace(id, std::move(ec));
            } else if (bk == "cpu_v30mz") {
                auto ec = std::make_unique<ExtraCpu>();
                ec->instance_id = id;
                ec->backend_kind = bk;
                ec->clock = {0, inst.at("clock_hz").as_u64(3072000)};
                ec->v30mz = std::make_unique<CpuV30mz>();
                extra_cpu_order.push_back(ec.get());
                extra_cpus.emplace(id, std::move(ec));
            } else if (bk == "cpu_8048") {
                auto ec = std::make_unique<ExtraCpu>();
                ec->instance_id = id;
                ec->backend_kind = bk;
                ec->clock = {0, inst.at("clock_hz").as_u64(1790000)};
                ec->c8048 = std::make_unique<Cpu8048>();
                extra_cpu_order.push_back(ec.get());
                extra_cpus.emplace(id, std::move(ec));
            } else if (bk == "cpu_cp1610") {
                auto ec = std::make_unique<ExtraCpu>();
                ec->instance_id = id;
                ec->backend_kind = bk;
                ec->clock = {0, inst.at("clock_hz").as_u64(894886)};
                ec->cp1610 = std::make_unique<CpuCp1610>();
                extra_cpu_order.push_back(ec.get());
                extra_cpus.emplace(id, std::move(ec));
            } else if (bk == "cpu_tlcs900h") {
                auto ec = std::make_unique<ExtraCpu>();
                ec->instance_id = id;
                ec->backend_kind = bk;
                ec->clock = {0, inst.at("clock_hz").as_u64(6144000)};
                ec->tlcs900h = std::make_unique<CpuTlcs900h>();
                extra_cpu_order.push_back(ec.get());
                extra_cpus.emplace(id, std::move(ec));
            } else if (bk == "cpu_superfx") {
                auto ec = std::make_unique<ExtraCpu>();
                ec->instance_id = id;
                ec->backend_kind = bk;
                ec->clock = {0, inst.at("clock_hz").as_u64(21477272)};
                ec->superfx = std::make_unique<CpuSuperFx>();
                extra_cpu_order.push_back(ec.get());
                extra_cpus.emplace(id, std::move(ec));
            } else if (bk == "addon_svp") {
                coproc_addons[id].reset(CartridgeCoprocUnit::Kind::Svp);
            } else if (bk == "addon_dsp1") {
                coproc_addons[id].reset(CartridgeCoprocUnit::Kind::Dsp1);
            } else if (bk == "addon_cx4") {
                coproc_addons[id].reset(CartridgeCoprocUnit::Kind::Cx4);
            } else if (bk == "addon_sdd1") {
                coproc_addons[id].reset(CartridgeCoprocUnit::Kind::Sdd1);
            } else if (bk == "addon_spc7110") {
                coproc_addons[id].reset(CartridgeCoprocUnit::Kind::Spc7110);
            } else if (bk == "addon_vrc6") {
                vrc6_audios[id].reset();
            } else if (bk == "addon_ym2413") {
                opll_audios[id].reset();
            } else if (bk == "addon_dpc") {
                dpc_audios[id].reset();
            } else if (bk == "genesis_psg_sn76489" && id != "genesis.psg_sn76489") {
                extra_psgs[id].reset();
            } else if (bk == "gb_apu") {
                gb_apus[id].reset();
            } else if (bk == "atari_pokey") {
                pokeys[id].reset();
            } else if (bk == "sega32x_pwm") {
                pwms[id].reset();
            } else if (bk == "ps1_spu") {
                ps1_spus[id].reset();
            } else if (bk == "ay3_8914") {
                ay_psgs[id].reset();
            } else if (bk == "wavetable_psg") {
                wave_psgs[id].reset();
            } else if (bk == "lynx_mikey_audio") {
                mikey_audios[id].reset();
            } else if (bk == "odyssey2_audio") {
                o2_audios[id].reset();
            } else if (bk == "console_dsp_audio") {
                dsp_audios[id].reset();
            } else if (bk == "atari2600_tia_audio" && id != "atari2600.tia_audio") {
                extra_tias[id].reset();
            } else if (bk == "helper_mailbox" && id != "dreamcast.tmu0" &&
                       id != "board.bridge_m68k_to_z80" && id != "board.bridge_m68k_to_nes") {
                extra_mailboxes[id] = SimpleMailbox{};
            } else if (bk == "nes_apu") {
                nes_apu_present = true;
            } else if (bk == "genesis_vdp") {
                vdp_present = true;
            } else if (bk == "helper_bank_selector") {
                bank_selectors[id] = 0;
            }
        }

        // 2. Parse address maps.
        for (const auto &am : lock.at("address_maps").as_array()) {
            AddrWindow w;
            w.master_id = am.at("master_id").as_string();
            w.target_id = am.at("target_id").as_string();
            w.via_id = am.at("via_id").as_string();
            w.base = am.at("base").as_u64(0);
            w.size = am.at("size").as_u64(0);
            w.target_offset = am.at("target_offset").as_u64(0);
            w.alias_mask = am.at("alias_mask").as_u64(0);
            w.bank_register = am.at("bank_register").as_u64(0);
            w.bank_size = am.at("bank_size").as_u64(0);
            w.bank_count = am.at("bank_count").as_u64(0);
            w.allow_read = am.at("read").as_bool(true);
            w.allow_write = am.at("write").as_bool(false);
            w.allow_exec = am.at("exec").as_bool(false);
            w.byte_lane = am.at("byte_lane").as_string();
            w.wait_states = static_cast<uint32_t>(am.at("wait_states").as_u64(0));
            if (am.has("allowed_widths") && am.at("allowed_widths").is_array()) {
                w.width_mask = 0;
                for (const auto &aw : am.at("allowed_widths").as_array()) {
                    int64_t bytes = aw.as_int(0);
                    if (bytes == 1) w.width_mask |= 1;
                    else if (bytes == 2) w.width_mask |= 2;
                    else if (bytes == 4) w.width_mask |= 4;
                }
            }
            master_windows[w.master_id].push_back(std::move(w));
        }

        // Wire VDP directly to board's physical VRAM and CRAM banks (no duplicate store).
        if (vdp_present && banks.count("genesis.vram_64k") && banks.count("genesis.cram_128b")) {
            vdp.reset(banks["genesis.vram_64k"].data.data(), banks["genesis.cram_128b"].data.data());
        }
        riot.reset();
        tia.reset();
        ym2612.reset();
        psg.reset();
        return true;
    }

    void record_trace(uint64_t time_ns, const std::string &master, const std::string &device,
                      const std::string &op, uint32_t pc, uint32_t addr, uint32_t val,
                      uint8_t width, uint32_t waits, const std::string &note = "") {
        if (trace.size() >= kMaxTraceEvents) {
            ++trace_dropped;
            return;
        }
        trace.push_back({trace_next_id++, time_ns, master, device, op, pc, addr, val, width, waits, note});
    }

    void trigger_fault(const std::string &code, const std::string &master, const std::string &device,
                       const std::string &route, const std::string &op, const std::string &reason,
                       uint32_t pc, uint32_t addr, uint8_t width, uint64_t time_ns) {
        if (!fault.active) {
            fault = {true, code, master, device, route, op, reason, pc, addr, width, time_ns};
        }
    }

    const AddrWindow *find_window(const std::string &master, uint32_t addr, uint8_t width) const {
        auto it = master_windows.find(master);
        if (it == master_windows.end()) return nullptr;
        for (const auto &w : it->second) {
            if (addr >= w.base && static_cast<uint64_t>(addr) + width <= w.base + w.size) {
                return &w;
            }
        }
        return nullptr;
    }

    uint64_t current_master_ns(const std::string &master) const {
        if (master == m68k_id) return m68k_clock.to_ns();
        if (master == cpu_6507_id) return cpu_6507_clock.to_ns();
        if (master == cpu_nes_id) return cpu_nes_clock.to_ns();
        if (master == spc700_id) return spc700_clock.to_ns();
        if (master == sh4_id) return sh4_clock.to_ns();
        if (master == z80_id) return z80_clock.to_ns();
        auto it = extra_cpus.find(master);
        if (it != extra_cpus.end()) return it->second->clock.to_ns();
        return 0;
    }

    uint32_t current_master_pc(const std::string &master) const {
        if (master == m68k_id && m68k) return m68k->last_pc;
        if (master == cpu_6507_id) return cpu_6507.instruction_pc;
        if (master == cpu_nes_id) return cpu_nes.instruction_pc;
        if (master == spc700_id) return spc700.instruction_pc;
        if (master == sh4_id) return sh4.instruction_pc;
        if (master == z80_id) return z80.instruction_pc;
        auto it = extra_cpus.find(master);
        if (it != extra_cpus.end()) return it->second->current_pc();
        return 0;
    }

    uint64_t resolve_bank_offset(const AddrWindow &w, uint32_t addr) const {
        uint64_t rel = static_cast<uint64_t>(addr) - w.base;
        if (w.bank_count > 0 && w.bank_size > 0) {
            uint32_t sel = 0;
            auto it = bank_selectors.find(w.via_id);
            if (it != bank_selectors.end()) sel = it->second;
            return w.target_offset + static_cast<uint64_t>(sel) * w.bank_size + rel;
        }
        if (w.alias_mask > 0) {
            rel &= w.alias_mask;
        }
        return w.target_offset + rel;
    }

    void mark_bank_write(MemoryBank &b, uint64_t off, uint8_t width) {
        b.write_count += 1;
        b.any_written = true;
        if (off + width > b.max_offset_written) b.max_offset_written = off + width;
        size_t bit_idx = static_cast<size_t>(off >> 4);
        if (bit_idx / 8 < b.live_written_bitmap.size()) {
            b.live_written_bitmap[bit_idx / 8] |= static_cast<uint8_t>(1u << (bit_idx & 7));
        }
    }

    // Unified bus read across any master/width. Big-endian for 68000, little-endian for 6502/6507.
    uint32_t bus_read(const std::string &master, uint32_t addr, uint8_t width, bool big_endian, uint32_t &waits_out) {
        waits_out = 0;
        const uint64_t now_ns = current_master_ns(master);
        const uint32_t pc = current_master_pc(master);
        const AddrWindow *w = find_window(master, addr, width);
        if (!w) {
            trigger_fault("unmapped_bus_read", master, "unmapped", master + "->unmapped", "read",
                          "no decoded window covers address", pc, addr, width, now_ns);
            return 0;
        }
        if (!w->allow_read) {
            trigger_fault("read_permission_fault", master, w->target_id, w->via_id, "read",
                          "window does not permit reads", pc, addr, width, now_ns);
            return 0;
        }
        uint8_t wbit = width == 1 ? 1 : (width == 2 ? 2 : 4);
        if ((w->width_mask & wbit) == 0) {
            trigger_fault("illegal_access_width", master, w->target_id, w->via_id, "read",
                          "access width forbidden by bridge/device contract", pc, addr, width, now_ns);
            return 0;
        }
        if (w->byte_lane == "odd" && (addr & 1) == 0) {
            trigger_fault("illegal_byte_lane", master, w->target_id, w->via_id, "read",
                          "even address accessed on odd-byte-lane bridge", pc, addr, width, now_ns);
            return 0;
        }
        if (w->byte_lane == "even" && (addr & 1) != 0) {
            trigger_fault("illegal_byte_lane", master, w->target_id, w->via_id, "read",
                          "odd address accessed on even-byte-lane bridge", pc, addr, width, now_ns);
            return 0;
        }

        waits_out = w->wait_states;
        if (w->via_id == "board.addr_decoder_m68k") ++decoder_transactions;

        // Banked window out-of-range check BEFORE side effects
        if (w->bank_count > 0 && w->bank_size > 0) {
            uint32_t sel = bank_selectors.count(w->via_id) ? bank_selectors[w->via_id] : 0;
            if (sel >= w->bank_count) {
                trigger_fault("bank_out_of_range", master, w->target_id, w->via_id, "read",
                              "selected bank index exceeds usable bank_count", pc, addr, width, now_ns);
                return 0;
            }
        }

        // Physical memory bank read
        auto bit = banks.find(w->target_id);
        if (bit != banks.end()) {
            MemoryBank &b = bit->second;
            uint64_t off = resolve_bank_offset(*w, addr);
            if (off + width > b.usable_bytes) {
                trigger_fault("memory_cap_fault", master, b.instance_id, w->via_id, "read",
                              "read exceeds physical bank usable_bytes", pc, addr, width, now_ns);
                return 0;
            }
            b.read_count += 1;
            b.any_read = true;
            uint32_t val = 0;
            if (big_endian) {
                for (uint8_t i = 0; i < width; ++i) val = (val << 8) | b.data[static_cast<size_t>(off + i)];
            } else {
                for (uint8_t i = 0; i < width; ++i) val |= static_cast<uint32_t>(b.data[static_cast<size_t>(off + i)]) << (i * 8);
            }
            return val;
        }

        // Device & helper reads
        if (w->target_id == "atari2600.riot_6532") {
            uint8_t v = riot.read(static_cast<uint16_t>(addr - w->base));
            record_trace(now_ns, master, w->target_id, "read_io", pc, addr, v, 1, waits_out, "RIOT_SWCHA");
            return v;
        }
        if (w->target_id == "atari2600.tia_co10444") {
            return tia.read(static_cast<uint16_t>(addr - w->base));
        }
        if (w->target_id == "board.bridge_2600_to_m68k") {
            uint64_t rel = addr - w->base;
            if (master == cpu_6507_id) {
                if (rel == 1) return latch_2600_to_m68k.ready ? 0x01 : 0x00;
                if (rel == 2) return latch_2600_to_m68k.seq;
                return latch_2600_to_m68k.data;
            } else {
                // 68000 odd byte lanes: +1 data, +3 status (bit0=ready, bits7..4=seq&0xF), +5 ack
                if (rel == 1) {
                    ++latch_2600_to_m68k.reads_by_m68k;
                    uint8_t v = latch_2600_to_m68k.data;
                    record_trace(now_ns, master, w->target_id, "latch_read_data", pc, addr, v, 1, waits_out,
                                 "seq=" + std::to_string(latch_2600_to_m68k.seq));
                    return v;
                }
                if (rel == 3) {
                    uint8_t st = static_cast<uint8_t>((latch_2600_to_m68k.ready ? 1 : 0) |
                                                      ((latch_2600_to_m68k.seq & 0x0F) << 4));
                    return st;
                }
                return 0;
            }
        }
        if (w->target_id == "snes.cpu_spc700") {
            ++spc_bridge_transactions;
            unsigned port = static_cast<unsigned>(((addr - w->base) >> 1) & 3);
            uint8_t v = spc700.host_read_port(port);
            record_trace(now_ns, master, w->target_id, "spc_port_read", pc, addr, v, 1, waits_out,
                         "port=" + std::to_string(port));
            return v;
        }
        if (w->target_id == "genesis.vdp_315_5313") {
            uint64_t rel = addr - w->base;
            return (rel >= 4 && rel < 8) ? vdp.read_ctrl16() : vdp.read_data16();
        }
        if (w->target_id == "board.sh4_reset_ctrl") {
            return sh4.reset_held ? 0u : 1u;
        }
        if (w->target_id == "dreamcast.tmu0") {
            ++tmu0_reads;
            return static_cast<uint32_t>(now_ns / 1000ULL);
        }
        if (w->target_id == "board.bridge_m68k_to_z80") {
            if (master == z80_id) {
                ++mbox_m68k_to_z80.dev_reads;
                return mbox_m68k_to_z80.host_to_dev;
            }
            ++mbox_m68k_to_z80.host_reads;
            return mbox_m68k_to_z80.dev_to_host;
        }
        if (w->target_id == "board.bridge_m68k_to_nes") {
            if (master == cpu_nes_id) {
                ++mbox_m68k_to_nes.dev_reads;
                return mbox_m68k_to_nes.host_to_dev;
            }
            ++mbox_m68k_to_nes.host_reads;
            return mbox_m68k_to_nes.dev_to_host;
        }
        if (w->target_id == "nes.apu_2a03") {
            return ((addr - w->base) == 0x15) ? nes_apu.read_status() : 0u;
        }
        if (w->target_id == "genesis.fm_ym2612") {
            return 0u;
        }
        if (w->target_id == "genesis.psg_sn76489") {
            return 0xFFu;
        }
        if (extra_mailboxes.count(w->target_id)) {
            auto &mb = extra_mailboxes[w->target_id];
            if (master == m68k_id) { ++mb.host_reads; return mb.dev_to_host; }
            ++mb.dev_reads;
            return mb.host_to_dev;
        }
        if (extra_psgs.count(w->target_id)) return 0xFFu;
        if (gb_apus.count(w->target_id)) return gb_apus[w->target_id].read(static_cast<uint16_t>(addr));
        if (pokeys.count(w->target_id)) return 0xFFu;
        if (pwms.count(w->target_id)) return 0u;
        if (ps1_spus.count(w->target_id)) return 0u;
        if (ay_psgs.count(w->target_id) || wave_psgs.count(w->target_id) ||
            mikey_audios.count(w->target_id) || o2_audios.count(w->target_id) ||
            dsp_audios.count(w->target_id) || extra_tias.count(w->target_id) ||
            vrc6_audios.count(w->target_id) || opll_audios.count(w->target_id) ||
            dpc_audios.count(w->target_id)) return 0u;
        if (coproc_addons.count(w->target_id)) {
            return coproc_addons[w->target_id].read(static_cast<uint32_t>(addr - w->base), width);
        }
        if (bank_selectors.count(w->target_id)) {
            uint32_t sel = bank_selectors[w->target_id];
            if (width == 1) {
                return ((addr - w->base) & 1) ? ((sel >> 8) & 0xFF) : (sel & 0xFF);
            }
            return sel & 0xFFFF;
        }

        trigger_fault("unimplemented_device_read", master, w->target_id, w->via_id, "read",
                      "target device backend not implemented", pc, addr, width, now_ns);
        return 0;
    }

    void bus_write(const std::string &master, uint32_t addr, uint8_t width, uint32_t val, bool big_endian, uint32_t &waits_out) {
        waits_out = 0;
        const uint64_t now_ns = current_master_ns(master);
        const uint32_t pc = current_master_pc(master);
        const AddrWindow *w = find_window(master, addr, width);
        if (!w) {
            trigger_fault("unmapped_bus_write", master, "unmapped", master + "->unmapped", "write",
                          "no decoded window covers address", pc, addr, width, now_ns);
            return;
        }
        if (!w->allow_write) {
            trigger_fault("write_to_readonly", master, w->target_id, w->via_id, "write",
                          "write rejected by read-only window (no state mutated)", pc, addr, width, now_ns);
            return;
        }
        uint8_t wbit = width == 1 ? 1 : (width == 2 ? 2 : 4);
        if ((w->width_mask & wbit) == 0) {
            trigger_fault("illegal_access_width", master, w->target_id, w->via_id, "write",
                          "write width forbidden by bridge/device contract (no side effect)", pc, addr, width, now_ns);
            return;
        }
        if (w->byte_lane == "odd" && (addr & 1) == 0) {
            trigger_fault("illegal_byte_lane", master, w->target_id, w->via_id, "write",
                          "even address written on odd-byte-lane bridge (no side effect)", pc, addr, width, now_ns);
            return;
        }
        if (w->byte_lane == "even" && (addr & 1) != 0) {
            trigger_fault("illegal_byte_lane", master, w->target_id, w->via_id, "write",
                          "odd address written on even-byte-lane bridge (no side effect)", pc, addr, width, now_ns);
            return;
        }

        waits_out = w->wait_states;
        if (w->via_id == "board.addr_decoder_m68k") ++decoder_transactions;

        if (w->bank_count > 0 && w->bank_size > 0) {
            uint32_t sel = bank_selectors.count(w->via_id) ? bank_selectors[w->via_id] : 0;
            if (sel >= w->bank_count) {
                trigger_fault("bank_out_of_range", master, w->target_id, w->via_id, "write",
                              "selected bank index exceeds usable bank_count", pc, addr, width, now_ns);
                return;
            }
        }

        // Physical memory bank write
        auto bit = banks.find(w->target_id);
        if (bit != banks.end()) {
            MemoryBank &b = bit->second;
            if (b.read_only) {
                trigger_fault("write_to_rom", master, b.instance_id, w->via_id, "write",
                              "cannot write to read-only ROM bank", pc, addr, width, now_ns);
                return;
            }
            uint64_t off = resolve_bank_offset(*w, addr);
            if (off + width > b.usable_bytes) {
                trigger_fault("memory_cap_fault", master, b.instance_id, w->via_id, "write",
                              "write exceeds physical bank usable_bytes", pc, addr, width, now_ns);
                return;
            }
            mark_bank_write(b, off, width);
            if (big_endian) {
                for (uint8_t i = 0; i < width; ++i) {
                    b.data[static_cast<size_t>(off + i)] = static_cast<uint8_t>((val >> ((width - 1 - i) * 8)) & 0xFF);
                }
            } else {
                for (uint8_t i = 0; i < width; ++i) {
                    b.data[static_cast<size_t>(off + i)] = static_cast<uint8_t>((val >> (i * 8)) & 0xFF);
                }
            }
            return;
        }

        // Device & helper writes
        if (w->target_id == "atari2600.riot_6532") {
            riot.write(static_cast<uint16_t>(addr - w->base), static_cast<uint8_t>(val));
            return;
        }
        if (w->target_id == "atari2600.tia_co10444") {
            uint16_t reg = static_cast<uint16_t>(addr - w->base);
            tia.write(reg, static_cast<uint8_t>(val));
            if ((reg & 0x3F) >= 0x15 && (reg & 0x3F) <= 0x1A) {
                record_trace(now_ns, master, "atari2600.tia_audio", "tia_audio_write", pc, addr, val & 0xFF, 1, waits_out);
            } else if ((reg & 0x3F) == 0x02) {
                record_trace(now_ns, master, "atari2600.tia_co10444", "tia_wsync", pc, addr, val & 0xFF, 1, waits_out,
                             "line=" + std::to_string(tia.scanlines_rendered));
            }
            return;
        }
        if (w->target_id == "board.bridge_2600_to_m68k") {
            uint64_t rel = addr - w->base;
            if (master == cpu_6507_id) {
                if (rel == 0) {
                    if (latch_2600_to_m68k.ready) {
                        ++latch_2600_to_m68k.backpressure_stalls;
                        return; // Prevent overwrite until 68000 acknowledges!
                    }
                    latch_2600_to_m68k.data = static_cast<uint8_t>(val & 0xFF);
                    latch_2600_to_m68k.seq = static_cast<uint8_t>(latch_2600_to_m68k.seq + 1);
                    latch_2600_to_m68k.ready = true;
                    ++latch_2600_to_m68k.writes_from_2600;
                    record_trace(now_ns, master, w->target_id, "latch_write_data", pc, addr, val & 0xFF, 1, waits_out,
                                 "seq=" + std::to_string(latch_2600_to_m68k.seq));
                }
            } else {
                // 68000 ack at odd offset +5
                if (rel == 5) {
                    latch_2600_to_m68k.ready = false;
                    ++latch_2600_to_m68k.acks_by_m68k;
                    record_trace(now_ns, master, w->target_id, "latch_ack", pc, addr, val & 0xFF, 1, waits_out,
                                 "seq=" + std::to_string(latch_2600_to_m68k.seq));
                }
            }
            return;
        }
        if (w->target_id == "snes.cpu_spc700") {
            ++spc_bridge_transactions;
            unsigned port = static_cast<unsigned>(((addr - w->base) >> 1) & 3);
            spc700.host_write_port(port, static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "spc_port_write", pc, addr, val & 0xFF, 1, waits_out,
                         "port=" + std::to_string(port));
            return;
        }
        if (w->target_id == "genesis.vdp_315_5313") {
            uint64_t rel = addr - w->base;
            if (rel < 4) {
                uint8_t mode = vdp.cmd_code & 0x0F;
                uint16_t pre_addr = vdp.cmd_addr;
                if (width == 4) {
                    vdp.write_data16(static_cast<uint16_t>((val >> 16) & 0xFFFF));
                    vdp.write_data16(static_cast<uint16_t>(val & 0xFFFF));
                } else {
                    vdp.write_data16(static_cast<uint16_t>(val & 0xFFFF));
                }
                if (mode == 0x01 && banks.count("genesis.vram_64k")) mark_bank_write(banks["genesis.vram_64k"], pre_addr, width);
                if (mode == 0x03 && banks.count("genesis.cram_128b")) mark_bank_write(banks["genesis.cram_128b"], pre_addr & 0x7E, width);
                record_trace(now_ns, master, w->target_id, "vdp_data_write", pc, addr, val, width, waits_out);
            } else if (rel < 8) {
                if (width == 4) {
                    vdp.write_ctrl16(static_cast<uint16_t>((val >> 16) & 0xFFFF));
                    vdp.write_ctrl16(static_cast<uint16_t>(val & 0xFFFF));
                } else {
                    vdp.write_ctrl16(static_cast<uint16_t>(val & 0xFFFF));
                }
                record_trace(now_ns, master, w->target_id, "vdp_ctrl_write", pc, addr, val, width, waits_out);
            }
            return;
        }
        if (w->target_id == "board.sh4_reset_ctrl") {
            if ((val & 1u) != 0 && sh4_active && sh4.reset_held) {
                __uint128_t target_cyc = (static_cast<__uint128_t>(now_ns) * sh4_clock.hz) / 1000000000ULL;
                sh4_clock.cycles = static_cast<uint64_t>(target_cyc);
                sh4.release_reset(sh4_entry_pc, sh4_init_sp);
                ++sh4_reset_releases;
                record_trace(now_ns, master, w->target_id, "sh4_reset_release", pc, addr, val & 0xFF, width, waits_out,
                             "entry_pc=" + std::to_string(sh4_entry_pc));
            } else if ((val & 1u) == 0 && sh4_active) {
                sh4.reset_held = true;
                record_trace(now_ns, master, w->target_id, "sh4_reset_hold", pc, addr, val & 0xFF, width, waits_out);
            }
            return;
        }
        if (w->target_id == "board.bridge_m68k_to_z80") {
            if (master == z80_id) {
                mbox_m68k_to_z80.dev_to_host = static_cast<uint8_t>(val & 0xFF);
                ++mbox_m68k_to_z80.dev_writes;
                record_trace(now_ns, master, w->target_id, "z80_mbox_ack", pc, addr, val & 0xFF, 1, waits_out);
            } else {
                mbox_m68k_to_z80.host_to_dev = static_cast<uint8_t>(val & 0xFF);
                ++mbox_m68k_to_z80.host_writes;
                record_trace(now_ns, master, w->target_id, "m68k_to_z80_cmd", pc, addr, val & 0xFF, 1, waits_out);
            }
            return;
        }
        if (w->target_id == "board.bridge_m68k_to_nes") {
            if (master == cpu_nes_id) {
                mbox_m68k_to_nes.dev_to_host = static_cast<uint8_t>(val & 0xFF);
                ++mbox_m68k_to_nes.dev_writes;
                record_trace(now_ns, master, w->target_id, "nes_mbox_ack", pc, addr, val & 0xFF, 1, waits_out);
            } else {
                mbox_m68k_to_nes.host_to_dev = static_cast<uint8_t>(val & 0xFF);
                ++mbox_m68k_to_nes.host_writes;
                record_trace(now_ns, master, w->target_id, "m68k_to_nes_cmd", pc, addr, val & 0xFF, 1, waits_out);
            }
            return;
        }
        if (w->target_id == "genesis.fm_ym2612") {
            uint8_t port = static_cast<uint8_t>((addr - w->base) & 3u);
            ym2612.write_port(port, static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "ym2612_write", pc, addr, val & 0xFF, 1, waits_out,
                         "port=" + std::to_string(port));
            return;
        }
        if (w->target_id == "genesis.psg_sn76489") {
            psg.write(static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "psg_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (w->target_id == "nes.apu_2a03") {
            uint16_t reg = static_cast<uint16_t>(0x4000u + ((addr - w->base) & 0x1Fu));
            nes_apu.write(reg, static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "nes_apu_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (extra_mailboxes.count(w->target_id)) {
            auto &mb = extra_mailboxes[w->target_id];
            if (master == m68k_id) {
                mb.host_to_dev = static_cast<uint8_t>(val & 0xFF);
                ++mb.host_writes;
                record_trace(now_ns, master, w->target_id, "m68k_mbox_cmd", pc, addr, val & 0xFF, width, waits_out);
            } else {
                mb.dev_to_host = static_cast<uint8_t>(val & 0xFF);
                ++mb.dev_writes;
                record_trace(now_ns, master, w->target_id, "worker_mbox_ack", pc, addr, val & 0xFF, width, waits_out);
            }
            return;
        }
        if (extra_psgs.count(w->target_id)) {
            extra_psgs[w->target_id].write(static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "psg_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (gb_apus.count(w->target_id)) {
            gb_apus[w->target_id].write(static_cast<uint16_t>(addr), static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "gb_apu_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (pokeys.count(w->target_id)) {
            pokeys[w->target_id].write(static_cast<uint8_t>(addr - w->base), static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "pokey_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (pwms.count(w->target_id)) {
            pwms[w->target_id].write16(static_cast<uint32_t>(addr - w->base), static_cast<uint16_t>(val & 0xFFFF));
            record_trace(now_ns, master, w->target_id, "pwm32x_write", pc, addr, val & 0xFFFF, width, waits_out);
            return;
        }
        if (ps1_spus.count(w->target_id)) {
            ps1_spus[w->target_id].write16(static_cast<uint32_t>(addr - w->base), static_cast<uint16_t>(val & 0xFFFF));
            record_trace(now_ns, master, w->target_id, "ps1_spu_write", pc, addr, val & 0xFFFF, width, waits_out);
            return;
        }
        if (ay_psgs.count(w->target_id)) {
            uint16_t reg = static_cast<uint16_t>(width == 2 ? ((addr - w->base) >> 1) : (addr - w->base));
            ay_psgs[w->target_id].write(reg, static_cast<uint16_t>(val));
            record_trace(now_ns, master, w->target_id, "ay_psg_write", pc, addr, val, width, waits_out);
            return;
        }
        if (wave_psgs.count(w->target_id)) {
            wave_psgs[w->target_id].write(static_cast<uint16_t>(addr - w->base), static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "wave_psg_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (mikey_audios.count(w->target_id)) {
            mikey_audios[w->target_id].write(static_cast<uint16_t>(addr - w->base), static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "mikey_audio_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (o2_audios.count(w->target_id)) {
            o2_audios[w->target_id].write(static_cast<uint16_t>(addr - w->base), static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "o2_audio_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (dsp_audios.count(w->target_id)) {
            dsp_audios[w->target_id].write(static_cast<uint32_t>(addr - w->base), val, width);
            record_trace(now_ns, master, w->target_id, "dsp_audio_write", pc, addr, val, width, waits_out);
            return;
        }
        if (extra_tias.count(w->target_id)) {
            extra_tias[w->target_id].write(static_cast<uint16_t>(addr - w->base), static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "tia_audio_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (coproc_addons.count(w->target_id)) {
            coproc_addons[w->target_id].write(static_cast<uint32_t>(addr - w->base), val, width);
            record_trace(now_ns, master, w->target_id, "addon_coproc_write", pc, addr, val, width, waits_out);
            return;
        }
        if (vrc6_audios.count(w->target_id)) {
            vrc6_audios[w->target_id].write(static_cast<uint16_t>(addr - w->base), static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "vrc6_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (opll_audios.count(w->target_id)) {
            opll_audios[w->target_id].write(static_cast<uint8_t>(addr - w->base), static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "opll_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (dpc_audios.count(w->target_id)) {
            dpc_audios[w->target_id].write(static_cast<uint8_t>(addr - w->base), static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "dpc_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (bank_selectors.count(w->target_id)) {
            ++bank_selector_writes;
            uint32_t &sel = bank_selectors[w->target_id];
            if (width == 1) {
                uint64_t rel = addr - w->base;
                if ((rel & 1) == 0) sel = (sel & 0xFF00u) | (val & 0xFFu);
                else sel = (sel & 0x00FFu) | ((val & 0x07u) << 8); // 11-bit selector for NES+Dreamcast 16MiB!
            } else {
                sel = val & 0xFFFFu;
            }
            record_trace(now_ns, master, w->target_id, "bank_select", pc, addr, sel, width, waits_out);
            return;
        }

        trigger_fault("unimplemented_device_write", master, w->target_id, w->via_id, "write",
                      "target device backend not implemented", pc, addr, width, now_ns);
    }

    bool load_images(const std::string &images_manifest_path, std::string &err) {
        std::string text;
        if (!read_text_file(images_manifest_path, text, err)) return false;
        JsonValue man;
        if (!parse_json(text, man, err)) return false;

        // Enforce strict lock hash binding before loading or executing a single instruction!
        const std::string bound = man.at("board_lock_sha256").as_string();
        if (bound != lock_sha256) {
            err = "board_lock_sha256 mismatch: image manifest targets '" + bound +
                  "' but locked board is '" + lock_sha256 + "'";
            return false;
        }

        fs::path base_dir = fs::path(images_manifest_path).parent_path();
        for (const auto &img : man.at("images").as_array()) {
            const std::string target = img.at("target_id").as_string();
            const std::string rel_path = img.at("path").as_string();
            uint64_t offset = img.at("offset").as_u64(0);
            auto bit = banks.find(target);
            if (bit == banks.end()) {
                err = "image manifest targets unknown or disabled bank: " + target;
                return false;
            }
            fs::path img_path = fs::path(rel_path).is_absolute() ? fs::path(rel_path) : (base_dir / rel_path);
            std::ifstream in(img_path, std::ios::binary);
            if (!in) {
                err = "cannot open guest image: " + img_path.string();
                return false;
            }
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (bytes.empty()) {
                err = "guest image is empty/truncated: " + img_path.string();
                return false;
            }
            MemoryBank &bank = bit->second;
            if (offset + bytes.size() > bank.usable_bytes) {
                err = "guest image '" + rel_path + "' (" + std::to_string(bytes.size()) +
                      " bytes at offset " + std::to_string(offset) + ") exceeds bank '" + target +
                      "' usable_bytes (" + std::to_string(bank.usable_bytes) + ")";
                return false;
            }
            if (img.has("min_bytes") && bytes.size() < img.at("min_bytes").as_u64(0)) {
                err = "guest image '" + rel_path + "' is truncated below declared min_bytes";
                return false;
            }
            std::copy(bytes.begin(), bytes.end(), bank.data.begin() + static_cast<ptrdiff_t>(offset));
            loaded_image_hashes[target] = Sha256::hex(bytes.data(), bytes.size());

            // Activate the master owning this boot image
            if (target == "genesis.boot_rom_128k" && !m68k_id.empty()) {
                if (bytes.size() < 8) {
                    err = "68000 boot ROM image truncated below 8-byte reset vector table";
                    return false;
                }
                uint32_t init_sp = (static_cast<uint32_t>(bank.data[0]) << 24) |
                                   (static_cast<uint32_t>(bank.data[1]) << 16) |
                                   (static_cast<uint32_t>(bank.data[2]) << 8) |
                                   static_cast<uint32_t>(bank.data[3]);
                uint32_t init_pc = (static_cast<uint32_t>(bank.data[4]) << 24) |
                                   (static_cast<uint32_t>(bank.data[5]) << 16) |
                                   (static_cast<uint32_t>(bank.data[6]) << 8) |
                                   static_cast<uint32_t>(bank.data[7]);
                if ((init_pc & 1) != 0) {
                    err = "invalid 68000 reset vector: unaligned initial PC";
                    return false;
                }
                const AddrWindow *pc_win = find_window(m68k_id, init_pc, 2);
                if (!pc_win || !pc_win->allow_exec || init_pc >= bytes.size()) {
                    err = "invalid 68000 reset vector: initial PC outside loaded executable boot ROM";
                    return false;
                }
                // Check SP points to top of reachable writable RAM (init_sp - 4 must be writable).
                const AddrWindow *sp_win = (init_sp >= 4) ? find_window(m68k_id, init_sp - 4, 4) : nullptr;
                if (!sp_win || !sp_win->allow_write) {
                    err = "invalid 68000 reset vector: initial SP outside writable RAM";
                    return false;
                }
                m68k = std::make_unique<BoardM68k>(*this, m68k_id);
                m68k->reset_cpu();
                m68k_active = true;
            } else if (target == "atari2600.boot_rom_4k" && !cpu_6507_id.empty()) {
                cpu_6507.addr_mask = 0x1FFF;
                cpu_6507.bus_read = [this](uint16_t a) -> uint8_t {
                    uint32_t w = 0;
                    uint8_t v = static_cast<uint8_t>(bus_read(cpu_6507_id, a, 1, false, w));
                    cpu_6507_clock.cycles += w;
                    if (fault.active) {
                        cpu_6507.faulted = true;
                        cpu_6507.fault_reason = fault.code.c_str();
                        cpu_6507.fault_address = a;
                    }
                    return v;
                };
                cpu_6507.bus_write = [this](uint16_t a, uint8_t v) {
                    uint32_t w = 0;
                    bus_write(cpu_6507_id, a, 1, v, false, w);
                    cpu_6507_clock.cycles += w;
                    if (fault.active) {
                        cpu_6507.faulted = true;
                        cpu_6507.fault_reason = fault.code.c_str();
                        cpu_6507.fault_address = a;
                    }
                };
                cpu_6507.reset();
                cpu_6507_active = true;
            } else if (target == "nes.boot_rom_32k" && !cpu_nes_id.empty()) {
                cpu_nes.addr_mask = 0xFFFF;
                cpu_nes.bus_read = [this](uint16_t a) -> uint8_t {
                    uint32_t w = 0;
                    uint8_t v = static_cast<uint8_t>(bus_read(cpu_nes_id, a, 1, false, w));
                    cpu_nes_clock.cycles += w;
                    if (fault.active) {
                        cpu_nes.faulted = true;
                        cpu_nes.fault_reason = fault.code.c_str();
                        cpu_nes.fault_address = a;
                    }
                    return v;
                };
                cpu_nes.bus_write = [this](uint16_t a, uint8_t v) {
                    uint32_t w = 0;
                    bus_write(cpu_nes_id, a, 1, v, false, w);
                    cpu_nes_clock.cycles += w;
                    if (fault.active) {
                        cpu_nes.faulted = true;
                        cpu_nes.fault_reason = fault.code.c_str();
                        cpu_nes.fault_address = a;
                    }
                };
                cpu_nes.reset();
                cpu_nes_active = true;
                if (nes_apu_present && find_window(cpu_nes_id, 0x4015, 1) != nullptr) {
                    nes_apu.capture();
                    nes_apu_active = true;
                }
            } else if (target == "snes.aram_64k" && !spc700_id.empty()) {
                uint16_t entry = static_cast<uint16_t>(img.at("entry_pc").as_u64(0x0200));
                spc700.reset(bank.data.data(), entry);
                spc700_active = true;
            } else if (target == "dreamcast.main_ram_16m" && img.has("sh4_entry") && !sh4_id.empty()) {
                sh4_entry_pc = static_cast<uint32_t>(img.at("sh4_entry").as_u64(0x0C000000));
                sh4_init_sp = static_cast<uint32_t>(img.at("sh4_sp").as_u64(0x0CFFF000));
                bool auto_start = img.at("auto_start").as_bool(false);
                sh4.read8 = [this](uint32_t a) -> uint8_t {
                    uint32_t w = 0;
                    uint8_t v = static_cast<uint8_t>(bus_read(sh4_id, a, 1, false, w));
                    sh4_clock.cycles += w;
                    if (fault.active) { sh4.faulted = true; sh4.fault_reason = fault.code.c_str(); }
                    return v;
                };
                sh4.read16 = [this](uint32_t a) -> uint16_t {
                    uint32_t w = 0;
                    uint16_t v = static_cast<uint16_t>(bus_read(sh4_id, a, 2, false, w));
                    sh4_clock.cycles += w;
                    if (fault.active) { sh4.faulted = true; sh4.fault_reason = fault.code.c_str(); }
                    return v;
                };
                sh4.read32 = [this](uint32_t a) -> uint32_t {
                    uint32_t w = 0;
                    uint32_t v = bus_read(sh4_id, a, 4, false, w);
                    sh4_clock.cycles += w;
                    if (fault.active) { sh4.faulted = true; sh4.fault_reason = fault.code.c_str(); }
                    return v;
                };
                sh4.write8 = [this](uint32_t a, uint8_t v) {
                    uint32_t w = 0;
                    bus_write(sh4_id, a, 1, v, false, w);
                    sh4_clock.cycles += w;
                    if (fault.active) { sh4.faulted = true; sh4.fault_reason = fault.code.c_str(); }
                };
                sh4.write16 = [this](uint32_t a, uint16_t v) {
                    uint32_t w = 0;
                    bus_write(sh4_id, a, 2, v, false, w);
                    sh4_clock.cycles += w;
                    if (fault.active) { sh4.faulted = true; sh4.fault_reason = fault.code.c_str(); }
                };
                sh4.write32 = [this](uint32_t a, uint32_t v) {
                    uint32_t w = 0;
                    bus_write(sh4_id, a, 4, v, false, w);
                    sh4_clock.cycles += w;
                    if (fault.active) { sh4.faulted = true; sh4.fault_reason = fault.code.c_str(); }
                };
                sh4.reset(sh4_entry_pc, sh4_init_sp, !auto_start);
                sh4_active = true;
            } else if (target == "genesis.z80_sram_8k" && img.has("entry_pc") && !z80_id.empty()) {
                uint16_t entry = static_cast<uint16_t>(img.at("entry_pc").as_u64(0x0000));
                z80.mem_read = [this](uint16_t a) -> uint8_t {
                    uint32_t w = 0;
                    uint8_t v = static_cast<uint8_t>(bus_read(z80_id, a, 1, false, w));
                    z80_clock.cycles += w;
                    if (fault.active) { z80.faulted = true; z80.fault_reason = fault.code.c_str(); }
                    return v;
                };
                z80.mem_write = [this](uint16_t a, uint8_t v) {
                    uint32_t w = 0;
                    bus_write(z80_id, a, 1, v, false, w);
                    z80_clock.cycles += w;
                    if (fault.active) { z80.faulted = true; z80.fault_reason = fault.code.c_str(); }
                };
                z80.reset(entry, 0x1FF0);
                z80_active = true;
            }
            if (img.has("cpu_id")) {
                const std::string cid = img.at("cpu_id").as_string();
                auto it = extra_cpus.find(cid);
                if (it == extra_cpus.end()) {
                    err = "image manifest references unknown extra cpu_id: " + cid;
                    return false;
                }
                ExtraCpu *ec = it->second.get();
                uint32_t entry = static_cast<uint32_t>(img.at("entry_pc").as_u64(0));
                uint32_t sp = static_cast<uint32_t>(img.at("init_sp").as_u64(0));
                if (img.has("paired_audio_id")) {
                    ec->paired_audio_id = img.at("paired_audio_id").as_string();
                }
                if (img.has("extra_audio_ids") && img.at("extra_audio_ids").is_array()) {
                    for (const auto &aid : img.at("extra_audio_ids").as_array()) {
                        ec->extra_audio_ids.push_back(aid.as_string());
                    }
                }
                if (ec->mips) {
                    bool be = ec->big_endian;
                    ec->mips->read8 = [this, ec, be](uint32_t a) -> uint8_t {
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->mips->faulted = true; ec->mips->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->mips->read16 = [this, ec, be](uint32_t a) -> uint16_t {
                        uint32_t w = 0; uint16_t v = static_cast<uint16_t>(bus_read(ec->instance_id, a, 2, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->mips->faulted = true; ec->mips->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->mips->read32 = [this, ec, be](uint32_t a) -> uint32_t {
                        uint32_t w = 0; uint32_t v = bus_read(ec->instance_id, a, 4, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->mips->faulted = true; ec->mips->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->mips->write8 = [this, ec, be](uint32_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->mips->faulted = true; ec->mips->fault_reason = fault.code.c_str(); }
                    };
                    ec->mips->write16 = [this, ec, be](uint32_t a, uint16_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 2, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->mips->faulted = true; ec->mips->fault_reason = fault.code.c_str(); }
                    };
                    ec->mips->write32 = [this, ec, be](uint32_t a, uint32_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 4, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->mips->faulted = true; ec->mips->fault_reason = fault.code.c_str(); }
                    };
                    ec->mips->reset(entry, sp, be);
                    ec->active = true;
                } else if (ec->sh) {
                    bool be = ec->big_endian;
                    ec->sh->read8 = [this, ec, be](uint32_t a) -> uint8_t {
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->sh->faulted = true; ec->sh->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->sh->read16 = [this, ec, be](uint32_t a) -> uint16_t {
                        uint32_t w = 0; uint16_t v = static_cast<uint16_t>(bus_read(ec->instance_id, a, 2, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->sh->faulted = true; ec->sh->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->sh->read32 = [this, ec, be](uint32_t a) -> uint32_t {
                        uint32_t w = 0; uint32_t v = bus_read(ec->instance_id, a, 4, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->sh->faulted = true; ec->sh->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->sh->write8 = [this, ec, be](uint32_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->sh->faulted = true; ec->sh->fault_reason = fault.code.c_str(); }
                    };
                    ec->sh->write16 = [this, ec, be](uint32_t a, uint16_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 2, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->sh->faulted = true; ec->sh->fault_reason = fault.code.c_str(); }
                    };
                    ec->sh->write32 = [this, ec, be](uint32_t a, uint32_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 4, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->sh->faulted = true; ec->sh->fault_reason = fault.code.c_str(); }
                    };
                    ec->sh->reset(entry, sp, /*hold_in_reset=*/false);
                    ec->active = true;
                } else if (ec->z80) {
                    ec->z80->mem_read = [this, ec](uint16_t a) -> uint8_t {
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->z80->faulted = true; ec->z80->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->z80->mem_write = [this, ec](uint16_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->z80->faulted = true; ec->z80->fault_reason = fault.code.c_str(); }
                    };
                    ec->z80->reset(static_cast<uint16_t>(entry), static_cast<uint16_t>(sp ? sp : 0x1FF0));
                    ec->active = true;
                } else if (ec->lr35902) {
                    ec->lr35902->mem_read = [this, ec](uint16_t a) -> uint8_t {
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->lr35902->faulted = true; ec->lr35902->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->lr35902->mem_write = [this, ec](uint16_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->lr35902->faulted = true; ec->lr35902->fault_reason = fault.code.c_str(); }
                    };
                    ec->lr35902->reset(static_cast<uint16_t>(entry), static_cast<uint16_t>(sp ? sp : 0xDFF0));
                    ec->active = true;
                } else if (ec->c6502) {
                    ec->c6502->addr_mask = 0xFFFF;
                    ec->c6502->bus_read = [this, ec](uint16_t a) -> uint8_t {
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->c6502->faulted = true; ec->c6502->fault_reason = fault.code.c_str(); ec->c6502->fault_address = a; } return v;
                    };
                    ec->c6502->bus_write = [this, ec](uint16_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->c6502->faulted = true; ec->c6502->fault_reason = fault.code.c_str(); ec->c6502->fault_address = a; }
                    };
                    if (entry != 0) {
                        ec->c6502->reset();
                        ec->c6502->pc = static_cast<uint16_t>(entry);
                        ec->c6502->instruction_pc = ec->c6502->pc;
                        ec->c6502->faulted = false;
                        fault.active = false;
                    } else {
                        ec->c6502->reset();
                    }
                    ec->active = true;
                } else if (ec->backend_kind == "m68000_moira") {
                    ec->m68k = std::make_unique<BoardM68k>(*this, ec->instance_id);
                    ec->m68k->reset_cpu();
                    ec->active = true;
                } else if (ec->arm) {
                    bool be = ec->big_endian;
                    ec->arm->read8 = [this, ec, be](uint32_t a) -> uint8_t {
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->arm->read16 = [this, ec, be](uint32_t a) -> uint16_t {
                        uint32_t w = 0; uint16_t v = static_cast<uint16_t>(bus_read(ec->instance_id, a, 2, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->arm->read32 = [this, ec, be](uint32_t a) -> uint32_t {
                        uint32_t w = 0; uint32_t v = bus_read(ec->instance_id, a, 4, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->arm->write8 = [this, ec, be](uint32_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); }
                    };
                    ec->arm->write16 = [this, ec, be](uint32_t a, uint16_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 2, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); }
                    };
                    ec->arm->write32 = [this, ec, be](uint32_t a, uint32_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 4, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); }
                    };
                    ec->arm->reset(entry, sp, be);
                    ec->active = true;
                } else if (ec->v30mz) {
                    ec->v30mz->mem_read = [this, ec](uint32_t a) -> uint8_t {
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->v30mz->faulted = true; ec->v30mz->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->v30mz->mem_write = [this, ec](uint32_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->v30mz->faulted = true; ec->v30mz->fault_reason = fault.code.c_str(); }
                    };
                    ec->v30mz->reset(static_cast<uint16_t>(entry), static_cast<uint16_t>(sp ? sp : 0x3FF0));
                    ec->active = true;
                } else if (ec->c8048) {
                    ec->c8048->mem_read = [this, ec](uint16_t a) -> uint8_t {
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->c8048->faulted = true; ec->c8048->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->c8048->mem_write = [this, ec](uint16_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->c8048->faulted = true; ec->c8048->fault_reason = fault.code.c_str(); }
                    };
                    ec->c8048->reset(static_cast<uint16_t>(entry));
                    ec->active = true;
                } else if (ec->cp1610) {
                    ec->cp1610->read16 = [this, ec](uint16_t a) -> uint16_t {
                        uint32_t w = 0; uint16_t v = static_cast<uint16_t>(bus_read(ec->instance_id, a * 2u, 2, true, w));
                        ec->clock.cycles += w; if (fault.active) { ec->cp1610->faulted = true; ec->cp1610->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->cp1610->write16 = [this, ec](uint16_t a, uint16_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a * 2u, 2, v, true, w);
                        ec->clock.cycles += w; if (fault.active) { ec->cp1610->faulted = true; ec->cp1610->fault_reason = fault.code.c_str(); }
                    };
                    ec->cp1610->reset(static_cast<uint16_t>(entry));
                    ec->active = true;
                } else if (ec->tlcs900h) {
                    ec->tlcs900h->read8 = [this, ec](uint32_t a) -> uint8_t {
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->tlcs900h->faulted = true; ec->tlcs900h->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->tlcs900h->write8 = [this, ec](uint32_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->tlcs900h->faulted = true; ec->tlcs900h->fault_reason = fault.code.c_str(); }
                    };
                    ec->tlcs900h->reset(entry);
                    ec->active = true;
                } else if (ec->superfx) {
                    ec->superfx->read8 = [this, ec](uint32_t a) -> uint8_t {
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->superfx->faulted = true; ec->superfx->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->superfx->write8 = [this, ec](uint32_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->superfx->faulted = true; ec->superfx->fault_reason = fault.code.c_str(); }
                    };
                    ec->superfx->reset(static_cast<uint16_t>(entry));
                    ec->active = true;
                }
            }
        }
        return true;
    }

    bool load_inputs(const std::string &path, std::string &err) {
        std::string text;
        if (!read_text_file(path, text, err)) return false;
        JsonValue doc;
        if (!parse_json(text, doc, err)) return false;
        for (const auto &ev : doc.at("events").as_array()) {
            InputEvent ie;
            ie.time_ns = ev.at("time_ns").as_u64(0);
            ie.device_id = ev.at("device_id").as_string();
            ie.pin = ev.at("pin").as_string();
            ie.value = static_cast<uint8_t>(ev.at("value").as_u64(0xFF) & 0xFF);
            inputs.push_back(std::move(ie));
        }
        std::stable_sort(inputs.begin(), inputs.end(),
                         [](const InputEvent &a, const InputEvent &b) { return a.time_ns < b.time_ns; });
        return true;
    }

    bool apply_overlay(const std::string &spec, std::string &err) {
        auto c1 = spec.find(':');
        auto c2 = (c1 == std::string::npos) ? std::string::npos : spec.find(':', c1 + 1);
        if (c1 == std::string::npos || c2 == std::string::npos) {
            err = "invalid --overlay format; expected BANK_ID:OFFSET:HEX";
            return false;
        }
        std::string bank_id = spec.substr(0, c1);
        std::string off_str = spec.substr(c1 + 1, c2 - c1 - 1);
        std::string hex_str = spec.substr(c2 + 1);
        auto bit = banks.find(bank_id);
        if (bit == banks.end()) {
            err = "overlay references unknown bank: " + bank_id;
            return false;
        }
        uint64_t off = 0;
        try {
            off = std::stoull(off_str, nullptr, 0);
        } catch (...) {
            err = "invalid overlay offset: " + off_str;
            return false;
        }
        std::vector<uint8_t> bytes;
        if (!hex_to_bytes(hex_str, bytes)) {
            err = "invalid overlay hex bytes: " + hex_str;
            return false;
        }
        MemoryBank &b = bit->second;
        if (off + bytes.size() > b.usable_bytes) {
            err = "overlay exceeds bank usable_bytes";
            return false;
        }
        std::copy(bytes.begin(), bytes.end(), b.data.begin() + static_cast<ptrdiff_t>(off));
        return true;
    }

    void deliver_due_inputs(uint64_t now_ns) {
        while (next_input < inputs.size() && inputs[next_input].time_ns <= now_ns) {
            auto &ev = inputs[next_input++];
            if (ev.device_id == "atari2600.riot_6532" && ev.pin == "swcha") {
                riot.swcha_input = ev.value;
                ev.delivered = true;
                record_trace(now_ns, "harness_input", ev.device_id, "pin_set", 0, 0x0280, ev.value, 1, 0, "SWCHA");
            }
        }
    }

    std::vector<uint8_t> render_composited_rgb() {
        auto vdp_rgb = vdp.render_rgb24();
        bool has_sh4_vram = sh4_active && banks.count("dreamcast.vram_8m") &&
                            banks["dreamcast.vram_8m"].write_count > 0;
        if (!has_sh4_vram) {
            return BoardCompositor::composite(vdp_rgb, tia.hud_rgb);
        }
        constexpr size_t kSh4Bytes = 320u * 176u * 3u;
        constexpr size_t kHudOff = 176u * 320u * 3u;
        constexpr size_t kHudLen = 48u * 320u * 3u;
        const auto &vram = banks["dreamcast.vram_8m"].data;
        std::vector<uint8_t> comp_rgb(BoardCompositor::kWidth * BoardCompositor::kHeight * 3, 0);
        std::copy(vram.begin(), vram.begin() + static_cast<ptrdiff_t>(kSh4Bytes), comp_rgb.begin());
        std::copy(vdp_rgb.begin() + static_cast<ptrdiff_t>(kHudOff),
                  vdp_rgb.begin() + static_cast<ptrdiff_t>(kHudOff + kHudLen),
                  comp_rgb.begin() + static_cast<ptrdiff_t>(kHudOff));
        std::copy(tia.hud_rgb.begin(), tia.hud_rgb.end(),
                  comp_rgb.begin() + static_cast<ptrdiff_t>(224u * 320u * 3u));
        return comp_rgb;
    }

    void maybe_capture_video_frame(uint64_t now_ns) {
        if (video_capture_fps == 0 || video_frames_dir.empty()) return;
        const uint64_t step_ns = 1000000000ULL / video_capture_fps;
        while (now_ns >= next_video_capture_ns && captured_video_frames < 1200) {
            char name[32];
            std::snprintf(name, sizeof(name), "frame_%04u.ppm", captured_video_frames++);
            auto comp_rgb = render_composited_rgb();
            std::string dummy_sha;
            write_ppm_file(video_frames_dir / name, BoardCompositor::kWidth, BoardCompositor::kHeight, comp_rgb, dummy_sha);
            next_video_capture_ns += step_ns;
        }
    }

    // Deterministic exact rational multi-clock execution loop.
    std::string run(uint64_t max_ticks, uint32_t timeout_ms) {
        const auto start = std::chrono::steady_clock::now();
        for (uint64_t step = 0; step < max_ticks; ++step) {
            if ((step & 0x3FF) == 0) {
                auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start).count();
                if (elapsed_ms >= static_cast<int64_t>(timeout_ms)) {
                    return "timeout";
                }
            }

            // Pick the active master with the smallest exact rational guest time (deterministic tie-break order).
            int chosen = -1; // 0=m68k, 1=6507, 2=spc700, 3=nes
            RationalClock best{0, 1};
            auto consider = [&](int idx, bool active, const RationalClock &clk) {
                if (!active) return;
                if (chosen < 0 || RationalClock::less(clk, best)) {
                    chosen = idx;
                    best = clk;
                }
            };
            consider(0, m68k_active, m68k_clock);
            consider(1, cpu_6507_active, cpu_6507_clock);
            consider(2, spc700_active, spc700_clock);
            consider(3, cpu_nes_active, cpu_nes_clock);
            consider(4, sh4_active && !sh4.reset_held, sh4_clock);
            consider(5, z80_active, z80_clock);
            for (size_t ei = 0; ei < extra_cpu_order.size(); ++ei) {
                ExtraCpu *ec = extra_cpu_order[ei];
                consider(6 + static_cast<int>(ei), ec->active, ec->clock);
            }

            if (chosen < 0) return "no_active_masters";

            deliver_due_inputs(best.to_ns());
            if (video_capture_fps > 0 && best.to_ns() >= next_video_capture_ns) {
                maybe_capture_video_frame(best.to_ns());
            }

            if (chosen == 0) {
                unsigned cyc = m68k->step_one();
                m68k_clock.cycles += cyc;
            } else if (chosen == 1) {
                unsigned cyc = cpu_6507.step();
                if (cyc > 0) {
                    cpu_6507_clock.cycles += cyc;
                    riot.tick(cyc);
                    tia.tick_audio(cyc, cpu_6507_clock.hz, kAudioSampleRate);
                    if (dpc_audios.count("atari2600.addon_dpc") && dpc_audios["atari2600.addon_dpc"].reg_writes > 0) {
                        dpc_audios["atari2600.addon_dpc"].tick(cyc, cpu_6507_clock.hz, kAudioSampleRate);
                    }
                }
            } else if (chosen == 2) {
                unsigned cyc = spc700.step();
                if (cyc > 0) spc700_clock.cycles += cyc;
            } else if (chosen == 3) {
                unsigned cyc = cpu_nes.step();
                if (cyc > 0) {
                    cpu_nes_clock.cycles += cyc;
                    if (nes_apu_active) nes_apu.advance(cyc);
                    if (vrc6_audios.count("nes.addon_vrc6") && vrc6_audios["nes.addon_vrc6"].reg_writes > 0)
                        vrc6_audios["nes.addon_vrc6"].tick(cyc, cpu_nes_clock.hz, kAudioSampleRate);
                    if (opll_audios.count("nes.addon_vrc7") && opll_audios["nes.addon_vrc7"].reg_writes > 0)
                        opll_audios["nes.addon_vrc7"].tick(cyc, cpu_nes_clock.hz, kAudioSampleRate);
                    if (ay_psgs.count("nes.addon_sunsoft5b") && ay_psgs["nes.addon_sunsoft5b"].reg_writes > 0)
                        ay_psgs["nes.addon_sunsoft5b"].tick(cyc, cpu_nes_clock.hz, kAudioSampleRate);
                    if (wave_psgs.count("nes.addon_n163") && wave_psgs["nes.addon_n163"].reg_writes > 0)
                        wave_psgs["nes.addon_n163"].tick(cyc, cpu_nes_clock.hz, kAudioSampleRate);
                    if (dsp_audios.count("nes.addon_mmc5") && dsp_audios["nes.addon_mmc5"].reg_writes > 0)
                        dsp_audios["nes.addon_mmc5"].tick(cyc, cpu_nes_clock.hz, kAudioSampleRate);
                }
            } else if (chosen == 4) {
                unsigned cyc = sh4.step();
                if (cyc > 0) sh4_clock.cycles += cyc;
            } else if (chosen == 5) {
                unsigned cyc = z80.step();
                if (cyc > 0) {
                    z80_clock.cycles += cyc;
                    ym2612.tick(cyc, z80_clock.hz, kAudioSampleRate);
                    psg.tick(cyc, z80_clock.hz, kAudioSampleRate);
                }
            } else if (chosen >= 6) {
                ExtraCpu *ec = extra_cpu_order[static_cast<size_t>(chosen - 6)];
                unsigned cyc = ec->step();
                if (cyc > 0) {
                    ec->clock.cycles += cyc;
                    auto tick_audio_id = [&](const std::string &aid) {
                        if (extra_psgs.count(aid)) extra_psgs[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (gb_apus.count(aid)) gb_apus[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (pokeys.count(aid)) pokeys[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (pwms.count(aid)) pwms[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (ps1_spus.count(aid)) ps1_spus[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (ay_psgs.count(aid)) ay_psgs[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (wave_psgs.count(aid)) wave_psgs[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (mikey_audios.count(aid)) mikey_audios[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (o2_audios.count(aid)) o2_audios[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (dsp_audios.count(aid)) dsp_audios[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (extra_tias.count(aid)) extra_tias[aid].tick_audio(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (vrc6_audios.count(aid)) vrc6_audios[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (opll_audios.count(aid)) opll_audios[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                        else if (dpc_audios.count(aid)) dpc_audios[aid].tick(cyc, ec->clock.hz, kAudioSampleRate);
                    };
                    if (!ec->paired_audio_id.empty()) tick_audio_id(ec->paired_audio_id);
                    for (const auto &aid : ec->extra_audio_ids) tick_audio_id(aid);
                }
                if (ec->faulted() && !fault.active) {
                    trigger_fault(ec->fault_reason(), ec->instance_id, ec->instance_id,
                                  ec->instance_id, "exec", "extra CPU execution fault", ec->current_pc(),
                                  ec->current_pc(), 1, ec->clock.to_ns());
                    return "cpu_fault";
                }
            }

            if (fault.active) return "bus_fault";
            if (cpu_6507_active && cpu_6507.faulted) {
                trigger_fault(cpu_6507.fault_reason ? cpu_6507.fault_reason : "cpu_fault", cpu_6507_id, cpu_6507_id,
                              cpu_6507_id, "exec", "6507 execution fault", cpu_6507.instruction_pc, cpu_6507.fault_address,
                              1, cpu_6507_clock.to_ns());
                return "cpu_fault";
            }
            if (cpu_nes_active && cpu_nes.faulted) {
                trigger_fault(cpu_nes.fault_reason ? cpu_nes.fault_reason : "cpu_fault", cpu_nes_id, cpu_nes_id,
                              cpu_nes_id, "exec", "6502 execution fault", cpu_nes.instruction_pc, cpu_nes.fault_address,
                              1, cpu_nes_clock.to_ns());
                return "cpu_fault";
            }
            if (spc700_active && spc700.faulted) {
                trigger_fault(spc700.fault_reason ? spc700.fault_reason : "cpu_fault", spc700_id, spc700_id,
                              spc700_id, "exec", "SPC700 execution fault", spc700.instruction_pc, spc700.instruction_pc,
                              1, spc700_clock.to_ns());
                return "cpu_fault";
            }
            if (sh4_active && sh4.faulted) {
                trigger_fault(sh4.fault_reason ? sh4.fault_reason : "cpu_fault", sh4_id, sh4_id,
                              sh4_id, "exec", "SH-4 execution fault", sh4.instruction_pc, sh4.instruction_pc,
                              2, sh4_clock.to_ns());
                return "cpu_fault";
            }
            if (z80_active && z80.faulted) {
                trigger_fault(z80.fault_reason ? z80.fault_reason : "cpu_fault", z80_id, z80_id,
                              z80_id, "exec", "Z80A execution fault", z80.instruction_pc, z80.instruction_pc,
                              1, z80_clock.to_ns());
                return "cpu_fault";
            }
        }
        return "tick_limit";
    }
};

void BoardM68k::reset_cpu() {
    setModel(moira::Model::M68000);
    clock = 0;
    instructions = 0;
    wait_cycles = 0;
    moira::Moira::reset();
    last_pc = getPC();
}

unsigned BoardM68k::step_one() {
    last_sync_cycles_ = 0;
    last_pc = getPC();
    try {
        execute();
        ++instructions;
    } catch (const BoardAccessFaultException &) {
        return 0;
    }
    return static_cast<unsigned>(last_sync_cycles_ > 0 ? last_sync_cycles_ : 4);
}

moira::u8 BoardM68k::read8(moira::u32 addr) const {
    uint32_t waits = 0;
    uint32_t v = board_.bus_read(master_id_, addr & 0xFFFFFFu, 1, true, waits);
    const_cast<BoardM68k *>(this)->wait_cycles += waits;
    const_cast<BoardM68k *>(this)->last_sync_cycles_ += static_cast<int>(waits);
    if (board_.fault.active) throw BoardAccessFaultException{};
    return static_cast<moira::u8>(v & 0xFFu);
}
moira::u16 BoardM68k::read16(moira::u32 addr) const {
    uint32_t waits = 0;
    uint32_t v = board_.bus_read(master_id_, addr & 0xFFFFFFu, 2, true, waits);
    const_cast<BoardM68k *>(this)->wait_cycles += waits;
    const_cast<BoardM68k *>(this)->last_sync_cycles_ += static_cast<int>(waits);
    if (board_.fault.active) throw BoardAccessFaultException{};
    return static_cast<moira::u16>(v & 0xFFFFu);
}
moira::u32 BoardM68k::read32(moira::u32 addr) const {
    uint32_t waits = 0;
    uint32_t v = board_.bus_read(master_id_, addr & 0xFFFFFFu, 4, true, waits);
    const_cast<BoardM68k *>(this)->wait_cycles += waits;
    const_cast<BoardM68k *>(this)->last_sync_cycles_ += static_cast<int>(waits);
    if (board_.fault.active) throw BoardAccessFaultException{};
    return v;
}
void BoardM68k::write8(moira::u32 addr, moira::u8 val) const {
    uint32_t waits = 0;
    board_.bus_write(master_id_, addr & 0xFFFFFFu, 1, val, true, waits);
    const_cast<BoardM68k *>(this)->wait_cycles += waits;
    const_cast<BoardM68k *>(this)->last_sync_cycles_ += static_cast<int>(waits);
    if (board_.fault.active) throw BoardAccessFaultException{};
}
void BoardM68k::write16(moira::u32 addr, moira::u16 val) const {
    uint32_t waits = 0;
    board_.bus_write(master_id_, addr & 0xFFFFFFu, 2, val, true, waits);
    const_cast<BoardM68k *>(this)->wait_cycles += waits;
    const_cast<BoardM68k *>(this)->last_sync_cycles_ += static_cast<int>(waits);
    if (board_.fault.active) throw BoardAccessFaultException{};
}
void BoardM68k::write32(moira::u32 addr, moira::u32 val) const {
    uint32_t waits = 0;
    board_.bus_write(master_id_, addr & 0xFFFFFFu, 4, val, true, waits);
    const_cast<BoardM68k *>(this)->wait_cycles += waits;
    const_cast<BoardM68k *>(this)->last_sync_cycles_ += static_cast<int>(waits);
    if (board_.fault.active) throw BoardAccessFaultException{};
}

static void print_error_json(const std::string &code, const std::string &msg,
                             const std::vector<std::string> &chain = {},
                             const std::vector<std::string> &remedies = {}) {
    JsonValue obj;
    obj["status"] = "error";
    obj["error_code"] = code;
    obj["error"] = msg;
    if (!chain.empty()) {
        JsonValue::Array a;
        for (const auto &s : chain) a.emplace_back(s);
        obj["dependency_chain"] = std::move(a);
    }
    if (!remedies.empty()) {
        JsonValue::Array a;
        for (const auto &s : remedies) a.emplace_back(s);
        obj["remedies"] = std::move(a);
    }
    std::cout << json_canonical(obj) << "\n";
}

} // namespace
} // namespace boothush::board

extern "C" int boothush_board_resolve_cli(int argc, const char *const *argv) {
    using namespace boothush::board;
    std::string selection_path, output_path;
    bool overwrite = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--board-resolve" && i + 1 < argc) selection_path = argv[++i];
        else if (arg == "--output" && i + 1 < argc) output_path = argv[++i];
        else if (arg == "--overwrite") overwrite = true;
        else {
            print_error_json("invalid_arguments", "unknown or incomplete option: " + arg);
            return 2;
        }
    }
    if (selection_path.empty() || output_path.empty()) {
        print_error_json("invalid_arguments", "usage: --board-resolve SELECTION.json --output LOCK.json [--overwrite]");
        return 2;
    }
    ResolveReport r = resolve_board_from_file(selection_path);
    if (!r.ok) {
        print_error_json(r.error_code, r.error_message, r.dependency_chain, r.remedies);
        return 2;
    }
    std::string io_err;
    if (!write_text_file(output_path, json_pretty(r.lock_doc), overwrite, io_err)) {
        print_error_json("output_error", io_err);
        return 2;
    }
    JsonValue out;
    out["status"] = "resolved";
    out["board_id"] = r.lock_doc.at("board_id");
    out["lock_sha256"] = r.lock_sha256;
    out["output"] = output_path;
    out["summary"] = r.validation_summary;
    std::cout << json_canonical(out) << "\n";
    return 0;
}

extern "C" int boothush_board_validate_cli(int argc, const char *const *argv) {
    using namespace boothush::board;
    std::string lock_path, report_path;
    bool overwrite = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--board-validate" && i + 1 < argc) lock_path = argv[++i];
        else if (arg == "--report" && i + 1 < argc) report_path = argv[++i];
        else if (arg == "--overwrite") overwrite = true;
        else {
            print_error_json("invalid_arguments", "unknown or incomplete option: " + arg);
            return 2;
        }
    }
    if (lock_path.empty()) {
        print_error_json("invalid_arguments", "usage: --board-validate LOCK.json [--report REPORT.json]");
        return 2;
    }
    ResolveReport r = validate_board_lock_file(lock_path);
    JsonValue report;
    if (r.ok) {
        report["status"] = "valid";
        report["lock_sha256"] = r.lock_sha256;
        report["summary"] = r.validation_summary;
        JsonValue::Array diag;
        for (const auto &d : r.diagnostics) diag.emplace_back(d);
        report["diagnostics"] = std::move(diag);
    } else {
        report["status"] = "invalid";
        report["error_code"] = r.error_code;
        report["error"] = r.error_message;
        JsonValue::Array ch, rem;
        for (const auto &s : r.dependency_chain) ch.emplace_back(s);
        for (const auto &s : r.remedies) rem.emplace_back(s);
        report["dependency_chain"] = std::move(ch);
        report["remedies"] = std::move(rem);
    }
    if (!report_path.empty()) {
        std::string io_err;
        if (!write_text_file(report_path, json_pretty(report), overwrite, io_err)) {
            print_error_json("output_error", io_err);
            return 2;
        }
    }
    std::cout << json_canonical(report) << "\n";
    return r.ok ? 0 : 2;
}

extern "C" int boothush_custom_board_cli(int argc, const char *const *argv) {
    using namespace boothush::board;
    std::string board_path, images_path, input_path, evidence_dir;
    uint64_t ticks = 10000;
    uint32_t timeout_ms = 10000;
    uint32_t video_fps = 0;
    bool strict_full = false;
    std::set<std::string> mute_audio;
    std::vector<std::string> overlays;
    std::vector<std::string> inspect_specs; // BANK_ID:OFFSET:LENGTH

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--machine" && i + 1 < argc) {
            std::string m = argv[++i];
            if (m != "custom") {
                print_error_json("invalid_arguments", "expected --machine custom");
                return 2;
            }
        } else if (arg == "--board" && i + 1 < argc) board_path = argv[++i];
        else if (arg == "--images" && i + 1 < argc) images_path = argv[++i];
        else if (arg == "--input" && i + 1 < argc) input_path = argv[++i];
        else if (arg == "--evidence" && i + 1 < argc) evidence_dir = argv[++i];
        else if (arg == "--ticks" && i + 1 < argc) ticks = std::stoull(argv[++i], nullptr, 0);
        else if (arg == "--timeout-ms" && i + 1 < argc) timeout_ms = static_cast<uint32_t>(std::stoul(argv[++i], nullptr, 0));
        else if (arg == "--video-fps" && i + 1 < argc) video_fps = static_cast<uint32_t>(std::stoul(argv[++i], nullptr, 0));
        else if (arg == "--mute-audio" && i + 1 < argc) mute_audio.insert(argv[++i]);
        else if (arg == "--overlay" && i + 1 < argc) overlays.push_back(argv[++i]);
        else if (arg == "--inspect-bank" && i + 1 < argc) inspect_specs.push_back(argv[++i]);
        else if (arg == "--strict-full") strict_full = true;
        else {
            print_error_json("invalid_arguments", "unknown or incomplete option for --machine custom: " + arg);
            return 2;
        }
    }

    if (board_path.empty() || images_path.empty() || ticks == 0 || timeout_ms == 0) {
        print_error_json("invalid_arguments",
                         "usage: --machine custom --board LOCK.json --images IMAGES.json [--input REPLAY.json] "
                         "--ticks N --timeout-ms N [--evidence DIR] [--mute-audio ID] [--overlay BANK:OFF:HEX]");
        return 2;
    }

    // Validate locked board first.
    ResolveReport vr = validate_board_lock_file(board_path);
    if (!vr.ok) {
        print_error_json(vr.error_code, vr.error_message, vr.dependency_chain, vr.remedies);
        return 2;
    }
    if (strict_full && !vr.validation_summary.at("full_board_runnable").as_bool(false)) {
        JsonValue out;
        out["status"] = "missing_backend";
        out["board_id"] = vr.lock_doc.at("board_id");
        out["lock_sha256"] = vr.lock_sha256;
        out["unsupported_instance_ids"] = vr.validation_summary.at("unsupported_instance_ids");
        out["error"] = "strict full-board launch refused: board contains unimplemented hardware backends";
        std::cout << json_canonical(out) << "\n";
        return 1;
    }

    // Ensure fresh evidence directory if requested.
    if (!evidence_dir.empty()) {
        std::error_code ec;
        if (fs::exists(evidence_dir, ec)) {
            print_error_json("existing_evidence_dir", "refusing to overwrite existing evidence directory: " + evidence_dir);
            return 2;
        }
    }

    CustomBoardMachine machine;
    std::string err;
    if (!machine.init_from_lock(vr.lock_doc, err)) {
        print_error_json("board_init_error", err);
        return 2;
    }
    if (!machine.load_images(images_path, err)) {
        print_error_json("image_load_error", err);
        return 2;
    }
    if (!input_path.empty() && !machine.load_inputs(input_path, err)) {
        print_error_json("input_load_error", err);
        return 2;
    }
    for (const auto &ov : overlays) {
        if (!machine.apply_overlay(ov, err)) {
            print_error_json("overlay_error", err);
            return 2;
        }
    }
    if (mute_audio.count("atari2600.tia_audio")) machine.tia.muted = true;
    if (mute_audio.count("snes.dsp_sdsp")) machine.spc700.dsp.muted = true;
    if (mute_audio.count("genesis.fm_ym2612")) machine.ym2612.muted = true;
    if (mute_audio.count("genesis.psg_sn76489")) machine.psg.muted = true;
    if (mute_audio.count("nes.apu_2a03")) machine.nes_apu_muted = true;
    for (auto &[id, dev] : machine.extra_psgs) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.gb_apus) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.pokeys) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.pwms) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.ps1_spus) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.ay_psgs) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.wave_psgs) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.mikey_audios) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.o2_audios) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.dsp_audios) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.extra_tias) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.vrc6_audios) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.opll_audios) if (mute_audio.count(id)) dev.muted = true;
    for (auto &[id, dev] : machine.dpc_audios) if (mute_audio.count(id)) dev.muted = true;

    if (video_fps > 0 && !evidence_dir.empty()) {
        std::error_code ec;
        fs::path fdir = fs::path(evidence_dir) / "frames";
        fs::create_directories(fdir, ec);
        machine.video_capture_fps = std::min(video_fps, 60u);
        machine.video_frames_dir = fdir;
        machine.next_video_capture_ns = 1000000000ULL / machine.video_capture_fps;
    }

    std::string stop_status = machine.run(ticks, timeout_ms);
    int exit_code = (stop_status == "tick_limit") ? 0 : 1;

    // Build deterministic run summary & evidence artifacts.
    JsonValue manifest;
    manifest["schema_version"] = "boothush.custom_run.v1";
    manifest["status"] = stop_status;
    manifest["board_id"] = machine.board_id;
    manifest["lock_sha256"] = machine.lock_sha256;
    manifest["ticks_limit"] = static_cast<int64_t>(ticks);
    manifest["exit_code"] = exit_code;
    manifest["execution_scope"] = vr.validation_summary.at("full_board_runnable").as_bool(false)
                                      ? "full_board"
                                      : "locked_board_implemented_prefix";

    JsonValue img_hashes(JsonValue::Object{});
    for (const auto &[k, v] : machine.loaded_image_hashes) img_hashes[k] = v;
    manifest["guest_image_hashes"] = std::move(img_hashes);

    if (!mute_audio.empty()) {
        JsonValue::Array ma;
        for (const auto &m : mute_audio) ma.emplace_back(m);
        manifest["muted_audio_sources"] = std::move(ma);
    }

    // Input accounting
    uint64_t inp_delivered = 0;
    for (const auto &ie : machine.inputs) if (ie.delivered) ++inp_delivered;
    manifest["input_accounting"]["scheduled"] = static_cast<int64_t>(machine.inputs.size());
    manifest["input_accounting"]["delivered"] = static_cast<int64_t>(inp_delivered);
    manifest["input_accounting"]["pending"] = static_cast<int64_t>(machine.inputs.size() - inp_delivered);
    manifest["input_accounting"]["riot_io_reads"] = static_cast<int64_t>(machine.riot.io_reads);

    // Master counters
    JsonValue masters(JsonValue::Object{});
    if (machine.m68k_active) {
        JsonValue m;
        m["instructions"] = static_cast<int64_t>(machine.m68k->instructions);
        m["cycles"] = static_cast<int64_t>(machine.m68k_clock.cycles);
        m["wait_cycles"] = static_cast<int64_t>(machine.m68k->wait_cycles);
        m["guest_time_ns"] = static_cast<int64_t>(machine.m68k_clock.to_ns());
        m["pc"] = static_cast<int64_t>(machine.m68k->getPC());
        m["d0"] = static_cast<int64_t>(machine.m68k->getD(0));
        m["d1"] = static_cast<int64_t>(machine.m68k->getD(1));
        m["a7"] = static_cast<int64_t>(machine.m68k->getA(7));
        masters[machine.m68k_id] = std::move(m);
    }
    if (machine.cpu_6507_active) {
        JsonValue m;
        m["instructions"] = static_cast<int64_t>(machine.cpu_6507.instructions);
        m["cycles"] = static_cast<int64_t>(machine.cpu_6507_clock.cycles);
        m["guest_time_ns"] = static_cast<int64_t>(machine.cpu_6507_clock.to_ns());
        m["pc"] = static_cast<int64_t>(machine.cpu_6507.pc);
        m["a"] = static_cast<int64_t>(machine.cpu_6507.a);
        m["x"] = static_cast<int64_t>(machine.cpu_6507.x);
        m["y"] = static_cast<int64_t>(machine.cpu_6507.y);
        masters[machine.cpu_6507_id] = std::move(m);
    }
    if (machine.cpu_nes_active) {
        JsonValue m;
        m["instructions"] = static_cast<int64_t>(machine.cpu_nes.instructions);
        m["cycles"] = static_cast<int64_t>(machine.cpu_nes_clock.cycles);
        m["guest_time_ns"] = static_cast<int64_t>(machine.cpu_nes_clock.to_ns());
        m["pc"] = static_cast<int64_t>(machine.cpu_nes.pc);
        m["a"] = static_cast<int64_t>(machine.cpu_nes.a);
        m["x"] = static_cast<int64_t>(machine.cpu_nes.x);
        m["y"] = static_cast<int64_t>(machine.cpu_nes.y);
        masters[machine.cpu_nes_id] = std::move(m);
    }
    if (machine.spc700_active) {
        JsonValue m;
        m["instructions"] = static_cast<int64_t>(machine.spc700.instructions);
        m["cycles"] = static_cast<int64_t>(machine.spc700_clock.cycles);
        m["guest_time_ns"] = static_cast<int64_t>(machine.spc700_clock.to_ns());
        m["pc"] = static_cast<int64_t>(machine.spc700.pc);
        m["host_port_writes"] = static_cast<int64_t>(machine.spc700.host_port_writes);
        m["host_port_reads"] = static_cast<int64_t>(machine.spc700.host_port_reads);
        m["spc_port_reads"] = static_cast<int64_t>(machine.spc700.spc_port_reads);
        m["spc_port_writes"] = static_cast<int64_t>(machine.spc700.spc_port_writes);
        m["sdsp_reg_writes"] = static_cast<int64_t>(machine.spc700.dsp.reg_writes);
        m["sdsp_kon_events"] = static_cast<int64_t>(machine.spc700.dsp.kon_events);
        masters[machine.spc700_id] = std::move(m);
    }
    if (machine.sh4_active) {
        JsonValue m;
        m["instructions"] = static_cast<int64_t>(machine.sh4.instructions);
        m["cycles"] = static_cast<int64_t>(machine.sh4_clock.cycles);
        m["guest_time_ns"] = static_cast<int64_t>(machine.sh4_clock.to_ns());
        m["pc"] = static_cast<int64_t>(machine.sh4.pc);
        m["r0"] = static_cast<int64_t>(machine.sh4.r[0]);
        m["r1"] = static_cast<int64_t>(machine.sh4.r[1]);
        m["reset_held"] = machine.sh4.reset_held;
        masters[machine.sh4_id] = std::move(m);
    }
    if (machine.z80_active) {
        JsonValue m;
        m["instructions"] = static_cast<int64_t>(machine.z80.instructions);
        m["cycles"] = static_cast<int64_t>(machine.z80_clock.cycles);
        m["guest_time_ns"] = static_cast<int64_t>(machine.z80_clock.to_ns());
        m["pc"] = static_cast<int64_t>(machine.z80.pc);
        m["a"] = static_cast<int64_t>(machine.z80.a);
        masters[machine.z80_id] = std::move(m);
    }
    for (ExtraCpu *ec : machine.extra_cpu_order) {
        if (!ec->active) continue;
        JsonValue m;
        m["instructions"] = static_cast<int64_t>(ec->instructions());
        m["cycles"] = static_cast<int64_t>(ec->clock.cycles);
        m["guest_time_ns"] = static_cast<int64_t>(ec->clock.to_ns());
        m["pc"] = static_cast<int64_t>(ec->live_pc());
        masters[ec->instance_id] = std::move(m);
    }
    manifest["masters"] = std::move(masters);

    // Bridge & device counters
    manifest["devices"]["board.addr_decoder_m68k"]["transactions"] = static_cast<int64_t>(machine.decoder_transactions);
    manifest["devices"]["board.bridge_2600_to_m68k"]["writes_from_2600"] = static_cast<int64_t>(machine.latch_2600_to_m68k.writes_from_2600);
    manifest["devices"]["board.bridge_2600_to_m68k"]["reads_by_m68k"] = static_cast<int64_t>(machine.latch_2600_to_m68k.reads_by_m68k);
    manifest["devices"]["board.bridge_2600_to_m68k"]["acks_by_m68k"] = static_cast<int64_t>(machine.latch_2600_to_m68k.acks_by_m68k);
    manifest["devices"]["board.bridge_2600_to_m68k"]["last_seq"] = static_cast<int64_t>(machine.latch_2600_to_m68k.seq);
    manifest["devices"]["board.bridge_m68k_to_spc700"]["transactions"] = static_cast<int64_t>(machine.spc_bridge_transactions);
    manifest["devices"]["atari2600.riot_6532"]["io_reads"] = static_cast<int64_t>(machine.riot.io_reads);
    manifest["devices"]["atari2600.tia_co10444"]["wsync_writes"] = static_cast<int64_t>(machine.tia.wsync_writes);
    manifest["devices"]["atari2600.tia_co10444"]["scanlines_rendered"] = static_cast<int64_t>(machine.tia.scanlines_rendered);
    manifest["devices"]["atari2600.tia_audio"]["audio_writes"] = static_cast<int64_t>(machine.tia.audio_writes);
    manifest["devices"]["genesis.vdp_315_5313"]["ctrl_writes"] = static_cast<int64_t>(machine.vdp.ctrl_writes);
    manifest["devices"]["genesis.vdp_315_5313"]["data_writes"] = static_cast<int64_t>(machine.vdp.data_writes);
    manifest["devices"]["bank_selector_writes"] = static_cast<int64_t>(machine.bank_selector_writes);
    if (machine.sh4_active) {
        manifest["devices"]["board.sh4_reset_ctrl"]["releases"] = static_cast<int64_t>(machine.sh4_reset_releases);
        manifest["devices"]["dreamcast.tmu0"]["reads"] = static_cast<int64_t>(machine.tmu0_reads);
    }
    if (machine.z80_active) {
        manifest["devices"]["board.bridge_m68k_to_z80"]["host_writes"] = static_cast<int64_t>(machine.mbox_m68k_to_z80.host_writes);
        manifest["devices"]["board.bridge_m68k_to_z80"]["dev_writes"] = static_cast<int64_t>(machine.mbox_m68k_to_z80.dev_writes);
        manifest["devices"]["genesis.fm_ym2612"]["reg_writes"] = static_cast<int64_t>(machine.ym2612.reg_writes);
        manifest["devices"]["genesis.fm_ym2612"]["key_on_events"] = static_cast<int64_t>(machine.ym2612.key_on_events);
        manifest["devices"]["genesis.psg_sn76489"]["writes"] = static_cast<int64_t>(machine.psg.writes);
    }
    if (machine.nes_apu_active) {
        manifest["devices"]["board.bridge_m68k_to_nes"]["host_writes"] = static_cast<int64_t>(machine.mbox_m68k_to_nes.host_writes);
        manifest["devices"]["board.bridge_m68k_to_nes"]["dev_writes"] = static_cast<int64_t>(machine.mbox_m68k_to_nes.dev_writes);
        manifest["devices"]["nes.apu_2a03"]["writes"] = static_cast<int64_t>(machine.nes_apu.write_count());
    }
    for (const auto &[id, mb] : machine.extra_mailboxes) {
        if (mb.host_writes > 0 || mb.dev_writes > 0) {
            manifest["devices"][id]["host_writes"] = static_cast<int64_t>(mb.host_writes);
            manifest["devices"][id]["dev_writes"] = static_cast<int64_t>(mb.dev_writes);
        }
    }
    for (const auto &[id, dev] : machine.extra_psgs) if (dev.writes > 0) manifest["devices"][id]["writes"] = static_cast<int64_t>(dev.writes);
    for (const auto &[id, dev] : machine.gb_apus) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.pokeys) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.pwms) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.ps1_spus) if (dev.reg_writes > 0) {
        manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
        manifest["devices"][id]["kon_events"] = static_cast<int64_t>(dev.kon_events);
    }
    for (const auto &[id, dev] : machine.coproc_addons) if (dev.reg_writes > 0) {
        manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
        manifest["devices"][id]["ops_executed"] = static_cast<int64_t>(dev.ops_executed);
    }
    for (const auto &[id, dev] : machine.vrc6_audios) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.opll_audios) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.dpc_audios) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);

    // Sync SPC700 ARAM read/write counts into the physical snes.aram_64k bank record
    if (machine.spc700_active && machine.banks.count("snes.aram_64k")) {
        auto &ab = machine.banks["snes.aram_64k"];
        ab.read_count += machine.spc700.aram_reads;
        ab.write_count += machine.spc700.aram_writes;
        if (machine.spc700.aram_max_written > ab.max_offset_written) {
            ab.max_offset_written = machine.spc700.aram_max_written;
        }
    }

    // Memory bank stats
    JsonValue bank_stats(JsonValue::Object{});
    for (const auto &[bid, b] : machine.banks) {
        if (b.read_count == 0 && b.write_count == 0 && !machine.loaded_image_hashes.count(bid)) continue;
        JsonValue bs;
        bs["usable_bytes"] = static_cast<int64_t>(b.usable_bytes);
        bs["reads"] = static_cast<int64_t>(b.read_count);
        bs["writes"] = static_cast<int64_t>(b.write_count);
        bs["high_water_written_offset"] = static_cast<int64_t>(b.max_offset_written);
        bank_stats[bid] = std::move(bs);
    }
    manifest["memory_banks"] = std::move(bank_stats);

    // Bank inspections requested via --inspect-bank BANK:OFFSET:LEN
    JsonValue inspections(JsonValue::Array{});
    for (const auto &spec : inspect_specs) {
        auto c1 = spec.find(':');
        auto c2 = (c1 == std::string::npos) ? std::string::npos : spec.find(':', c1 + 1);
        if (c1 == std::string::npos || c2 == std::string::npos) continue;
        std::string bid = spec.substr(0, c1);
        uint64_t off = std::stoull(spec.substr(c1 + 1, c2 - c1 - 1), nullptr, 0);
        uint64_t len = std::stoull(spec.substr(c2 + 1), nullptr, 0);
        auto bit = machine.banks.find(bid);
        if (bit == machine.banks.end() || off + len > bit->second.usable_bytes || len > 4096) continue;
        static constexpr char kHex[] = "0123456789abcdef";
        std::string hex;
        hex.reserve(static_cast<size_t>(len * 2));
        for (uint64_t i = 0; i < len; ++i) {
            uint8_t byte = bit->second.data[static_cast<size_t>(off + i)];
            hex.push_back(kHex[byte >> 4]);
            hex.push_back(kHex[byte & 0xF]);
        }
        JsonValue ins;
        ins["bank_id"] = bid;
        ins["offset"] = static_cast<int64_t>(off);
        ins["length"] = static_cast<int64_t>(len);
        ins["bytes"] = std::move(hex);
        inspections.as_array_mut().push_back(std::move(ins));
    }
    manifest["inspections"] = std::move(inspections);

    manifest["trace"]["retained"] = static_cast<int64_t>(machine.trace.size());
    manifest["trace"]["dropped"] = static_cast<int64_t>(machine.trace_dropped);

    if (machine.fault.active) {
        JsonValue f;
        f["code"] = machine.fault.code;
        f["board_hash"] = machine.lock_sha256;
        f["guest_time_ns"] = static_cast<int64_t>(machine.fault.time_ns);
        f["master"] = machine.fault.master_id;
        f["device"] = machine.fault.device_id;
        f["route"] = machine.fault.route;
        f["operation"] = machine.fault.op;
        f["pc"] = static_cast<int64_t>(machine.fault.pc);
        f["address"] = static_cast<int64_t>(machine.fault.address);
        f["width"] = static_cast<int64_t>(machine.fault.width);
        f["reason"] = machine.fault.reason;
        manifest["fault"] = std::move(f);
    }

    // Write full evidence directory if requested.
    if (!evidence_dir.empty()) {
        fs::path ed(evidence_dir);
        std::error_code ec;
        fs::create_directories(ed, ec);

        // 1. Trace JSONL
        {
            std::ostringstream toss;
            for (const auto &ev : machine.trace) {
                JsonValue row;
                row["id"] = static_cast<int64_t>(ev.id);
                row["time_ns"] = static_cast<int64_t>(ev.time_ns);
                row["master"] = ev.master;
                row["device"] = ev.device;
                row["op"] = ev.op;
                row["pc"] = static_cast<int64_t>(ev.pc);
                row["address"] = static_cast<int64_t>(ev.address);
                row["value"] = static_cast<int64_t>(ev.value);
                row["width"] = static_cast<int64_t>(ev.width);
                row["waits"] = static_cast<int64_t>(ev.waits);
                if (!ev.note.empty()) row["note"] = ev.note;
                toss << json_canonical(row) << "\n";
            }
            std::string tstr = toss.str();
            manifest["artifacts"]["trace_sha256"] = Sha256::hex(tstr);
            std::string io_err;
            write_text_file((ed / "trace.jsonl").string(), tstr, true, io_err);
        }

        // 2. Video captures (SH-4 3D VRAM [optional] + Genesis VDP + TIA HUD + Board Compositor)
        bool has_sh4_vram = machine.sh4_active && machine.banks.count("dreamcast.vram_8m") &&
                            machine.banks["dreamcast.vram_8m"].write_count > 0;
        if (has_sh4_vram || machine.vdp.data_writes > 0 || machine.tia.scanlines_rendered > 0) {
            auto vdp_rgb = machine.vdp.render_rgb24();
            std::vector<uint8_t> comp_rgb;
            std::string sh4_sha;
            if (has_sh4_vram) {
                constexpr uint32_t kSh4W = 320;
                constexpr uint32_t kSh4H = 176;
                const auto &vram = machine.banks["dreamcast.vram_8m"].data;
                std::vector<uint8_t> sh4_rgb(kSh4W * kSh4H * 3, 0);
                std::copy(vram.begin(), vram.begin() + static_cast<ptrdiff_t>(sh4_rgb.size()), sh4_rgb.begin());
                write_ppm_file(ed / "frame_sh4_3d_layer.ppm", kSh4W, kSh4H, sh4_rgb, sh4_sha);
                comp_rgb.assign(BoardCompositor::kWidth * BoardCompositor::kHeight * 3, 0);
                // Rows 0..175: Dreamcast SH-4 3D software-rendered view
                std::copy(sh4_rgb.begin(), sh4_rgb.end(), comp_rgb.begin());
                // Rows 176..223: Genesis VDP bottom 48-row ClasSICK character HUD
                constexpr size_t kHudOff = 176u * 320u * 3u;
                constexpr size_t kHudLen = 48u * 320u * 3u;
                std::copy(vdp_rgb.begin() + static_cast<ptrdiff_t>(kHudOff),
                          vdp_rgb.begin() + static_cast<ptrdiff_t>(kHudOff + kHudLen),
                          comp_rgb.begin() + static_cast<ptrdiff_t>(kHudOff));
                // Rows 224..239: Atari 2600 TIA timed scanline gauge
                std::copy(machine.tia.hud_rgb.begin(), machine.tia.hud_rgb.end(),
                          comp_rgb.begin() + static_cast<ptrdiff_t>(224u * 320u * 3u));
            } else {
                comp_rgb = BoardCompositor::composite(vdp_rgb, machine.tia.hud_rgb);
            }
            std::vector<uint8_t> tia_vec(machine.tia.hud_rgb.begin(), machine.tia.hud_rgb.end());
            std::string comp_sha, vdp_sha, tia_sha;
            write_ppm_file(ed / "frame.ppm", BoardCompositor::kWidth, BoardCompositor::kHeight, comp_rgb, comp_sha);
            write_ppm_file(ed / "frame_vdp_layer.ppm", GenesisVdp::kWidth, GenesisVdp::kHeight, vdp_rgb, vdp_sha);
            write_ppm_file(ed / "frame_tia_layer.ppm", Atari2600Tia::kWidth, Atari2600Tia::kHudLines, tia_vec, tia_sha);
            manifest["video"]["width"] = static_cast<int64_t>(BoardCompositor::kWidth);
            manifest["video"]["height"] = static_cast<int64_t>(BoardCompositor::kHeight);
            manifest["video"]["frame_ppm_sha256"] = comp_sha;
            manifest["video"]["vdp_layer_ppm_sha256"] = vdp_sha;
            manifest["video"]["tia_layer_ppm_sha256"] = tia_sha;
            if (has_sh4_vram) {
                manifest["video"]["sh4_3d_layer_ppm_sha256"] = sh4_sha;
            }
            if (machine.video_capture_fps > 0) {
                manifest["video"]["capture_fps"] = static_cast<int64_t>(machine.video_capture_fps);
                manifest["video"]["captured_frames"] = static_cast<int64_t>(machine.captured_video_frames);
            }
        }

        // 3. Synchronized per-source lossless WAV stems & final deterministic mix
        const size_t n_tia = machine.tia.stem_pcm.size();
        const size_t n_dsp = machine.spc700.dsp.stem_pcm.size();
        const size_t n_ym = machine.z80_active ? machine.ym2612.stem_pcm.size() : 0;
        const size_t n_psg = machine.z80_active ? machine.psg.stem_pcm.size() : 0;
        const size_t n_nes = machine.nes_apu_active ? machine.nes_apu.samples().size() : 0;
        std::vector<std::pair<std::string, const std::vector<int16_t> *>> extra_stems;
        for (const auto &[id, dev] : machine.extra_psgs) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.gb_apus) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.pokeys) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.pwms) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.ps1_spus) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.ay_psgs) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.wave_psgs) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.mikey_audios) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.o2_audios) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.dsp_audios) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.extra_tias) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.vrc6_audios) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.opll_audios) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        for (const auto &[id, dev] : machine.dpc_audios) if (!dev.stem_pcm.empty()) extra_stems.emplace_back(id, &dev.stem_pcm);
        size_t n_mix = std::max({n_tia, n_dsp, n_ym, n_psg, n_nes});
        for (const auto &[id, vec] : extra_stems) n_mix = std::max(n_mix, vec->size());
        if (n_mix > 0) {
            std::vector<int16_t> tia_aligned(n_mix, 0);
            std::vector<int16_t> dsp_aligned(n_mix, 0);
            std::vector<int16_t> ym_aligned(n_mix, 0);
            std::vector<int16_t> psg_aligned(n_mix, 0);
            std::vector<int16_t> nes_aligned(n_mix, 0);
            std::vector<int32_t> mix_acc(n_mix, 0);
            std::vector<int16_t> mix_pcm(n_mix, 0);
            std::copy(machine.tia.stem_pcm.begin(), machine.tia.stem_pcm.end(), tia_aligned.begin());
            std::copy(machine.spc700.dsp.stem_pcm.begin(), machine.spc700.dsp.stem_pcm.end(), dsp_aligned.begin());
            if (machine.z80_active) {
                std::copy(machine.ym2612.stem_pcm.begin(), machine.ym2612.stem_pcm.end(), ym_aligned.begin());
                std::copy(machine.psg.stem_pcm.begin(), machine.psg.stem_pcm.end(), psg_aligned.begin());
            }
            if (machine.nes_apu_active && !machine.nes_apu_muted) {
                const auto &ns = machine.nes_apu.samples();
                for (size_t i = 0; i < ns.size() && i < n_mix; ++i) {
                    nes_aligned[i] = static_cast<int16_t>(ns[i] / 2);
                }
            }
            for (size_t i = 0; i < n_mix; ++i) {
                mix_acc[i] = static_cast<int32_t>(tia_aligned[i]) + static_cast<int32_t>(dsp_aligned[i]) +
                             static_cast<int32_t>(ym_aligned[i]) + static_cast<int32_t>(psg_aligned[i]) +
                             static_cast<int32_t>(nes_aligned[i]);
            }
            auto put_stats = [](const AudioStats &st) {
                JsonValue j;
                j["samples"] = static_cast<int64_t>(st.samples);
                j["peak"] = static_cast<int64_t>(st.peak);
                j["rms"] = st.rms;
                j["clipped"] = static_cast<int64_t>(st.clipped);
                j["nonzero_samples"] = static_cast<int64_t>(st.nonzero);
                j["nonzero_duration_ms"] = st.nonzero_duration_ms;
                j["wav_sha256"] = st.wav_sha256;
                return j;
            };
            AudioStats st_tia, st_dsp, st_ym, st_psg, st_nes, st_mix;
            write_wav_file(ed / "stem_atari2600_tia_audio.wav", tia_aligned, kAudioSampleRate, st_tia);
            write_wav_file(ed / "stem_snes_dsp_sdsp.wav", dsp_aligned, kAudioSampleRate, st_dsp);
            manifest["audio"]["sample_rate_hz"] = static_cast<int64_t>(kAudioSampleRate);
            manifest["audio"]["stems"]["atari2600.tia_audio"] = put_stats(st_tia);
            manifest["audio"]["stems"]["snes.dsp_sdsp"] = put_stats(st_dsp);
            if (machine.z80_active) {
                write_wav_file(ed / "stem_genesis_fm_ym2612.wav", ym_aligned, kAudioSampleRate, st_ym);
                write_wav_file(ed / "stem_genesis_psg_sn76489.wav", psg_aligned, kAudioSampleRate, st_psg);
                manifest["audio"]["stems"]["genesis.fm_ym2612"] = put_stats(st_ym);
                manifest["audio"]["stems"]["genesis.psg_sn76489"] = put_stats(st_psg);
            }
            if (machine.nes_apu_active) {
                write_wav_file(ed / "stem_nes_apu_2a03.wav", nes_aligned, kAudioSampleRate, st_nes);
                manifest["audio"]["stems"]["nes.apu_2a03"] = put_stats(st_nes);
            }
            for (const auto &[id, vec] : extra_stems) {
                std::vector<int16_t> aligned(n_mix, 0);
                size_t cnt = std::min(n_mix, vec->size());
                int32_t div = (extra_stems.size() > 8) ? 3 : 1;
                for (size_t i = 0; i < cnt; ++i) {
                    int16_t s = (*vec)[i];
                    aligned[i] = s;
                    mix_acc[i] += static_cast<int32_t>(s) / div;
                }
                std::string fname = "stem_";
                for (char ch : id) fname.push_back((ch == '.' || ch == '-') ? '_' : ch);
                fname += ".wav";
                AudioStats st;
                write_wav_file(ed / fname, aligned, kAudioSampleRate, st);
                manifest["audio"]["stems"][id] = put_stats(st);
            }
            for (size_t i = 0; i < n_mix; ++i) {
                mix_pcm[i] = SnesDsp::clamp16(mix_acc[i]);
            }
            write_wav_file(ed / "mix.wav", mix_pcm, kAudioSampleRate, st_mix);
            manifest["audio"]["mix"] = put_stats(st_mix);
        }

        // 4. Write run_manifest.json
        std::string io_err;
        write_text_file((ed / "run_manifest.json").string(), json_pretty(manifest), true, io_err);
    }

    std::cout << json_canonical(manifest) << "\n";
    return exit_code;
}
