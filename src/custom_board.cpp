#if defined(_WIN32) && !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0a00
#endif

#include "custom_board.h"

#include "board_activity.h"
#include "board_addons.h"
#include "board_aica.h"
#include "board_arm.h"
#include "board_flat_memory.h"
#include "board_atari2600.h"
#include "board_audio_chips.h"
#include "board_audio_extra.h"
#include "board_cartridges.h"
#include "board_cpu6502.h"
#include "board_gb.h"
#include "board_json.h"
#include "board_local_run.h"
#include "board_memory.h"
#include "board_mips.h"
#include "board_rsp.h"
#include "board_jag_gpu.h"
#include "board_model.h"
#include "board_path.h"
#include "board_ps1_gpu.h"
#include "board_pvr2.h"
#include "board_pvr_ta.h"
#include "board_32x_vdp.h"
#include "board_vdp1.h"
#include "board_raster.h"
#include "board_retro_cpus.h"
#include "board_scheduler.h"
#include "board_sh4.h"
#include "board_spc700.h"
#include "board_vdp.h"
#include "board_pce_video.h"
#include "board_inset.h"
#include "board_z80.h"
#include "nes_apu.h"
#include "Moira.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include <thread>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif
#include "board_play_window.h"
#include "board_play_sound.h"
#include "board_stream_mix.h"
#include "board_battery.h"
#include "board_media_drive.h"
#include "board_mdec.h"
#include "board_present.h"
#include "board_snes_live.h"
#include "board_verify_suite.h"

namespace fs = std::filesystem;

namespace boothush::board {
namespace {

using ImageFileCache = std::map<std::string, std::vector<uint8_t>>;

inline uint64_t mul_u64_div_ceil(uint64_t a, uint64_t b, uint64_t d) {
#if defined(_MSC_VER) && !defined(__clang__)
    uint64_t hi = 0;
    uint64_t lo = _umul128(a, b, &hi);
    // Add (d - 1) and divide via 128-bit fallback only if MSVC path used.
    unsigned char carry = _addcarry_u64(0, lo, d - 1, &lo);
    hi += carry;
    uint64_t remainder;
    return _udiv128(hi, lo, d, &remainder);
#else
    return static_cast<uint64_t>((static_cast<__uint128_t>(a) * b + (d - 1)) / d);
#endif
}

inline uint64_t mul_u64_div_floor(uint64_t a, uint64_t b, uint64_t d) {
#if defined(_MSC_VER) && !defined(__clang__)
    uint64_t hi = 0;
    uint64_t lo = _umul128(a, b, &hi);
    uint64_t remainder;
    return _udiv128(hi, lo, d, &remainder);
#else
    return static_cast<uint64_t>((static_cast<__uint128_t>(a) * b) / d);
#endif
}

constexpr size_t kMaxTraceEvents = 65536;
constexpr size_t kLongTraceEvents = 524288; // v11 has two video layers and additional independent buses
constexpr uint32_t kAudioSampleRate = 44100;

// Accept complete decimal and hexadecimal fields only. Never wrap a signed
// offset or accept a numeric prefix followed by an invalid suffix.
bool parse_board_number(const std::string &s, uint64_t &value, uint64_t maximum = INT64_MAX) {
    const bool hex = s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    const char *end = s.data() + s.size();
    auto parsed = std::from_chars(s.data() + (hex ? 2 : 0), end, value, hex ? 16 : 10);
    return parsed.ec == std::errc{} && parsed.ptr == end && value <= maximum;
}

struct BankInspection {
    std::string id;
    uint64_t offset = 0, length = 0;
};

struct EvidenceWriteFailure { fs::path path; };

void write_artifact(const fs::path &path, const std::vector<uint8_t> &bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) throw EvidenceWriteFailure{path};
}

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
    bool master_endian_registers = false;
    CartridgeBus::Kind cartridge = CartridgeBus::Kind::None;
    bool sound = false; // Leads to a device with batched ticks.

    // The unmarked v1-v5 bridges put low bytes/words at low offsets even on
    // big-endian masters. A native bridge reverses subregister lanes only.
    bool register_offset(uint32_t addr, uint8_t width, bool big_endian,
                         uint32_t register_bytes, uint32_t aperture, uint32_t &offset) const {
        uint64_t rel = addr - base;
        if (target_offset >= aperture || rel >= aperture - target_offset ||
            width > aperture - target_offset - rel || width > register_bytes) return false;
        offset = static_cast<uint32_t>(target_offset + rel);
        if (offset % width != 0) return false;
        if (master_endian_registers && big_endian) offset ^= register_bytes - width;
        return true;
    }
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
    uint64_t first_event = 0;
    uint64_t last_event = 0;
    uint64_t last_time_ns = 0;
    uint64_t repetitions = 0;
};

struct InputEvent {
    uint64_t time_ns = 0;
    std::string device_id;
    std::string pin;
    uint32_t value = 0;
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

struct AudioStats {
    uint64_t samples = 0;
    int32_t peak = 0;
    double rms = 0.0;
    uint64_t clipped = 0;
    uint64_t nonzero = 0;
    double nonzero_duration_ms = 0.0;
    std::string wav_sha256;
};

static void write_ppm_file(const fs::path &path, uint32_t w, uint32_t h, const std::vector<uint8_t> &rgb, std::string &sha_out) {
    std::ostringstream hdr;
    hdr << "P6\n" << w << " " << h << "\n255\n";
    std::string hstr = hdr.str();
    std::vector<uint8_t> full;
    full.reserve(hstr.size() + rgb.size());
    full.insert(full.end(), hstr.begin(), hstr.end());
    full.insert(full.end(), rgb.begin(), rgb.end());
    sha_out = Sha256::hex(full.data(), full.size());
    write_artifact(path, full);
}

// Two channels are interleaved, left first. Counts are in sample periods.
static void write_wav_file(const fs::path &path, const std::vector<int16_t> &samples, uint32_t sample_rate, AudioStats &stats,
                           uint16_t channels = 1) {
    stats = AudioStats{};
    stats.samples = samples.size() / channels;
    double sum_sq = 0.0;
    for (size_t i = 0; i < samples.size(); i += channels) {
        int32_t loudest = 0;
        for (size_t c = i; c < i + channels; ++c) {
            const int32_t s = samples[c];
            loudest = std::max(loudest, std::abs(s));
            sum_sq += static_cast<double>(s) * static_cast<double>(s);
        }
        if (loudest > stats.peak) stats.peak = loudest;
        if (loudest >= 32767) ++stats.clipped;
        if (loudest > 8) ++stats.nonzero;
    }
    if (!samples.empty()) {
        stats.rms = std::sqrt(sum_sq / static_cast<double>(samples.size()));
        stats.nonzero_duration_ms = (static_cast<double>(stats.nonzero) * 1000.0) / static_cast<double>(sample_rate);
    }

    uint32_t data_bytes = static_cast<uint32_t>(samples.size() * 2);
    uint32_t riff_size = 36 + data_bytes;
    uint32_t byte_rate = sample_rate * 2 * channels;
    uint16_t block_align = static_cast<uint16_t>(2 * channels);
    uint16_t bits = 16;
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
    write_artifact(path, buf);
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
struct ExtraCpu;

// Completely independent Moira 68000 adapter for custom boards (zero Mac overlay/VIA assumptions).
class BoardM68k final : public moira::Moira {
public:
    BoardM68k(CustomBoardMachine &board, std::string master_id)
        : board_(board), master_id_(std::move(master_id)) {}

    uint64_t instructions = 0;
    uint64_t wait_cycles = 0;
    uint32_t instruction_pc = 0;
    static constexpr bool faulted = false; // A bus fault stops the board instead.
    static constexpr const char *fault_reason = nullptr;

    ExtraCpu *sampled = nullptr;
    void reset_cpu();
    unsigned step();
    void bind_memory(bool warping);
    void bind_write_counter(uint64_t *w) { ram_.set_writes(w); }
    uint64_t idle_rom_end = UINT64_MAX;
    const AddrWindow *idle_rom_window = nullptr;

private:
    CustomBoardMachine &board_;
    std::string master_id_;
    FlatMemory ram_;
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

// The sound devices that one processor's clock drives, bound once at load
// time. Most of them give the same samples however the cycles are divided
// into ticks. They are only advanced now and then, and before anything reads
// or writes their registers. A device whose output samples see the end of a
// tick needs one for each instruction.
struct SoundTicks {
    using Tick = std::function<void(unsigned)>;
    std::vector<Tick> each, batched;
    uint64_t waiting = 0;

    bool empty() const { return each.empty() && batched.empty(); }
    void advance(uint64_t cycles) {
        for (auto &tick : each) tick(static_cast<unsigned>(cycles));
        waiting += cycles;
        if (waiting >= 65536) flush();
    }
    void flush() {
        const auto cycles = static_cast<unsigned>(waiting);
        waiting = 0;
        if (cycles) for (auto &tick : batched) tick(cycles);
    }
};

struct ExtraCpu {
    std::string instance_id;
    std::string backend_kind;
    RationalClock clock{0, 1000000};
    bool active = false;
    bool big_endian = false;
    SoundTicks sound;
    // Runs from this CPU's clock, also while the host skips sound, because
    // the guest can read the channels' positions and the timers.
    AicaSampler *sampler = nullptr;
    std::unique_ptr<BoardM68k> m68k;
    std::unique_ptr<CpuMips> mips;
    std::unique_ptr<CpuRsp> rsp;
    std::unique_ptr<JaguarGpu> jag;
    uint64_t releases = 0;
    bool released() const { return rsp ? !rsp->halted : jag && jag->running; }
    std::unique_ptr<CpuSh4> sh;
    std::unique_ptr<CpuArm32> arm;
    FlatMemory ram;
    bool direct = false; // Reaches plain memory through ram.
    // Only the first byte of a plain, readable worker latch can take
    // this path. All writes still use the ordinary traced transaction.
    SimpleMailbox *poll_port = nullptr;
    uint32_t poll_address = 0, poll_wait = 0;
    uint32_t poll_wait_cycles = 0;
    uint64_t repeated_polls = 0;
    uint32_t previous_poll = 256; // no sample yet
    bool read_latch(uint32_t addr, uint32_t &value, uint32_t &waits) {
        if (!poll_port || addr != poll_address) return false;
        waits = poll_wait;
        ++poll_port->dev_reads;
        value = poll_port->host_to_dev;
        // A sampled latch can ask its reader to wait before the next
        // instruction. A new byte never incurs a repeat-read wait.
        if (poll_wait_cycles) {
            if (value == previous_poll) {
                waits += poll_wait_cycles;
                ++repeated_polls;
            }
            previous_poll = value;
        }
        return true;
    }
    bool read_byte(uint32_t addr, uint32_t &value) {
        if (ram.read(addr, 1, value)) return true;
        uint32_t waits;
        if (!read_latch(addr, value, waits)) return false;
        clock.cycles += waits;
        return true;
    }
    std::unique_ptr<CpuZ80> z80;
    std::unique_ptr<Cpu6502> c6502;
    std::unique_ptr<CpuLr35902> lr35902;
    std::unique_ptr<CpuV30mz> v30mz;
    std::unique_ptr<Cpu8048> c8048;
    std::unique_ptr<CpuCp1610> cp1610;
    std::unique_ptr<CpuTlcs900h> tlcs900h;
    std::unique_ptr<CpuSuperFx> superfx;

    enum class Core : uint8_t {
        None, M68k, Rsp, Jag, Mips, Sh, Arm, Z80, C6502, Lr35902, V30mz, C8048, Cp1610, Tlcs900h, SuperFx
    };
    Core core = Core::None; // Known once an image starts the processor.
    Core installed() const {
        return m68k ? Core::M68k : rsp ? Core::Rsp : jag ? Core::Jag : mips ? Core::Mips : sh ? Core::Sh :
               arm ? Core::Arm : z80 ? Core::Z80 : c6502 ? Core::C6502 : lr35902 ? Core::Lr35902 :
               v30mz ? Core::V30mz : c8048 ? Core::C8048 : cp1610 ? Core::Cp1610 :
               tlcs900h ? Core::Tlcs900h : superfx ? Core::SuperFx : Core::None;
    }
    template<class F>
    auto visit(F &&use) const {
        switch (core == Core::None ? installed() : core) {
        case Core::M68k: return use(*m68k);
        case Core::Rsp: return use(*rsp);
        case Core::Jag: return use(*jag);
        case Core::Mips: return use(*mips);
        case Core::Sh: return use(*sh);
        case Core::Arm: return use(*arm);
        case Core::Z80: return use(*z80);
        case Core::C6502: return use(*c6502);
        case Core::Lr35902: return use(*lr35902);
        case Core::V30mz: return use(*v30mz);
        case Core::C8048: return use(*c8048);
        case Core::Cp1610: return use(*cp1610);
        case Core::Tlcs900h: return use(*tlcs900h);
        case Core::SuperFx: return use(*superfx);
        case Core::None: break;
        }
        return decltype(use(*arm)){};
    }
    uint32_t current_pc() const {
        return visit([](auto &cpu) { return uint32_t{cpu.instruction_pc}; });
    }
    uint32_t live_pc() const {
        if (m68k) return m68k->getPC();
        if (rsp) return rsp->pc;
        if (jag) return jag->pc;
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
        if (rsp) return rsp->instructions;
        if (jag) return jag->instructions;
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
        return visit([](auto &cpu) { return bool{cpu.faulted}; });
    }
    const char *fault_reason() const {
        const char *reason = visit([](auto &cpu) { return static_cast<const char *>(cpu.fault_reason); });
        return reason ? reason : "cpu_fault";
    }
    unsigned step() {
        return visit([](auto &cpu) { return static_cast<unsigned>(cpu.step()); });
    }

    // Where the scheduler has this processor, and its declared idle range.
    int slot = -1;
    size_t leaf = 0;
    IdleProfile *profile = nullptr;
    // Set for a processor with a memory of its own. The stretch ends before
    // the board's next event, here in this processor's cycles.
    std::unique_ptr<ArmLocalRun> ahead;
    uint64_t event_ns = 0, event_cycles = 0;
    uint64_t *stores = nullptr;
};

class CustomBoardMachine {
public:
    JsonValue lock_doc;
    std::string lock_sha256;
    std::string board_id;

    std::map<std::string, MemoryBank> banks;
    CartridgeBus cartridges;
    std::map<std::string, std::vector<AddrWindow>> master_windows;
    std::map<std::string, uint32_t> bank_selectors; // controller_id -> selected bank index

    // Active executable cores
    std::unique_ptr<BoardM68k> m68k;
    std::string m68k_id;
    RationalClock m68k_clock{0, 7670454};
    bool m68k_active = false;

    Cpu6502 cpu_6507;
    FlatMemory memory_6507;
    const AddrWindow *latch_6507 = nullptr;
    std::string cpu_6507_id;
    RationalClock cpu_6507_clock{0, 1193182};
    bool cpu_6507_active = false;
    Atari2600Riot riot;
    Atari2600Tia tia;

    Cpu6502 cpu_nes;
    FlatMemory nes_memory;
    const AddrWindow *nes_latch = nullptr;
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
    // Only a control write or a step on a gated processor may change
    // the earliest externally controlled master.
    bool gates_changed = true;
    uint64_t tmu0_reads = 0;

    CpuZ80 z80;
    FlatMemory z80_ram;
    const AddrWindow *z80_latch = nullptr;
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
    std::map<std::string, AicaSampler> samplers;
    std::map<std::string, Atari2600Tia> extra_tias;
    std::map<std::string, CartridgeCoprocUnit> coproc_addons;
    std::map<std::string, Vrc6Audio> vrc6_audios;
    std::map<std::string, OpllYm2413Audio> opll_audios;
    std::map<std::string, DpcPitfallAudio> dpc_audios;
    SoundTicks m68k_sound, atari_sound, nes_sound, z80_sound;
    SoundTicks nes_apu_clock; // Runs without sound too, the guest reads its status.
    RationalClock direct_nes_clock{0, 1789773};
    std::map<std::string, const RationalClock *> audio_clocks;
    // A stereo board mixes two channels, left first. Its mono sources go to
    // both sides.
    bool stereo = false;
    unsigned audio_channels() const { return stereo ? 2 : 1; }
    // Q8 trims act on the captured mix only. Preserve raw stems for causal checks.
    int32_t master_gain_q8 = 256;
    std::map<std::string, int32_t> gain_q8;
    int32_t trim(const std::string &id) const {
        const auto it = gain_q8.find(id);
        return it == gain_q8.end() ? 256 : it->second;
    }
    std::map<std::string, SimpleMailbox> extra_mailboxes;

    GenesisVdp vdp;
    PceVideo pce_video;
    bool pce_mixed = false, pce_vdc = false, pce_vce = false;
    bool vdp_present = false;
    bool aux_bus = false;
    MediaDrive media;
    // The PS1's motion decoder with the DMA channels that serve it and the GPU.
    Ps1Dma ps1_dma;
    bool mdec_present = false, ps1_dma_present = false;
    BoardBattery battery;
    struct SaveRegion { std::string bank; size_t offset = 0, length = 0; } save_region;
    uint64_t composite_frames = 0;
    bool ps1_gpu_present = false;
    bool pvr_present = false;
    Pvr2Display pvr;
    PvrTa ta;
    bool ta_present = false;
    MemoryBank *ta_vram = nullptr;
    std::map<std::string, RasterPort> raster_ports;
    void report_raster(JsonValue &devices) const {
        for (const auto &[id, port] : raster_ports) {
            auto &item = devices[id];
            item["commands"] = port.commands;
            item["register_writes"] = port.writes;
            item["result_reads"] = port.result_reads;
            item["uploaded_bytes"] = port.uploads;
            item["downloaded_bytes"] = port.downloads;
            item[port.slot == 19 ? "dma_bytes" : "output_samples"] =
                uint64_t(port.commands * (port.slot == 19 ? 32 : 8));
        }
    }
    Vdp2 vdp2;
    bool has_saturn_background = false;
    JsonValue vdp2_report() const {
        JsonValue v;
        v["enabled"] = uint64_t(vdp2.enabled);
        v["x"] = uint64_t(vdp2.x);
        v["y"] = uint64_t(vdp2.y);
        v["register_writes"] = vdp2.register_writes;
        v["frames"] = vdp2.frames;
        v["pixels_read"] = vdp2.pixels_read;
        v["visible_pixels"] = vdp2.visible_pixels;
        return v;
    }
    Vdp1 vdp1;
    MemoryBank *saturn_vram = nullptr;
    bool has_saturn_video = false;
    JsonValue vdp1_report() const {
        JsonValue v;
        v["shading_reads"] = vdp1.shading_reads;
        v["register_writes"] = uint64_t(vdp1.register_writes);
        v["starts"] = uint64_t(vdp1.starts);
        v["commands"] = uint64_t(vdp1.commands);
        v["sprites"] = uint64_t(vdp1.sprites);
        v["pixels_written"] = uint64_t(vdp1.pixels_written);
        v["texture_reads"] = uint64_t(vdp1.texture_reads);
        v["command_reads"] = uint64_t(vdp1.command_reads);
        v["frames"] = uint64_t(vdp1.frames);
        v["visible_pixels"] = uint64_t(vdp1.visible_pixels);
        v["swaps"] = uint64_t(vdp1.swaps);
        v["edsr"] = uint64_t(vdp1.edsr);
        v["x"] = uint64_t(vdp1.x);
        v["y"] = uint64_t(vdp1.y);
        return v;
    }
    Vdp32x vdp32x;
    bool has_32x_video = false;
    MemoryBank *fb32x[2] = {};
    JsonValue vdp32x_report() const {
        JsonValue v;
        v["mode"] = uint64_t(vdp32x.mode);
        v["fs"] = uint64_t(vdp32x.fs);
        v["frames"] = vdp32x.frames;
        v["register_writes"] = vdp32x.register_writes;
        v["swaps"] = vdp32x.swaps;
        v["line_reads"] = vdp32x.line_reads;
        v["pixels_read"] = vdp32x.pixels_read;
        v["visible_pixels"] = vdp32x.visible_pixels;
        v["output_pixels"] = vdp32x.output_pixels;
        v["bank0_reads"] = vdp32x.bank_reads[0];
        v["bank1_reads"] = vdp32x.bank_reads[1];
        return v;
    }
    unsigned screen_width() const { return pvr_present && !player_ram ? 640 : 320; }
    unsigned screen_height() const { return pvr_present && !player_ram ? 480 : 240; }
    JsonValue mdec_report() const {
        const auto &decoder = ps1_dma.decoder;
        JsonValue v;
        v["commands"] = decoder.commands;
        v["words_in"] = decoder.words_in;
        v["words_out"] = decoder.words_out;
        v["blocks"] = decoder.blocks;
        v["squares"] = decoder.squares;
        return v;
    }
    JsonValue pvr_report() const {
        JsonValue device;
        device["frames"] = pvr.frames;
        device["pixels_read"] = pvr.pixels_read;
        device["visible_pixels"] = pvr.visible_pixels;
        device["register_writes"] = pvr.register_writes;
        device["fb_r_sof1"] = uint64_t(pvr.start);
        if (ta_present) {
            device["ta_renders"] = ta.renders;
            device["ta_vertices"] = ta.vertices;
            device["ta_triangles"] = ta.triangles;
            device["ta_lists"] = ta.lists;
            device["ta_headers"] = ta.headers;
            device["ta_dma_words"] = ta.dma_words;
            device["ta_fifo_words"] = ta.fifo_words;
            device["ta_visible_pixels"] = ta.visible_pixels;
            device["ta_display_reads"] = ta.display_reads;
            device["ta_register_writes"] = ta.writes;
            device["ta_tiles"] = ta.raster.tiles;
            device["ta_references"] = ta.raster.references;
            device["ta_tested"] = ta.raster.tested;
            device["ta_pixels"] = ta.raster.pixels;
            device["ta_texture_reads"] = ta.raster.texture_reads;
            device["ta_writes"] = ta.raster.writes;
            device["ta_target"] = uint64_t(ta.displayed);
        }
        return device;
    }
    Ps1Gpu ps1_gpu;
    uint64_t gp0_arm60 = 0, gp0_st018 = 0, gp0_r3000a = 0, gp0_at_present = 0;
    HandshakeLatch latch_2600_to_m68k;

    // Input schedule & trace
    std::vector<InputEvent> inputs;
    size_t next_input = 0;
    bool play_bus = false;
    uint32_t play_mask = 511;
    MemoryBank *player_ram = nullptr;
    size_t player_offset = 0;
    uint32_t player_latch = 0;
    uint32_t player_last_byte[2] = {UINT32_MAX, UINT32_MAX};
    bool player_high_pending = false;
    BoardPlayWindow *play_window = nullptr;
    // Display sampling is deliberately independent of live input and pacing.
    BoardPlayWindow *activity_view = nullptr;
    bool track_activity = false;
    bool extended_audio = false;
    unsigned recording_seconds = 0;
    fs::path panel_frames_dir;
    std::map<std::string, uint64_t> store_counts;
    std::map<std::string, ActivityProbe> probes;
    std::map<std::string, JobProbe> jobs;
    std::map<std::string, IdleProfile> idle_profiles;
    ActivityField phase, simulation;
    std::vector<ChipActivity> roster;
    bool detailed = false;
    uint64_t last_interval_ns = 0;
    bool warp_idle = false;
    bool skip_audio = false;
    bool skip_video = false;
    bool deferred_publish = false;
    uint32_t max_video_frames_override = 0;
    fs::path video_rgb_path;
    std::ofstream video_rgb_out;
    bool video_rgb_crop_256 = false;
    std::unique_ptr<SnesComparator> snes_comparator;
    std::unique_ptr<SnesLiveStream> snes_pipe;
    std::string snes_compare_error;
    uint8_t step_io_reads = 0;
    uint64_t step_bus_writes = 0;
    // Bus writes that another processor might observe. Video and sound
    // registers are output only and never end another processor's wait.
    uint64_t step_wake_writes = 0;
    uint64_t warp_jumps = 0, warp_cycles = 0;
    static constexpr unsigned kWarpSettleSteps = 16;
    static bool is_output_only_target(const std::string &id) {
        return id.starts_with("genesis.vdp") || id.starts_with("genesis.fm_") || id.starts_with("genesis.psg_") ||
               id.starts_with("pce.vdc") || id.starts_with("pce.vce") || id.starts_with("pce.psg");
    }

    bool is_cpu_active(const std::string &id) const {
        const auto extra = extra_cpus.find(id);
        return (m68k_active && id == m68k_id) || (z80_active && id == z80_id) ||
            (cpu_6507_active && id == cpu_6507_id) || (cpu_nes_active && id == cpu_nes_id) ||
            (spc700_active && id == spc700_id) || (sh4_active && id == sh4_id) ||
            (extra != extra_cpus.end() && extra->second->active);
    }

    uint64_t *write_counter(const std::string &id) {
        return (track_activity || warp_idle) ? &store_counts[id] : nullptr;
    }

    bool add_idle_range(const std::string &spec, std::string &err) {
        const auto c1 = spec.find(':');
        const auto c2 = c1 == std::string::npos ? c1 : spec.find(':', c1 + 1);
        if (c1 == std::string::npos || c2 == std::string::npos) {
            err = "expected --idle-range CPU_ID:BEGIN:END";
            return false;
        }
        const std::string id = spec.substr(0, c1);
        uint64_t lo = 0, hi = 0;
        if (!is_cpu_active(id) ||
            !parse_board_number(spec.substr(c1 + 1, c2 - c1 - 1), lo, uint64_t{1} << 32) ||
            !parse_board_number(spec.substr(c2 + 1), hi, uint64_t{1} << 32) ||
            lo >= hi) {
            err = "expected an active CPU and 0 <= begin < end <= 2^32 for --idle-range: " + spec;
            return false;
        }
        idle_profiles[id] = {lo, hi};
        return true;
    }

    bool load_probes(const std::string &path, std::string &err, bool idle_only = false) {
        if (path.empty()) return true;
        std::error_code ec;
        if (fs::file_size(path, ec) > 65536 || ec) {
            err = "expected a dashboard labels file up to 64 KiB";
            return false;
        }
        std::string text;
        JsonValue labels;
        if (!read_text_file(path, text, err) || !parse_json(text, labels, err)) return false;
        if (!labels.is_object() || labels.as_object().size() > 512) {
            err = "expected at most 512 dashboard labels";
            return false;
        }
        auto field = [&](const JsonValue &entry, const std::string &name, ActivityField &result,
                         unsigned max_length = 4) {
            const auto &spec = entry.as_string();
            const auto a = spec.find(':');
            const auto b = a == std::string::npos ? a : spec.find(':', a + 1);
            const auto bank = banks.find(spec.substr(0, a));
            uint64_t offset = 0, length = 0;
            if (b == std::string::npos || bank == banks.end() ||
                !parse_board_number(spec.substr(a + 1, b - a - 1), offset, bank->second.usable_bytes) ||
                !parse_board_number(spec.substr(b + 1), length, max_length) || !length ||
                length > bank->second.usable_bytes - offset) {
                err = "invalid dashboard monitor for " + name + ", expected BANK:OFFSET:LENGTH";
                return false;
            }
            result = {bank->second.data.data() + offset, static_cast<unsigned>(length)};
            return true;
        };
        if (!idle_only) {
            const auto &panel = labels.at("$panel");
            if (labels.has("$panel") && (!panel.is_object() || !panel.at("details").is_bool())) {
                err = "$panel requires a boolean details flag";
                return false;
            }
            detailed = panel.at("details").as_bool();
        }
        if (detailed && !idle_only) {
            const auto &panel = labels.at("$panel");
            if (panel.has("phase") && !field(panel.at("phase"), "phase", phase, 1)) return false;
            if (panel.has("simulation") && !field(panel.at("simulation"), "simulation", simulation)) return false;
            if (panel.has("phase_names")) {
                const auto &names = panel.at("phase_names");
                if (!phase.bytes || !names.is_array() || names.as_array().size() > 256 ||
                    std::any_of(names.as_array().begin(), names.as_array().end(),
                        [](const auto &n){return !n.is_string() || n.as_string().size() > 80;})) {
                    err = "phase_names needs a phase field and at most 256 names of up to 80 bytes";
                    return false;
                }
            }
            for (const auto &inst : lock_doc.at("instances").as_array()) {
                auto role = inst.at("role").as_string();
                if (role != "cpu" && role != "sub_cpu" && role != "audio_cpu") continue;
                auto backend = inst.at("backend_kind").as_string();
                roster.push_back({inst.at("instance_id").as_string(), role, backend,
                                  inst.at("clock_hz").as_u64(), inst.at("disabled").as_bool(),
                                  backend_is_implemented(backend)});
            }
            std::sort(roster.begin(), roster.end(), [](const auto &a, const auto &b){return a.id < b.id;});
        }
        for (const auto &[id, label] : labels.as_object()) {
            if (label.has("idle_begin") || label.has("idle_end")) {
                const auto &lo = label.at("idle_begin"), &hi = label.at("idle_end");
                const bool active = is_cpu_active(id);
                if (!active || !lo.is_int() || !hi.is_int() || lo.as_int() < 0 ||
                    lo.as_int() >= hi.as_int() || hi.as_int() > (int64_t{1} << 32)) {
                    err = "expected an active CPU and integer 0 <= idle_begin < idle_end <= 2^32 for " + id;
                    return false;
                }
                idle_profiles[id] = {lo.as_u64(), hi.as_u64()};
            }
            if (idle_only) continue;
            if (detailed && (label.has("request") || label.has("reply"))) {
                auto &job = jobs[id];
                if (!field(label.at("request"), id + " request", job.request) ||
                    !field(label.at("reply"), id + " reply", job.reply)) return false;
                if (job.request.width != job.reply.width ||
                    std::none_of(roster.begin(), roster.end(), [&](const auto &c){return c.id == id;})) {
                    err = "job needs a locked processor and matching request and reply widths: " + id;
                    return false;
                }
                if (label.has("tag_mask")) {
                    const auto mask = label.at("tag_mask").as_u64(0);
                    if (!mask || mask >= (uint64_t(1) << (8 * job.reply.width))) {
                        err = "invalid job tag mask: " + id;
                        return false;
                    }
                    job.tag_mask = uint32_t(mask);
                }
                job.last_tag = job.reply.value();
                job.sample(0);
            }
            if (label.has("monitor")) {
                ActivityField bytes;
                if (!field(label.at("monitor"), id, bytes, 4096)) return false;
                auto &probe = probes[id];
                probe.bytes = bytes.bytes;
                probe.previous.assign(probe.bytes, probe.bytes + bytes.width);
            }
        }
        return true;
    }

    ActivityFrame activity_frame(uint64_t now_ns) {
        ActivityFrame f;
        f.time_ns = now_ns;
        if (detailed) {
            f.publications = play_frames;
            f.last_interval_ns = last_interval_ns;
            f.roster = roster;
            f.phase = phase.value();
            f.simulation = simulation.value();
            f.gpu = {ps1_gpu_present, ps1_gpu.pending(), ps1_gpu.gp0_submitted,
                     ps1_gpu.gp0_completed, ps1_gpu.gp0_aborted, ps1_gpu.triangles,
                     ps1_gpu.rectangles, ps1_gpu.pixels_written, ps1_gpu.texture_words * 2};
            f.gpu.dreamcast = pvr_present;
            f.gpu.pvr_pixels = pvr.pixels_read;
            f.gpu.ta = ta_present;
            f.gpu.ta_tiles = ta.raster.tiles;
            f.gpu.ta_triangles = ta.triangles;
            f.gpu.ta_pixels = ta.raster.pixels;
            f.gpu.ta_texture_reads = ta.raster.texture_reads;
            f.gpu.pvr_commands = pvr.register_writes;
            f.gpu.saturn = has_saturn_video;
            f.gpu.vdp1_sprites = vdp1.sprites;
            f.gpu.sega32x = has_32x_video;
            f.gpu.overlay_swaps = vdp32x.swaps;
            if (pce_mixed) {
                f.gpu.pce_mixed = true;
                f.gpu.scroll_x = pce_video.regs[7];
                f.gpu.scroll_y = pce_video.regs[8];
                f.gpu.vdc_writes = pce_video.vdc_writes;
                f.gpu.vce_writes = pce_video.vce_writes;
                f.gpu.vdp_ctrl_writes = vdp.ctrl_writes;
                f.gpu.vdp_data_writes = vdp.data_writes;
            }
            if (mdec_present && ps1_dma.working(now_ns)) {
                f.gpu.movie = true;
                f.gpu.squares = ps1_dma.decoder.squares;
                f.gpu.codes = 4 * ps1_dma.decoder.words_in;
                f.gpu.decoded = 4 * ps1_dma.decoder.words_out;
                f.gpu.uploaded = 4 * ps1_dma.words[Ps1Dma::Gpu];
            }
        }
        auto cpu = [&](const std::string &id, const RationalClock &clock) {
            const auto writes = id == spc700_id ? spc700.store_count : store_counts[id];
            auto it = probes.find(id);
            f.cpus.push_back({id, clock.hz, clock.cycles, writes,
                              it == probes.end() ? writes : it->second.changes, it != probes.end()});
            if (auto job = jobs.find(id); job != jobs.end()) f.cpus.back().job = job->second.state;
            if (auto p = idle_profiles.find(id); p != idle_profiles.end()) f.cpus.back().profile = p->second;
        };
        if (m68k_active) cpu(m68k_id, m68k_clock);
        if (cpu_6507_active) cpu(cpu_6507_id, cpu_6507_clock);
        if (spc700_active) cpu(spc700_id, spc700_clock);
        if (cpu_nes_active) cpu(cpu_nes_id, cpu_nes_clock);
        if (sh4_active) cpu(sh4_id, sh4_clock);
        if (z80_active) cpu(z80_id, z80_clock);
        for (auto *ec : extra_cpu_order) if (ec->active) {
            cpu(ec->instance_id, ec->clock);
            if (detailed && ec->mips && ec->mips->gte_enabled) {
                const auto &gte = ec->mips->gte;
                f.cpus.push_back({"ps1.gte_cop2", ec->clock.hz, gte.cycles, gte.writes,
                                  gte.commands, true, {}, true});
            }
        }
        for (const auto &[id, bank] : banks) {
            const auto &a = bank.activity;
            uint64_t reads = bank.read_count, writes = bank.write_count;
            // These masters bypass the main decoder. Account for them here
            // before the legacy end-of-run bank synchronization.
            if (id == "ps1.vram_1m") {
                reads += ps1_gpu.vram_reads;
                writes += ps1_gpu.pixels_written;
            } else if (id == "snes.aram_64k") {
                reads += spc700.aram_reads + spc700.dsp.aram_reads;
                writes += spc700.aram_writes + spc700.dsp.aram_writes;
            }
            if (!a.populated && !reads && !writes) continue;
            f.banks.push_back({id, a.capacity, a.populated, a.loaded, a.written, reads, writes,
                               a.read_end, a.write_end, a.read_end_known, a.read_bytes, a.written_bytes});
        }
        return f;
    }

    JsonValue activity_report() {
        JsonValue doc;
        doc["schema_version"] = "boothush.board_activity.v1";
        doc["board_id"] = board_id;
        doc["lock_sha256"] = lock_sha256;
        doc["publications"] = play_frames;
        doc["last_publication_ns"] = last_publish_ns;
        auto f = activity_frame(boundary_ns);
        if (detailed) {
            doc["last_interval_ns"] = f.last_interval_ns;
            if (phase.bytes) doc["phase"] = uint64_t(f.phase);
            if (simulation.bytes) doc["simulation"] = uint64_t(f.simulation);
            for (const auto &chip : f.roster) {
                auto &row = doc["roster"][chip.id];
                row["role"] = chip.role;
                row["backend"] = chip.backend;
                row["disabled"] = chip.disabled;
                row["registered"] = chip.implemented;
                row["clock_hz"] = chip.hz;
            }
            if (!raster_ports.empty()) report_raster(doc["raster"]);
            if (pvr_present) doc["gpus"]["dreamcast.pvr2_clx2"] = pvr_report();
            if (has_saturn_background) doc["gpus"]["saturn.vdp2"] = vdp2_report();
            if (has_saturn_video) doc["gpus"]["saturn.vdp1"] = vdp1_report();
            if (has_32x_video) doc["gpus"]["sega32x.vdp_315_5781"] = vdp32x_report();
            if (mdec_present) doc["gpus"][mdec_id] = mdec_report();
            if (f.gpu.present) {
                auto &g = doc["gpus"]["ps1.gpu"];
                g["gp0_submitted"] = f.gpu.submitted;
                g["gp0_completed"] = f.gpu.completed;
                g["gp0_aborted"] = f.gpu.aborted;
                g["gp0_pending"] = f.gpu.pending;
                g["triangles"] = f.gpu.triangles;
                g["rectangles"] = f.gpu.rectangles;
                g["pixels_written"] = f.gpu.pixels;
                g["texture_bytes_read"] = f.gpu.texture_bytes;
            }
        }
        for (const auto &cpu : f.cpus) {
            auto &row = doc["cpus"][cpu.id];
            row["clock_hz"] = cpu.hz;
            row["cycles"] = cpu.cycles;
            if (cpu.profile.end) {
                row["idle_begin"] = cpu.profile.begin;
                row["idle_end"] = cpu.profile.end;
                row["idle_cycles"] = cpu.profile.idle;
                row["non_idle_cycles"] = cpu.profile.other;
            }
            row["writes"] = cpu.writes;
            if (cpu.command_driven) row["commands"] = cpu.changes;
            else if (cpu.probed) row["changed_publications"] = cpu.changes;
            if (cpu.job.monitored) {
                row["sampled_reply_changes"] = cpu.job.changes;
                row["last_reply_change_ns"] = cpu.job.last_reply_ns;
                row["pending_at_publication"] = cpu.job.pending;
                if (cpu.job.pending) row["pending_since_ns"] = cpu.job.pending_since_ns;
            }
        }
        for (const auto &bank : f.banks) {
            auto &row = doc["banks"][bank.id];
            row["capacity_bytes"] = banks.at(bank.id).capacity_bytes;
            row["usable_bytes"] = bank.capacity;
            row["loaded_bytes"] = bank.loaded;
            row["unique_written_bytes"] = bank.written;
            row["populated_bytes"] = bank.populated;
            row["reads"] = bank.reads;
            row["writes"] = bank.writes;
            row["read_end_exclusive"] = bank.read_end_known ? JsonValue(bank.read_end) : JsonValue(nullptr);
            row["write_end_exclusive"] = bank.write_end;
            if (detailed) {
                row["read_bytes"] = bank.read_end_known ? JsonValue(bank.read_bytes) : JsonValue(nullptr);
                row["written_bytes"] = bank.written_bytes;
            }
        }
        if (activity_view) activity_view->add_profile(doc);
        return doc;
    }

    struct Monitor {
        BoardPlaySound *device = nullptr;
        unsigned channels = 1;
        uint64_t samples = 0; // For each channel.
        Sha256 hash;
        std::string error;
        bool push(const int16_t *pcm, size_t n) {
            samples += n / channels;
            hash.update(reinterpret_cast<const uint8_t *>(pcm), n * sizeof(*pcm));
            if (device) {
                // A full host queue loses this block only. Keep the stream
                // clock running and try again at the next guest boundary.
                const auto full = device->queue_full;
                if (!device->push(pcm, n) && device->queue_full == full) {
                    error = "Board audio output failed. Continuing silently.";
                    device = nullptr;
                }
            }
            return true;
        }
        std::string digest() {
            std::string out;
            for (auto byte : hash.finish()) {
                constexpr char digits[] = "0123456789abcdef";
                out += digits[byte >> 4];
                out += digits[byte & 15];
            }
            return out;
        }
    } monitor;
    bool streaming = false;
    uint32_t play_keys = 0, last_keys = UINT32_MAX;
    // The stick and the triggers, on boards whose ARM60 has a window for them.
    uint32_t play_axes = 0, play_motors = 0;
    bool axes_port = false, motors_port = false;
    uint64_t motor_writes = 0, motors_since = 0;
    uint32_t motors(uint64_t now_ns) const { return now_ns - motors_since < play_motors_ns ? play_motors : 0; }
    uint64_t key_reads = 0, play_frames = 0, last_publish_ns = 0;
    std::vector<uint8_t> play_rgb;
    std::vector<TraceEvent> trace;
    uint64_t trace_next_id = 1;
    uint64_t trace_dropped = 0;
    bool coalesce_polls = false;
    uint64_t trace_coalesced = 0;
    // One previous retained row per poll stream. Indices survive vector growth.
    std::array<size_t, 2> last_poll{kLongTraceEvents, kLongTraceEvents};
    BusFault fault;

    // Helper counters
    uint64_t decoder_transactions = 0;
    uint64_t spc_bridge_transactions = 0;
    uint64_t bank_selector_writes = 0;

    // Optional live video frame capture (--video-fps N)
    uint32_t video_capture_fps = 0;
    uint64_t video_from_ns = 0;  // --video-from-us: nothing is sampled before
    uint64_t next_video_capture_ns = 0;
    fs::path video_frames_dir;
    uint32_t captured_video_frames = 0;
    uint64_t video_frames_due = 0;
    JsonValue::Array video_samples;

    // Image hashes loaded
    std::map<std::string, std::string> loaded_image_hashes;
    JsonValue::Array loaded_segments;
    JsonValue::Array applied_overlays;
    std::string input_sha256;

    // Use the same logical buttons for a standalone byte port and for the
    // original ARM play controller. Connect only after image loading.
    bool player_active() const {
        const std::string cpu = player_ram ? lock_doc.at("guest_abi").at("player_io").at("cpu").as_string()
                                           : "3do.cpu_arm60";
        if (cpu == m68k_id) return m68k_active;
        if (cpu == cpu_6507_id) return cpu_6507_active;
        if (cpu == cpu_nes_id) return cpu_nes_active;
        if (cpu == sh4_id) return sh4_active;
        if (cpu == z80_id) return z80_active;
        auto other = extra_cpus.find(cpu);
        return other != extra_cpus.end() && other->second->active;
    }

    void connect_player() {
        if (player_ram) {
            play_bus = player_active();
            play_mask = 1023;
            return;
        }
        for (const auto &w : master_windows["3do.cpu_arm60"]) {
            if (w.target_id != "board.play_controls") continue;
            if (w.target_offset == play_motors_offset) motors_port = true;
            else if (!w.allow_read) continue;
            else if (w.target_offset == play_axes_offset) axes_port = true;
            else play_bus = true;
        }
    }

    bool init_from_lock(const JsonValue &lock, std::string &err) {
        lock_doc = lock;
        lock_sha256 = lock.at("lock_sha256").as_string();
        board_id = lock.at("board_id").as_string();
        const auto &abi = lock.at("guest_abi");
        aux_bus = abi.at("version").as_int() >= 19;
        if (abi.at("version").as_int() >= 9 && abi.at("play_jump_mask").as_int() == 512)
            play_mask |= 512;
        if (abi.at("play_more_mask").as_int() == play_more_buttons) play_mask |= play_more_buttons;

        // 1. Allocate all physical memory banks (single backing store per physical bank!).
        uint64_t allocated = 0;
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
                if (b.usable_bytes > 256ULL * 1024 * 1024 || (allocated += b.usable_bytes) > 512ULL * 1024 * 1024) {
                    err = "memory exceeds 256 MiB per bank or 512 MiB total runner limit: " + id;
                    return false;
                }
                if (track_activity) b.activity.capacity = b.usable_bytes;
                b.data.assign(static_cast<size_t>(b.usable_bytes), 0);
                b.live_written_bitmap.assign((static_cast<size_t>(b.usable_bytes) + 127) / 128, 0);
                banks.emplace(id, std::move(b));
            } else if (bk == "m68000_moira") {
                // The fixed reset/ROM path below belongs to the Genesis socket.
                // Other 68000s use their own image and reset vectors even when
                // selected as the board's boot CPU.
                if (id == "genesis.cpu_m68000") {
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
                    if (id == "snes.cpu_5a22" || id == "snes.addon_sa1")
                        ec->c6502->variant = Cpu6502::Variant::Emulation816;
                    else if (id == "pce.cpu_huc6280" || id == "lynx.mikey_cpu")
                        ec->c6502->variant = Cpu6502::Variant::Cmos;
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
            } else if ((bk == "n64_rsp_scalar" && id == "n64.rsp") ||
                       (bk == "jaguar_gpu" && id == "jaguar.tom_gpu")) {
                auto ec = std::make_unique<ExtraCpu>();
                ec->instance_id = id;
                ec->backend_kind = bk;
                ec->clock = {0, inst.at("clock_hz").as_u64(1)};
                ec->big_endian = true;
                if (id == "n64.rsp") ec->rsp = std::make_unique<CpuRsp>();
                else ec->jag = std::make_unique<JaguarGpu>();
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
            } else if (bk == "genesis_psg_sn76489" && id == "genesis.psg_sn76489") {
                psg.chip_hz = inst.at("clock_hz").as_u64(3579545);
            } else if (bk == "genesis_psg_sn76489") {
                extra_psgs[id].reset();
                extra_psgs[id].chip_hz = inst.at("clock_hz").as_u64(0);
            } else if (bk == "gb_apu") {
                gb_apus[id].reset();
            } else if (bk == "atari_pokey") {
                pokeys[id].reset();
                pokeys[id].chip_hz = inst.at("clock_hz").as_u64(0);
            } else if (bk == "sega32x_pwm") {
                pwms[id].reset();
            } else if (bk == "ps1_spu") {
                ps1_spus[id].reset();
            } else if (bk == "ay3_8914") {
                ay_psgs[id].reset();
                ay_psgs[id].chip_hz = inst.at("clock_hz").as_u64(0);
            } else if (bk == "wavetable_psg") {
                auto &psg_device = wave_psgs[id];
                psg_device.huc6280 = id == "pce.psg_huc6280";
                psg_device.reset();
            } else if (bk == "lynx_mikey_audio") {
                mikey_audios[id].reset();
            } else if (bk == "odyssey2_audio") {
                o2_audios[id].reset();
            } else if (bk == "console_dsp_audio") {
                dsp_audios[id].reset();
            } else if (bk == "aica_sampler") {
                samplers.try_emplace(id);
            } else if (bk == "atari2600_tia_audio" && id != "atari2600.tia_audio") {
                extra_tias[id].reset();
            } else if (bk == "helper_mailbox" && id != "dreamcast.tmu0" &&
                       id != "board.bridge_m68k_to_z80" && id != "board.bridge_m68k_to_nes") {
                extra_mailboxes[id] = SimpleMailbox{};
            } else if (bk == "nes_apu") {
                nes_apu_present = true;
            } else if (bk == "pce_vdc" && id == "pce.vdc_huc6270") {
                pce_vdc = true;
            } else if (bk == "pce_vce" && id == "pce.vce_huc6260") {
                pce_vce = true;
            } else if (bk == "genesis_vdp") {
                vdp_present = true;
            } else if (bk == "ps1_gpu" && id == "ps1.gpu") {
                ps1_gpu_present = true;
            } else if (bk == "ps1_mdec" && id == mdec_id) {
                mdec_present = true;
            } else if (bk == "ps1_dma" && id == ps1_dma_id) {
                ps1_dma_present = true;
            } else if ((bk == "pvr2_display" || bk == "pvr2_ta") && id == "dreamcast.pvr2_clx2") {
                ta_present = bk == "pvr2_ta";
                pvr_present = true;
            } else if (auto slot = raster_slot(bk); slot != raster_count) {
                raster_ports[id].slot = slot;
            } else if (bk == "saturn_vdp2" && id == "saturn.vdp2") {
                has_saturn_background = true;
            } else if (bk == "saturn_vdp1" && id == "saturn.vdp1") {
                has_saturn_video = true;
            } else if (bk == "sega32x_vdp_direct" && id == "sega32x.vdp_315_5781") {
                has_32x_video = true;
            } else if (bk == "helper_bank_selector") {
                bank_selectors[id] = 0;
            } else if (bk == "media_drive") {
                media.present = true;
            }
        }

        if (media.present) {
            for (size_t i = 0; i < media_targets.size(); ++i) {
                const auto bank = banks.find(media_targets[i]);
                if (bank != banks.end()) media.banks[i] = &bank->second;
            }
            media.battery = &battery;
        }
        for (auto &[id, sampler] : samplers) {
            const auto ram = banks.find(aica_memory_id);
            if (ram == banks.end() || ram->second.read_only || ram->second.data.size() != aica_memory_bytes) {
                err = id + " requires writable sound memory " + aica_memory_id;
                return false;
            }
            sampler.ram = &ram->second;
        }
        // Small machines have no output contract. There the sources decide.
        stereo = !samplers.empty() || lock.at("output_contracts").at("audio").at("channels").as_int(1) == 2;
        for (auto &[id, port] : raster_ports) {
            const auto &binding = raster_sockets[port.slot];
            auto attach = [&](const char *name, MemoryBank *&dst) {
                auto found = banks.find(name);
                if (found == banks.end() || found->second.read_only) {
                    err = id + " requires writable local memory " + name;
                    return false;
                }
                dst = &found->second;
                return true;
            };
            if (!attach(binding.bank, port.io.bank) ||
                (binding.second && !attach(binding.second, port.io.second))) return false;
        }
        if (!cartridges.init(lock, banks, err)) return false;
        if (abi.has("player_io")) {
            const auto &port = abi.at("player_io");
            auto bank = banks.find(port.at("memory").as_string());
            const auto offset = port.at("offset").as_u64();
            if (bank == banks.end() || bank->second.read_only ||
                offset > bank->second.data.size() || 320 * 240 > bank->second.data.size() - offset) {
                err = "player_io requires a complete 320x240 RGB332 surface in writable RAM";
                return false;
            }
            pce_mixed = port.at("video").as_string() == "pce_genesis";
            player_ram = &bank->second;
            player_offset = static_cast<size_t>(offset);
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
            if (am.has("register_layout")) {
                if (am.at("register_layout").as_string() != "master-endian-v1" ||
                    !(coproc_addons.count(w.target_id) || dsp_audios.count(w.target_id) ||
                      bank_selectors.count(w.target_id))) {
                    err = "unsupported register_layout on " + w.target_id;
                    return false;
                }
                w.master_endian_registers = true;
            }
            if (am.has("allowed_widths") && am.at("allowed_widths").is_array()) {
                w.width_mask = 0;
                for (const auto &aw : am.at("allowed_widths").as_array()) {
                    int64_t bytes = aw.as_int(0);
                    if (bytes == 1) w.width_mask |= 1;
                    else if (bytes == 2) w.width_mask |= 2;
                    else if (bytes == 4) w.width_mask |= 4;
                }
            }
            if (!cartridges.route(w.target_id, w.target_offset, w.size, w.width_mask, w.cartridge) ||
                (w.cartridge != CartridgeBus::Kind::None && (w.bank_count || w.bank_size || w.alias_mask))) {
                err = "invalid cartridge window: " + w.target_id;
                return false;
            }
            master_windows[w.master_id].push_back(std::move(w));
        }

        if (pce_vdc || pce_vce) {
            auto *ram = banks.count("pce.vram_64k") ? &banks.at("pce.vram_64k") : nullptr;
            if (pce_vdc && (!ram || ram->data.size() < 65536)) {
                err = "PCE VDC requires 64 KiB VRAM";
                return false;
            }
            pce_video.reset(pce_vdc ? ram->data.data() : nullptr, ram,
                pce_mixed ? &banks.at("genesis.vram_64k") : nullptr,
                pce_mixed ? &banks.at("genesis.cram_128b") : nullptr);
        }

        // Wire VDP directly to board's physical VRAM and CRAM banks (no duplicate store).
        if (vdp_present && banks.count("genesis.vram_64k") && banks.count("genesis.cram_128b")) {
            if (banks.at("genesis.vram_64k").usable_bytes < 65536 || banks.at("genesis.cram_128b").usable_bytes < 128) {
                err = "Genesis VDP requires 64 KiB VRAM and 128 bytes CRAM";
                return false;
            }
            vdp.reset(banks["genesis.vram_64k"].data.data(), banks["genesis.cram_128b"].data.data());
        }
        if (ps1_gpu_present) {
            auto bank = banks.find("ps1.vram_1m");
            if (bank == banks.end() || bank->second.usable_bytes != 1048576) {
                err = "PS1 GPU requires its 1 MiB physical VRAM bank";
                return false;
            }
            ps1_gpu.reset(bank->second.data.data(), bank->second.live_written_bitmap.data(),
                          track_activity ? &bank->second.activity : nullptr);
            ps1_gpu.wide_allowed = pvr_present;
        }
        if (mdec_present || ps1_dma_present) {
            const auto ram = banks.find(ps1_ram_id);
            if (!mdec_present || !ps1_dma_present || !ps1_gpu_present || !pvr_present || ram == banks.end() ||
                ram->second.read_only || ram->second.data.size() != ps1_ram_bytes) {
                err = "the PS1 motion decoder requires its DMA channels, main memory and GPU, and a board with 640x480 scanout";
                return false;
            }
            ps1_dma.ram = &ram->second;
            ps1_dma.gpu = &ps1_gpu;
            ps1_gpu.deep_allowed = true;
        }
        if (has_saturn_background) {
            auto it = banks.find("saturn.vdp2_vram_512k");
            if (!pvr_present || it == banks.end() || it->second.usable_bytes != 524288) {
                err = "VDP2 overlay requires PVR2 and 512 KiB of Saturn VRAM";
                return false;
            }
            vdp2.vram = &it->second;
        }
        if (has_saturn_video) {
            auto it = banks.find("saturn.vdp1_vram_512k");
            if (!pvr_present || it == banks.end() || it->second.usable_bytes != 524288) {
                err = "VDP1 overlay requires PVR2 and 512 KiB of Saturn VRAM";
                return false;
            }
            saturn_vram = &it->second;
        }
        if (has_32x_video) {
            for (int i = 0; i < 2; ++i) {
                auto it = banks.find(i ? "sega32x.fb_dram_1_128k" : "sega32x.fb_dram_0_128k");
                if (!pvr_present || it == banks.end() || it->second.usable_bytes != 131072) {
                    err = "32X direct overlay requires PVR2 and two 128 KiB framebuffers";
                    return false;
                }
                fb32x[i] = &it->second;
            }
        }
        if (pvr_present && (!ps1_gpu_present || !banks.count("dreamcast.vram_8m") ||
                            banks.at("dreamcast.vram_8m").usable_bytes != 8388608)) {
            err = "PVR2 keyed display requires 8 MiB of Dreamcast VRAM and the PS1 GPU";
            return false;
        }
        if (ta_present) ta_vram = &banks.at("dreamcast.vram_8m");
        if (track_activity && banks.count("snes.aram_64k")) spc700.dsp.activity = &banks.at("snes.aram_64k").activity;
        riot.reset();
        tia.reset();
        ym2612.reset();
        psg.reset();
        return true;
    }

    void record_trace(uint64_t time_ns, const std::string &master, const std::string &device,
                      const std::string &op, uint32_t pc, uint32_t addr, uint32_t val,
                      uint8_t width, uint32_t waits, const std::string &note = "") {
        size_t *previous = nullptr;
        const auto sequence = trace_next_id + trace_dropped + trace_coalesced;
        if (coalesce_polls) {
            if (op == "read_io" && note == "RIOT_SWCHA") previous = &last_poll[0];
            if (op == "spc_port_read") previous = &last_poll[1];
            if (previous && *previous < trace.size()) {
                auto &row = trace[*previous];
                if (row.pc == pc && row.address == addr && row.value == val &&
                    row.width == width && row.waits == waits && row.master == master &&
                    row.device == device && row.note == note) {
                    ++row.repetitions;
                    ++trace_coalesced;
                    row.last_time_ns = time_ns;
                    row.last_event = sequence;
                    return;
                }
            }
            // A changed observation always ends a run, even after overflow.
            if (previous) *previous = trace.size();
        }
        if (trace.size() >= (pvr_present ? kLongTraceEvents : kMaxTraceEvents)) {
            ++trace_dropped;
            return;
        }
        trace.push_back({trace_next_id++, time_ns, master, device, op, pc, addr, val, width, waits, note});
        trace.back().first_event = sequence;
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

    // Only cache a plain byte latch if it wins the normal decoder.
    bool plain_poll(const AddrWindow &w) const {
        return w.base <= UINT32_MAX && w.allow_read && (w.width_mask & 1) &&
            w.via_id.empty() && w.byte_lane.empty() && !w.alias_mask && !w.target_offset &&
            !w.bank_register && !w.bank_size && !w.bank_count && !w.master_endian_registers &&
            w.cartridge == CartridgeBus::Kind::None &&
            find_window(w.master_id, static_cast<uint32_t>(w.base), 1) == &w;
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
        if (master == m68k_id && m68k) return m68k->instruction_pc;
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
        if (w->sound) flush_sound();
        if (w->via_id == "board.addr_decoder_m68k") ++decoder_transactions;
        // A timer-only wait may run ahead of an active peer. Every other
        // decoded read disqualifies it, even one with no side effects.
        if (warp_idle && !(m68k && m68k->idle_rom_window == w) &&
            !(player_ram && play_bus && pce_mixed && width == 1 &&
              addr - w->base == 3 && w->target_id == "board.player_io"))
            step_io_reads |= 16;

        // Banked window out-of-range check BEFORE side effects
        if (w->bank_count > 0 && w->bank_size > 0) {
            uint32_t sel = bank_selectors.count(w->via_id) ? bank_selectors[w->via_id] : 0;
            if (sel >= w->bank_count) {
                trigger_fault("bank_out_of_range", master, w->target_id, w->via_id, "read",
                              "selected bank index exceeds usable bank_count", pc, addr, width, now_ns);
                return 0;
            }
        }

        if (w->cartridge != CartridgeBus::Kind::None) {
            step_io_reads |= 8; // Can depend on the current bus time.
            const auto local = static_cast<uint16_t>(addr - w->base + w->target_offset);
            uint8_t value = 0;
            if (!cartridges.read(w->cartridge, local, now_ns, value)) {
                trigger_fault("unmapped_device_register", master, w->target_id, w->via_id, "read",
                              "cartridge register is not readable", pc, addr, width, now_ns);
                return 0;
            }
            if (CartridgeBus::trace_read(w->cartridge, local))
                record_trace(now_ns, master, w->target_id, "cart_read", pc, addr, value, width, waits_out);
            return value;
        }

        if (w->target_id == "n64.rsp" || w->target_id == "jaguar.tom_gpu") {
            step_io_reads |= 8;
            auto it = extra_cpus.find(w->target_id);
            const auto off = uint32_t(addr - w->base);
            if (it != extra_cpus.end() && it->second->active) {
                auto &ec = *it->second;
                if (ec.rsp && ((width == 4 && !off) || (width == 1 && off == 3))) return ec.rsp->status();
                uint32_t value;
                if (ec.jag && ec.jag->read_control(off, width, value)) return value;
            }
            trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                          "unavailable processor or invalid control register", pc, addr, width, now_ns);
            return 0;
        }
        if (media.present && addr >= media_base && addr < media_base + media_size) {
            // Progress has no wake counter, so a polling loop must keep running.
            step_io_reads |= 8;
            uint32_t value = 0;
            if (width != 4 || !media.read(uint32_t(addr - w->base), value))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              "invalid media drive register", pc, addr, width, now_ns);
            return value;
        }
        if (mdec_present && (w->target_id == mdec_id || w->target_id == ps1_dma_id)) {
            step_io_reads |= 8; // Transfers and the decoder move on their own.
            const auto off = uint32_t(addr - w->base + w->target_offset);
            const bool decoder = w->target_id == mdec_id;
            uint32_t value = 0;
            if (width != 4 || !(decoder ? ps1_dma.decoder_read(off, value) : ps1_dma.read(off, value)))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              width != 4 ? "expected a word" : decoder ? ps1_dma.error : "there is no such DMA register",
                              pc, addr, width, now_ns);
            return value;
        }
        if (const auto it = samplers.find(w->target_id); it != samplers.end()) {
            step_io_reads |= 8; // Channels, monitor and timers move on their own.
            uint32_t value = 0;
            if (addr % width || !it->second.read(static_cast<uint32_t>(addr - w->base + w->target_offset), width, value))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              addr % width ? "misaligned register access" : it->second.error, pc, addr, width, now_ns);
            return value;
        }
        if (!raster_ports.empty() && addr >= raster_base && addr < raster_base + raster_count*raster_stride) {
            auto it = raster_ports.find(w->target_id);
            if (it != raster_ports.end()) {
                step_io_reads |= 8; // Local memory reads advance the port's cursor.
                uint32_t value = 0;
                if (width != 4 || !it->second.read(uint32_t(addr - w->base), value))
                    trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                                  "invalid raster data or register", pc, addr, width, now_ns);
                return value;
            }
        }
        if (has_saturn_background && w->target_id == "saturn.vdp2") {
            uint32_t value = 0;
            if (width != 2 || !vdp2.read(uint32_t(addr - w->base), value))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              "invalid VDP2 register", pc, addr, width, now_ns);
            return value;
        }
        if (has_saturn_video && w->target_id == "saturn.vdp1") {
            uint32_t value = 0;
            if (width != 2 || !vdp1.read(uint32_t(addr - w->base), value))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              "invalid VDP1 register", pc, addr, width, now_ns);
            return value;
        }
        if (has_32x_video && w->target_id == "sega32x.vdp_315_5781") {
            uint32_t value = 0;
            if (width != 2 || !vdp32x.read(uint32_t(addr - w->base), value))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              "invalid 32X VDP register", pc, addr, width, now_ns);
            return value;
        }
        if (pvr_present && w->target_id == "dreamcast.pvr2_clx2") {
            uint32_t value = 0;
            const auto reg = uint32_t(addr - w->base);
            if (width != 4 || (!pvr.read(reg, value) && !(ta_present && ta.read(reg, value))))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              "invalid PVR2 display register", pc, addr, width, now_ns);
            return value;
        }
        if (w->target_id == "ps1.gpu" && ps1_gpu_present) {
            if (width != 4 || addr - w->base != 4) {
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              "GPUSTAT is readable at GP1 only", pc, addr, width, now_ns);
                return 0;
            }
            auto value = ps1_gpu.status();
            record_trace(now_ns, master, w->target_id, "gpustat", pc, addr, value, width, waits_out);
            return value;
        }
        if (player_ram && w->target_id == "board.player_io") {
            const auto off = addr - w->base;
            if (play_bus && pce_mixed && width == 1 && off == 3) {
                step_io_reads |= 1;
                return static_cast<uint8_t>(now_ns * 60 / 1000000000ULL);
            }
            if (!play_bus || width != 1 || off > 1) {
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              "read player buttons at +0 or +1", pc, addr, width, now_ns);
                return 0;
            }
            // Low then high reads form one coherent poll even across a
            // scheduled transition. A high-only poll samples fresh input.
            if (!off || !player_high_pending)
                player_latch = play_window ? play_window->keys() : play_keys;
            player_high_pending = !off;
            ++key_reads;
            step_io_reads |= 4;
            const uint32_t value = (player_latch >> (8 * off)) & 255;
            if (value != player_last_byte[off]) {
                record_trace(now_ns, master, w->target_id, "controls_read", pc, addr, value, width, waits_out);
                player_last_byte[off] = value;
            }
            return value;
        }
        if (w->target_id == "board.play_controls") {
            auto off = w->target_offset + addr - w->base;
            if (width == 4 && off == 4) {
                step_io_reads |= 2;
                return static_cast<uint32_t>(now_ns / 1000);
            }
            if (width == 4 && off == play_axes_offset) {
                ++key_reads;
                step_io_reads |= 4;
                return play_window ? play_window->axes() : play_axes;
            }
            if ((width == 4 && off == 0) || (width == 2 && (off == 0 || off == 2))) {
                ++key_reads;
                step_io_reads |= 4;
                uint32_t keys = play_keys;
                // Live relative deltas are for the 32-bit reader. The 68000
                // samples buttons separately and must not consume its taps early.
                if (play_window && (width == 4 || off == 2)) keys = play_window->keys(width == 2);
                if (aux_bus && width == 4)
                    riot.swcha_input = uint8_t((riot.swcha_input & 15) | ((~keys & 15) << 4));
                if (width == 2) keys = (keys >> ((off == 0) ? 16 : 0)) & 0xffff;
                if (keys != last_keys) {
                    record_trace(now_ns, master, w->target_id, "controls_read", pc, addr, keys, width, waits_out);
                    last_keys = keys;
                }
                return keys;
            }
            trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                          "invalid controls offset", pc, addr, width, now_ns);
            return 0;
        }

        // Physical memory bank read
        auto bit = banks.find(w->target_id);
        if (bit != banks.end()) {
            MemoryBank &b = bit->second;
            uint64_t off = resolve_bank_offset(*w, addr);
            if (w->alias_mask && width > 1) {
                uint32_t val = 0;
                for (uint8_t i = 0; i < width; ++i) {
                    uint64_t lane = resolve_bank_offset(*w, addr + i);
                    if (lane >= b.usable_bytes) {
                        trigger_fault("memory_cap_fault", master, b.instance_id, w->via_id, "read",
                                      "read exceeds aliased bank usable_bytes", pc, addr, width, now_ns);
                        return 0;
                    }
                    val |= static_cast<uint32_t>(b.data[static_cast<size_t>(lane)]) <<
                           ((big_endian ? width - 1 - i : i) * 8);
                }
                // All lanes were valid. The physical address can wrap.
                if (track_activity)
                    for (uint8_t i = 1; i < width; ++i) b.activity.read(resolve_bank_offset(*w, addr + i), 1);
                mark_bank_read(b, off, 1);
                return val;
            }
            if (off > b.usable_bytes || width > b.usable_bytes - off) {
                trigger_fault("memory_cap_fault", master, b.instance_id, w->via_id, "read",
                              "read exceeds physical bank usable_bytes", pc, addr, width, now_ns);
                return 0;
            }
            mark_bank_read(b, off, width);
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
            step_io_reads |= 8;
            uint8_t v = riot.read(static_cast<uint16_t>(addr - w->base));
            record_trace(now_ns, master, w->target_id, "read_io", pc, addr, v, 1, waits_out, "RIOT_SWCHA");
            return v;
        }
        if (w->target_id == "atari2600.tia_co10444") {
            step_io_reads |= 8;
            return tia.read(static_cast<uint16_t>(addr - w->base));
        }
        if (w->target_id == "board.bridge_2600_to_m68k") {
            step_io_reads |= 8;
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
        if ((pce_vdc && w->target_id == "pce.vdc_huc6270") ||
            (pce_vce && w->target_id == "pce.vce_huc6260")) {
            const bool is_vdc = w->target_id == "pce.vdc_huc6270";
            const unsigned port = unsigned(addr - w->base);
            if (width != 1 || port >= (is_vdc ? 4u : 8u)) {
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              "expected PCE byte port", pc, addr, width, now_ns);
                return 0;
            }
            step_io_reads |= 8; // status reads can acknowledge video state
            auto data = is_vdc ? pce_video.read_vdc(port) : pce_video.read_vce(port);
            record_trace(now_ns, master, w->target_id, "pce_video_read", pc, addr, data, width, waits_out);
            return data;
        }
        if (w->target_id == "genesis.vdp_315_5313") {
            uint64_t rel = addr - w->base;
            if (rel >= 8) return 0; // HV counter unavailable, do not consume data.
            step_io_reads |= 8;
            auto read_word = [&]() {
                if (rel >= 4) return vdp.read_ctrl16();
                uint8_t mode = vdp.cmd_code & 0x0F;
                if (mode == 0 && vdp.vram) mark_bank_read(banks.at("genesis.vram_64k"), vdp.cmd_addr & 0xfffe, 2);
                if (mode == 8 && vdp.cram) mark_bank_read(banks.at("genesis.cram_128b"), vdp.cmd_addr & 0x7e, 2);
                return vdp.read_data16();
            };
            uint32_t value = read_word();
            if (width == 4) value = (value << 16) | read_word();
            record_trace(now_ns, master, w->target_id, rel >= 4 ? "vdp_ctrl_read" : "vdp_data_read",
                         pc, addr, value, width, waits_out);
            return value;
        }
        if (w->target_id == "board.sh4_reset_ctrl") {
            return sh4.reset_held ? 0u : 1u;
        }
        if (w->target_id == "dreamcast.tmu0") {
            step_io_reads |= 2;
            ++tmu0_reads;
            const auto us = static_cast<uint32_t>(now_ns / 1000ULL);
            // The 68000 sees two independently sampled word ports, low
            // then high. Read high/low/high and retry across a carry.
            if (master == m68k_id && width == 2)
                return ((addr - w->base) & 2u) ? us >> 16 : us & 0xFFFFu;
            return us;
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
            step_io_reads |= 8;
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
        if (w->target_id == "snes.dsp_sdsp") {
            step_io_reads |= 8;
            return spc700.dsp.read_reg(static_cast<uint8_t>(addr - w->base));
        }
        if (w->target_id == "atari2600.tia_audio") return 0u;
        if (gb_apus.count(w->target_id)) {
            step_io_reads |= 8;
            return gb_apus[w->target_id].read(static_cast<uint16_t>(0xFF00u | (addr & 0xFFu)));
        }
        if (pokeys.count(w->target_id)) return 0xFFu;
        if (pwms.count(w->target_id)) return 0u;
        if (ps1_spus.count(w->target_id)) return 0u;
        if (ay_psgs.count(w->target_id) || wave_psgs.count(w->target_id) ||
            mikey_audios.count(w->target_id) || o2_audios.count(w->target_id) ||
            extra_tias.count(w->target_id) ||
            vrc6_audios.count(w->target_id) || opll_audios.count(w->target_id) ||
            dpc_audios.count(w->target_id)) return 0u;
        bool selector = bank_selectors.count(w->target_id) != 0;
        if (selector || coproc_addons.count(w->target_id) || dsp_audios.count(w->target_id)) {
            uint32_t off = 0;
            if (!w->register_offset(addr, width, big_endian, selector ? 2 : 4, selector ? 2 : 64, off)) {
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "read",
                              "register access misaligned or outside aperture", pc, addr, width, now_ns);
                return 0;
            }
            if (selector) return (bank_selectors[w->target_id] >> (off * 8)) & (width == 1 ? 0xFFu : 0xFFFFu);
            if (coproc_addons.count(w->target_id)) return coproc_addons[w->target_id].read(off, width);
            return w->master_endian_registers ? dsp_audios[w->target_id].read(off, width) : 0u;
        }

        trigger_fault("unimplemented_device_read", master, w->target_id, w->via_id, "read",
                      "target device backend not implemented", pc, addr, width, now_ns);
        return 0;
    }

    void publish_frame(const AddrWindow &w, uint64_t now_ns, uint32_t pc, uint32_t addr,
                       uint32_t val, uint8_t width, uint32_t waits) {
        if (detailed && play_frames) last_interval_ns = now_ns - last_publish_ns;
        ++play_frames;
        last_publish_ns = now_ns;
        record_trace(now_ns, w.master_id, w.target_id, "present", pc, addr, val, width, waits);
        if (activity_view || !probes.empty() || !jobs.empty()) settle(dispatched);
        for (auto &probe : probes) probe.second.sample();
        for (auto &job : jobs) job.second.sample(now_ns);
        if (activity_view) activity_view->activity(activity_frame(now_ns));
        if (play_window) play_window->present(play_rgb, screen_width(), screen_height());
    }

    void bus_write(const std::string &master, uint32_t addr, uint8_t width, uint32_t val, bool big_endian, uint32_t &waits_out) {
        if (track_activity) ++store_counts[master];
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
        if (w->sound) flush_sound();
        ++step_bus_writes;
        if (warp_idle && !is_output_only_target(w->target_id)) ++step_wake_writes;
        if (w->via_id == "board.addr_decoder_m68k") ++decoder_transactions;

        if (w->bank_count > 0 && w->bank_size > 0) {
            uint32_t sel = bank_selectors.count(w->via_id) ? bank_selectors[w->via_id] : 0;
            if (sel >= w->bank_count) {
                trigger_fault("bank_out_of_range", master, w->target_id, w->via_id, "write",
                              "selected bank index exceeds usable bank_count", pc, addr, width, now_ns);
                return;
            }
        }

        if (w->cartridge != CartridgeBus::Kind::None) {
            const auto local = static_cast<uint16_t>(addr - w->base + w->target_offset);
            const auto value = static_cast<uint8_t>(val);
            if (!cartridges.write(w->cartridge, local, value, now_ns)) {
                trigger_fault("unmapped_device_register", master, w->target_id, w->via_id, "write",
                              "cartridge register is not writable", pc, addr, width, now_ns);
                return;
            }
            record_trace(now_ns, master, w->target_id, "cart_write", pc, addr, value, width, waits_out);
            return;
        }

        if (w->target_id == "n64.rsp" || w->target_id == "jaguar.tom_gpu") {
            auto it = extra_cpus.find(w->target_id), owner = extra_cpus.find(master);
            if (it != extra_cpus.end() && it->second->active && owner != extra_cpus.end()) {
                auto &ec = *it->second;
                const bool running = ec.released();
                const auto off = uint32_t(addr - w->base);
                bool ok = false;
                if (ec.rsp && ((width == 4 && !off) || (width == 1 && off == 3))) {
                    ec.rsp->write_status(val);
                    ok = !ec.rsp->faulted;
                } else if (ec.jag) ok = ec.jag->write_control(off, width, val);
                if (ok) {
                    gates_changed = true;
                    if (!running && ec.released()) {
                        // Round up at the exact producer clock. Sleeping processors retire
                        // no instructions, and may never rejoin before their release.
                        const auto &src = owner->second->clock;
                        const auto at = (__uint128_t(src.cycles) * ec.clock.hz + src.hz - 1) / src.hz;
                        ec.clock.cycles = std::max(ec.clock.cycles, uint64_t(at));
                        ++ec.releases;
                        record_trace(now_ns, master, w->target_id, "release", pc, addr, val, width, waits_out);
                    }
                    return;
                }
            }
            trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                          "unavailable processor or invalid control command", pc, addr, width, now_ns);
            return;
        }
        if (media.present && addr >= media_base && addr < media_base + media_size) {
            const auto off = uint32_t(addr - w->base);
            if (width != 4 || !media.write(off, val, now_ns))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                              "invalid media command, or registers changed during a transfer", pc, addr, width, now_ns);
            else if (off == MediaDrive::Command)
                record_trace(now_ns, master, w->target_id, "media_command", pc, addr, val, width, waits_out);
            return;
        }
        if (mdec_present && (w->target_id == mdec_id || w->target_id == ps1_dma_id)) {
            const auto off = uint32_t(addr - w->base + w->target_offset);
            const bool decoder = w->target_id == mdec_id;
            if (width != 4 || !(decoder ? ps1_dma.decoder_write(off, val, now_ns) : ps1_dma.write(off, val, now_ns)))
                trigger_fault(decoder ? "ps1_mdec_command" : "ps1_dma_command", master, w->target_id, w->via_id, "write",
                              width != 4 ? "expected a word" : ps1_dma.error, pc, addr, width, now_ns);
            else if (!decoder && off % 16 == 8 && off < ps1_dma_common)
                record_trace(now_ns, master, w->target_id, "dma_control", pc, addr, val, width, waits_out);
            return;
        }
        if (const auto it = samplers.find(w->target_id); it != samplers.end()) {
            auto &sampler = it->second;
            const auto commands = sampler.key_commands;
            if (addr % width || !sampler.write(static_cast<uint32_t>(addr - w->base + w->target_offset), width, val))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                              addr % width ? "misaligned register access" : sampler.error, pc, addr, width, now_ns);
            else if (sampler.key_commands != commands)
                record_trace(now_ns, master, w->target_id, "aica_keys", pc, addr, val, width, waits_out);
            return;
        }
        if (!raster_ports.empty() && addr >= raster_base && addr < raster_base + raster_count*raster_stride) {
            auto it = raster_ports.find(w->target_id);
            if (it != raster_ports.end()) {
                const auto off = uint32_t(addr - w->base);
                if (width != 4 || !it->second.write(off, val))
                    trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                                  "invalid raster command or memory extent", pc, addr, width, now_ns);
                else if (off == 0x20) {
                    // Fixed board cost per result lane, not a donor clock simulation.
                    waits_out += 8;
                    record_trace(now_ns, master, w->target_id, "raster_command", pc, addr, val, width, waits_out);
                }
                return;
            }
        }
        if (has_saturn_background && w->target_id == "saturn.vdp2") {
            if (width != 2 || !vdp2.write(uint32_t(addr - w->base), val))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                              "invalid VDP2 register", pc, addr, width, now_ns);
            else record_trace(now_ns, master, w->target_id, "vdp2_write", pc, addr, val, width, waits_out);
            return;
        }
        if (has_saturn_video && w->target_id == "saturn.vdp1") {
            if (width != 2 || !vdp1.write(uint32_t(addr - w->base), val, *saturn_vram))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                              vdp1.error ? vdp1.error : "invalid VDP1 register", pc, addr, width, now_ns);
            else record_trace(now_ns, master, w->target_id, "vdp1_write", pc, addr, val, width, waits_out);
            return;
        }
        if (has_32x_video && w->target_id == "sega32x.vdp_315_5781") {
            if (width != 2 || !vdp32x.write(uint32_t(addr - w->base), val))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                              "invalid 32X VDP configuration", pc, addr, width, now_ns);
            else record_trace(now_ns, master, w->target_id, "vdp32x_write", pc, addr, val, width, waits_out);
            return;
        }
        if (pvr_present && w->target_id == "dreamcast.pvr2_clx2") {
            const auto reg = uint32_t(addr - w->base);
            const bool fifo = ta_present && w->base == 0x10000000;
            const bool display = reg == 0x44 || reg == 0x50 || reg == 0x5c;
            if (width != 4 || !(fifo ? ta.push(val) : display ? pvr.write(reg, val) :
                               ta_present && ta.write(reg, val, *ta_vram)))
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                              ta.error ? ta.error : "invalid PVR2 configuration", pc, addr, width, now_ns);
            else if (!fifo)
                record_trace(now_ns, master, w->target_id, "pvr2_write", pc, addr, val, width, waits_out);
            return;
        }
        if (w->target_id == "ps1.gpu" && ps1_gpu_present) {
            const auto port = static_cast<unsigned>(addr - w->base);
            if (width != 4 || (port != 0 && port != 4)) {
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                              "expected a GP0 or GP1 word", pc, addr, width, now_ns);
                return;
            }
            if (!ps1_gpu.write(port, val)) {
                trigger_fault("ps1_gpu_command", master, w->target_id, w->via_id, "write",
                              ps1_gpu.error, pc, addr, width, now_ns);
                return;
            }
            if (port) record_trace(now_ns, master, w->target_id, "gp1_write", pc, addr, val, width, waits_out);
            else if (master == "3do.cpu_arm60") ++gp0_arm60;
            else if (master == ps1_cpu_id) ++gp0_r3000a;
            else ++gp0_st018;
            return;
        }
        if (player_ram && w->target_id == "board.player_io") {
            constexpr size_t pixels = 320 * 240;
            const auto &ram = player_ram->data;
            if (play_bus && pce_mixed && width == 1 && addr - w->base < 2) {
                const auto layer = addr - w->base;
                pce_video.set_gain(layer, static_cast<uint8_t>(val));
                record_trace(now_ns, master, w->target_id, layer ? "vdp_gain" : "vce_gain",
                             pc, addr, val, width, waits_out);
                return;
            }
            if (play_bus && pce_mixed && width == 1 && addr - w->base == 3) {
                pce_video.mixer = static_cast<uint8_t>(val);
                record_trace(now_ns, master, w->target_id, "video_mix", pc, addr, val, width, waits_out);
                return;
            }
            if (!play_bus || width != 1 || addr - w->base != 2 ||
                player_offset > ram.size() || pixels > ram.size() - player_offset) {
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                              "publish the RGB332 surface with a byte write at +2", pc, addr, width, now_ns);
                return;
            }
            if (pce_mixed) {
                if (!skip_video || play_window || video_capture_fps > 0 || snes_comparator) {
                    play_rgb = pce_video.compose(vdp);
                    deferred_publish = false;
                } else {
                    deferred_publish = true;
                }
                publish_frame(*w, now_ns, pc, addr, val, width, waits_out);
                return;
            }
            mark_bank_read(*player_ram, player_offset, pixels);
            play_rgb.resize(pixels * 3);
            for (size_t i = 0; i < pixels; ++i) {
                const auto pixel = ram[player_offset + i];
                play_rgb[3*i]     = uint8_t((pixel >> 5) * 255 / 7);
                play_rgb[3*i + 1] = uint8_t(((pixel >> 2) & 7) * 255 / 7);
                play_rgb[3*i + 2] = uint8_t((pixel & 3) * 85);
            }
            publish_frame(*w, now_ns, pc, addr, val, width, waits_out);
            return;
        }
        if (w->target_id == "board.play_controls") {
            if (width == 4 && w->target_offset + addr - w->base == play_motors_offset) {
                if (val > 0xffff) {
                    trigger_fault("invalid_register_value", master, w->target_id, w->via_id, "write",
                                  "each motor takes one byte", pc, addr, width, now_ns);
                    return;
                }
                if (val != play_motors)
                    record_trace(now_ns, master, w->target_id, "motors_write", pc, addr, val, width, waits_out);
                play_motors = val;
                motors_since = now_ns;
                ++motor_writes;
                if (play_window) play_window->motors(val);
                return;
            }
            // A release strobe publishes the completed surface, including its HUD.
            // The guest may start overwriting VRAM immediately after this write.
            auto bank = banks.find("dreamcast.vram_8m");
            constexpr size_t pixels = 160 * 120;
            if (width != 4 || w->target_offset + addr - w->base != 8 || !play_bus ||
                (!ps1_gpu_present && (bank == banks.end() || bank->second.data.size() < pixels * 4))) {
                trigger_fault("invalid_display_route", master, w->target_id, w->via_id, "write",
                              "expected a routed frame publication", pc, addr, width, now_ns);
                return;
            }
            if (ps1_gpu_present) {
                // Summarize the command stream per publication. Individual
                // texture words would exhaust the bounded trace in seconds.
                if (pvr_present) {
                    const auto scanned = pvr.pixels_read;
                    if (!pvr.present(bank->second.data, track_activity ? &bank->second.activity : nullptr,
                                     ps1_gpu, play_rgb, has_saturn_background ? &vdp2 : nullptr)) {
                        trigger_fault("invalid_display_route", master, "dreamcast.pvr2_clx2", w->via_id, "read",
                                      "PVR2 scanout off or beyond VRAM", pc, addr, width, now_ns);
                        return;
                    }
                    bank->second.read_count += pvr.pixels_read - scanned; // None behind a 24-bit picture.
                    if (ta_present && !ta.publish(bank->second, play_rgb)) {
                        trigger_fault("invalid_display_route", master, "dreamcast.pvr2_clx2", w->via_id,
                                      "read", "invalid TA overlay", pc, addr, width, now_ns);
                        return;
                    }
                    if (has_saturn_video && !vdp1.publish(play_rgb)) {
                        trigger_fault("invalid_display_route", master, "saturn.vdp1", w->via_id,
                                      "read", "invalid VDP1 overlay", pc, addr, width, now_ns);
                        return;
                    }
                    if (has_32x_video) {
                        auto &a = *fb32x[0], &b = *fb32x[1];
                        const uint64_t old0 = vdp32x.bank_reads[0], old1 = vdp32x.bank_reads[1];
                        if (!vdp32x.publish(a.data, b.data, track_activity ? &a.activity : nullptr,
                                            track_activity ? &b.activity : nullptr, play_rgb)) {
                            trigger_fault("invalid_display_route", master, "sega32x.vdp_315_5781",
                                          w->via_id, "read", "invalid 32X overlay", pc, addr, width, now_ns);
                            return;
                        }
                        a.read_count += vdp32x.bank_reads[0] - old0;
                        b.read_count += vdp32x.bank_reads[1] - old1;
                    }
                    if (aux_bus && vdp_present && vdp.vram && vdp.cram) {
                        composite_insets(play_rgb, vdp, tia, banks.at("genesis.vram_64k"),
                                         banks.at("genesis.cram_128b"));
                    }
                    ++composite_frames;
                } else play_rgb = ps1_gpu.render_rgb24();
                record_trace(now_ns, master, "ps1.gpu", "gp0_words_since_present", pc, addr,
                             static_cast<uint32_t>(ps1_gpu.gp0_words - gp0_at_present), width, waits_out);
                gp0_at_present = ps1_gpu.gp0_words;
            } else {
                const auto &data = bank->second.data;
                play_rgb.resize(pixels * 4 * 3);
                for (size_t y = 0; y < 120; ++y) {
                    auto *dst = play_rgb.data() + 2 * y * 320 * 3;
                    for (size_t x = 0; x < 160; ++x) {
                        const auto *rgb = data.data() + (y * 160 + x) * 4;
                        for (size_t j = 0; j < 3; ++j) dst[6*x+j] = dst[6*x+3+j] = rgb[j];
                    }
                    std::memcpy(dst + 320 * 3, dst, 320 * 3);
                }
            }
            publish_frame(*w, now_ns, pc, addr, val, width, waits_out);
            return;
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
            if (w->alias_mask && width > 1) {
                // Resolve all lanes before writing any, including a transfer
                // spanning the end of a mirrored or sparsely decoded bank.
                std::array<uint64_t, 4> lanes{};
                for (uint8_t i = 0; i < width; ++i) {
                    lanes[i] = resolve_bank_offset(*w, addr + i);
                    if (lanes[i] >= b.usable_bytes) {
                        trigger_fault("memory_cap_fault", master, b.instance_id, w->via_id, "write",
                                      "write exceeds aliased bank usable_bytes", pc, addr, width, now_ns);
                        return;
                    }
                }
                for (uint8_t i = 0; i < width; ++i) {
                    b.data[static_cast<size_t>(lanes[i])] = static_cast<uint8_t>(val >> ((big_endian ? width - 1 - i : i) * 8));
                    mark_bank_range(b, lanes[i], 1);
                }
                ++b.write_count;
                return;
            }
            if (off > b.usable_bytes || width > b.usable_bytes - off) {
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
        if ((pce_vdc && w->target_id == "pce.vdc_huc6270") ||
            (pce_vce && w->target_id == "pce.vce_huc6260")) {
            const bool is_vdc = w->target_id == "pce.vdc_huc6270";
            const unsigned port = unsigned(addr - w->base);
            if (width != 1 || port >= (is_vdc ? 4u : 8u)) {
                trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                              "expected PCE byte port", pc, addr, width, now_ns);
                return;
            }
            if (is_vdc) pce_video.write_vdc(port, uint8_t(val));
            else pce_video.write_vce(port, uint8_t(val));
            record_trace(now_ns, master, w->target_id, "pce_video_write", pc, addr, val, width, waits_out);
            return;
        }
        if (w->target_id == "genesis.vdp_315_5313") {
            uint64_t rel = addr - w->base;
            if (rel < 4) {
                auto write_word = [&](uint16_t data) {
                    uint8_t mode = vdp.cmd_code & 0x0F;
                    uint16_t address = vdp.cmd_addr;
                    vdp.write_data16(data);
                    if (mode == 1 && vdp.vram) mark_bank_write(banks.at("genesis.vram_64k"), address & 0xFFFE, 2);
                    if (mode == 3 && vdp.cram) mark_bank_write(banks.at("genesis.cram_128b"), address & 0x7E, 2);
                };
                if (width == 4) write_word(static_cast<uint16_t>(val >> 16));
                write_word(static_cast<uint16_t>(val));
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
                gates_changed = true;
                sh4.release_reset(sh4_entry_pc, sh4_init_sp);
                ++sh4_reset_releases;
                record_trace(now_ns, master, w->target_id, "sh4_reset_release", pc, addr, val & 0xFF, width, waits_out,
                             "entry_pc=" + std::to_string(sh4_entry_pc));
            } else if ((val & 1u) == 0 && sh4_active) {
                gates_changed = true;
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
        if (w->target_id == "snes.dsp_sdsp") {
            if (!spc700.aram) {
                trigger_fault("missing_aram", master, w->target_id, w->via_id, "write",
                              "S-DSP requires 64 KiB ARAM", pc, addr, width, now_ns);
                return;
            }
            spc700.dsp.write_reg(static_cast<uint8_t>(addr - w->base), static_cast<uint8_t>(val), spc700.aram);
            record_trace(now_ns, master, w->target_id, "sdsp_write", pc, addr, val, width, waits_out);
            return;
        }
        if (w->target_id == "atari2600.tia_audio") {
            const auto reg = static_cast<uint16_t>(addr - w->base);
            if (reg >= 0x15 && reg <= 0x1A) {
                tia.write(reg, static_cast<uint8_t>(val));
                record_trace(now_ns, master, w->target_id, "tia_audio_write", pc, addr, val, width, waits_out);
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
            gb_apus[w->target_id].write(static_cast<uint16_t>(0xFF00u | (addr & 0xFFu)), static_cast<uint8_t>(val));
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
            auto &spu = ps1_spus.at(w->target_id);
            const auto offset = static_cast<uint32_t>(addr - w->base);
            spu.write16(offset, static_cast<uint16_t>(val));
            if (width == 4) spu.write16(offset + 2, static_cast<uint16_t>(val >> 16));
            record_trace(now_ns, master, w->target_id, "ps1_spu_write", pc, addr, val, width, waits_out);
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
        bool selector = bank_selectors.count(w->target_id) != 0;
        uint32_t off = 0;
        if ((selector || dsp_audios.count(w->target_id) || coproc_addons.count(w->target_id)) &&
            !w->register_offset(addr, width, big_endian, selector ? 2 : 4, selector ? 2 : 64, off)) {
            trigger_fault("invalid_register_access", master, w->target_id, w->via_id, "write",
                          "register access misaligned or outside aperture", pc, addr, width, now_ns);
            return;
        }
        if (dsp_audios.count(w->target_id)) {
            dsp_audios[w->target_id].write(off, val, width);
            record_trace(now_ns, master, w->target_id, "dsp_audio_write", pc, addr, val, width, waits_out);
            return;
        }
        if (extra_tias.count(w->target_id)) {
            extra_tias[w->target_id].write(static_cast<uint16_t>(addr - w->base), static_cast<uint8_t>(val & 0xFF));
            record_trace(now_ns, master, w->target_id, "tia_audio_write", pc, addr, val & 0xFF, 1, waits_out);
            return;
        }
        if (coproc_addons.count(w->target_id)) {
            if (!coproc_addons[w->target_id].write(off, val, width)) {
                trigger_fault("unsupported_addon_command", master, w->target_id, w->via_id, "write",
                              "unsupported cartridge command", pc, addr, width, now_ns);
                return;
            }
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
        if (selector) {
            ++bank_selector_writes;
            uint32_t &sel = bank_selectors[w->target_id];
            if (width == 1) {
                if (off == 0) sel = (sel & 0xFF00u) | (val & 0xFFu);
                else sel = (sel & 0x00FFu) | ((val & (w->master_endian_registers ? 0xFFu : 0x07u)) << 8);
            } else {
                sel = val & 0xFFFFu;
            }
            record_trace(now_ns, master, w->target_id, "bank_select", pc, addr, sel, width, waits_out);
            return;
        }

        trigger_fault("unimplemented_device_write", master, w->target_id, w->via_id, "write",
                      "target device backend not implemented", pc, addr, width, now_ns);
    }

    bool bind_audio(const std::string &master, const std::string &id, const RationalClock &clock,
                    SoundTicks &ticks, std::string &err) {
        const auto &windows = master_windows[master];
        const bool genesis_byte_port = master != m68k_id &&
            (id == "genesis.fm_ym2612" || id == "genesis.psg_sn76489");
        if (std::none_of(windows.begin(), windows.end(), [&](const AddrWindow &w) {
                return w.target_id == id && w.allow_write && (!genesis_byte_port || (w.width_mask & 1));
            })) {
            err = "no writable audio route from " + master + " to " + id;
            return false;
        }
        // The 68000 bridge is a second writer when the native owner runs.
        // In that case keep the original clock, independent of image order.
        if (master == m68k_id && audio_clocks.count(id)) return true;
        if (!audio_clocks.emplace(id, &clock).second) {
            err = "duplicate audio clock binding: " + id;
            return false;
        }
        // The donor's CPU need not be installed. Advance these devices from
        // the designated writer's elapsed cycles, including bus wait states.
        const auto hz = clock.hz;
        if (const auto it = samplers.find(id); it != samplers.end()) {
            const auto cpu = extra_cpus.find(master);
            if (cpu == extra_cpus.end() || cpu->second->sampler) {
                err = id + " needs a processor of its own as its clock, not " + master;
                return false;
            }
            cpu->second->sampler = &it->second;
            return true;
        }
        if (id == "genesis.fm_ym2612") {
            ticks.batched.emplace_back([this, hz](unsigned n) { ym2612.tick(n, hz, kAudioSampleRate); });
            return true;
        }
        if (id == "genesis.psg_sn76489") {
            ticks.batched.emplace_back([this, hz](unsigned n) { psg.tick(n, hz, kAudioSampleRate); });
            return true;
        }
        if (master == m68k_id) {
            if (id == "atari2600.tia_audio") {
                ticks.each.emplace_back([this, hz](unsigned n) { tia.tick_audio(n, hz, kAudioSampleRate); });
                return true;
            }
            if (id == "snes.dsp_sdsp") {
                auto it = banks.find("snes.aram_64k");
                if (it == banks.end() || it->second.usable_bytes < 65536) {
                    err = "S-DSP requires 64 KiB ARAM";
                    return false;
                }
                spc700.aram = it->second.data.data();
                spc700.dsp.reset();
                ticks.each.emplace_back([this, hz](unsigned n) { spc700.dsp.tick(n, spc700.aram, hz, kAudioSampleRate); });
                return true;
            }
            if (id == "nes.apu_2a03" && nes_apu_present) {
                if (!nes_apu.capture(extended_audio, recording_seconds)) {
                    err = "cannot allocate NES audio capture";
                    return false;
                }
                nes_apu_active = true;
                // APU timers run at NTSC CPU rate even when no 2A03 is
                // executing. Count only whole elapsed APU clocks.
                audio_clocks.at(id) = &direct_nes_clock;
                ticks.batched.emplace_back([this, hz, phase = uint64_t{0}](unsigned n) mutable {
                    phase += n * direct_nes_clock.hz;
                    auto whole = static_cast<unsigned>(phase / hz);
                    phase %= hz;
                    nes_apu.advance(whole);
                    direct_nes_clock.cycles += whole;
                });
                return true;
            }
        }
        auto bind = [&](auto &pool) {
            auto it = pool.find(id);
            if (it == pool.end()) return false;
            ticks.batched.emplace_back([dev = &it->second, hz = clock.hz](unsigned cycles) {
                dev->tick(cycles, hz, kAudioSampleRate);
            });
            return true;
        };
        if (bind(extra_psgs) || bind(gb_apus) || bind(pokeys) || bind(pwms) || bind(ps1_spus) ||
            bind(ay_psgs) || bind(wave_psgs) || bind(mikey_audios) || bind(o2_audios) ||
            bind(dsp_audios) || bind(vrc6_audios) || bind(opll_audios) || bind(dpc_audios)) return true;
        if (auto it = extra_tias.find(id); it != extra_tias.end()) {
            ticks.each.emplace_back([dev = &it->second, hz = clock.hz](unsigned cycles) {
                dev->tick_audio(cycles, hz, kAudioSampleRate);
            });
            return true;
        }
        err = "target is not a supported paired audio device: " + id;
        return false;
    }

    bool load_images(const std::string &images_manifest_path, std::string &err,
                     const ImageFileCache *file_cache = nullptr) {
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

        fs::path base_dir = board_path_utf8(images_manifest_path).parent_path();
        if (!man.at("images").is_array() || man.at("images").as_array().size() > 1024) {
            err = "images must be an array of at most 1024 segments";
            return false;
        }
        std::set<std::string> direct_audio, nes_audio;
        for (const auto &img : man.at("images").as_array()) {
            const std::string target = img.at("target_id").as_string();
            if (img.has("poll_wait_cycles")) {
                const auto &value = img.at("poll_wait_cycles");
                const auto n = value.as_u64();
                const auto it = extra_cpus.find(img.at("cpu_id").as_string());
                auto *cpu = it == extra_cpus.end() ? nullptr : it->second.get();
                if (lock_doc.at("guest_abi").at("version").as_int() < 11 ||
                    !value.is_int() || n < 1 || n > 4096 || !cpu || cpu->active ||
                    !(cpu->c6502 || cpu->z80 || cpu->lr35902 || cpu->v30mz || cpu->c8048 ||
                      cpu->tlcs900h || cpu->superfx || (aux_bus && cpu->backend_kind == "m68000_moira"))) {
                    err = "poll_wait_cycles requires a v11 byte-mailbox CPU and 1 to 4096 cycles";
                    return false;
                }
                cpu->poll_wait_cycles = static_cast<uint32_t>(n);
            }
            unsigned sleep_cycles = 64;
            if (img.has("standby_cycles")) {
                uint64_t n = img.at("standby_cycles").as_u64();
                auto it = extra_cpus.find(img.at("cpu_id").as_string());
                bool main_sh = target == "dreamcast.main_ram_16m" && img.has("sh4_entry");
                if (!pvr_present || n < 64 || n > 4096 || (n & (n-1)) ||
                    (!main_sh && (it == extra_cpus.end() ||
                      !(it->second->arm || it->second->mips || it->second->sh)))) {
                    err = "standby_cycles requires v11 ARM, SH or MIPS and a power of two from 64 to 4096";
                    return false;
                }
                sleep_cycles = unsigned(n);
            }
            if (img.has("data_only") && (!img.at("data_only").is_bool() ||
                                         (target != "snes.aram_64k" &&
                                          !(aux_bus && (target == "gameboy.mbc3_rom_128k" ||
                                                        target == "gameboy.mbc7_rom_1m" ||
                                                        target == "board.mbc7_tilt_input" ||
                                                        target == "nes.mmc3_prg_rom_256k" ||
                                                        target == "nes.mmc3_chr_rom_128k")) &&
                                          !(has_saturn_background && target == "saturn.vdp2_vram_512k") &&
                                          !(has_saturn_video && (target == "saturn.vdp1_vram_512k" ||
                                                                 target == "saturn.work_ram_low_1m")) &&
                                          !(pvr_present &&
                                          (target == "dreamcast.vram_8m" || target == "ps1.vram_1m"))) ||
                                         img.has("cpu_id") || img.has("entry_pc"))) {
                err = "data_only requires SNES ARAM, v11 video memory, v15 Saturn RAM v17 bitmap RAM or v19 cartridge input without a processor entry";
                return false;
            }
            const bool nes_boot = target == "nes.boot_rom_32k" && !cpu_nes_id.empty();
            if (img.has("extra_audio_ids") &&
                (nes_boot || (target == "genesis.boot_rom_128k" && !m68k_id.empty()))) {
                auto &bindings = nes_boot ? nes_audio : direct_audio;
                const std::string owner = nes_boot ? "NES" : "68000";
                if (img.has("cpu_id") || img.has("paired_audio_id") || !img.at("extra_audio_ids").is_array()) {
                    err = owner + " boot image requires an extra_audio_ids array without cpu_id or paired_audio_id";
                    return false;
                }
                for (const auto &aid : img.at("extra_audio_ids").as_array()) {
                    if (aid.as_string().empty() || !bindings.insert(aid.as_string()).second) {
                        err = "empty or duplicate " + owner + " audio binding";
                        return false;
                    }
                }
            } else if ((img.has("paired_audio_id") || img.has("extra_audio_ids")) && !img.has("cpu_id")) {
                err = "audio bindings require an extra cpu_id or a 68000 or NES boot image";
                return false;
            }
            const std::string rel_path = img.at("path").as_string();
            for (const char *key : {"offset", "min_bytes", "entry_pc", "init_sp", "sh4_entry", "sh4_sp"}) {
                if (img.has(key) && (!img.at(key).is_int() || img.at(key).as_int() < 0 || img.at(key).as_u64() > UINT32_MAX)) {
                    err = std::string("invalid unsigned image field: ") + key;
                    return false;
                }
            }
            const uint64_t offset = img.at("offset").as_u64(0);
            auto bit = banks.find(target);
            if (bit == banks.end()) {
                err = "image manifest targets unknown or disabled bank: " + target;
                return false;
            }
            fs::path img_path = (base_dir / board_path_utf8(rel_path)).lexically_normal();
            std::vector<uint8_t> cached_storage;
            const std::vector<uint8_t> *bytes_ptr = nullptr;
            if (file_cache) {
                auto it = file_cache->find(board_path_text(img_path));
                if (it != file_cache->end()) bytes_ptr = &it->second;
            }
            if (!bytes_ptr) {
                std::ifstream in(img_path, std::ios::binary | std::ios::ate);
                if (!in) {
                    err = "cannot open guest image: " + board_path_text(img_path);
                    return false;
                }
                const auto end = in.tellg();
                if (end <= 0) {
                    err = "guest image is empty/truncated: " + board_path_text(img_path);
                    return false;
                }
                cached_storage.resize(static_cast<size_t>(end));
                if (!in.seekg(0).read(reinterpret_cast<char *>(cached_storage.data()), static_cast<std::streamsize>(end))) {
                    err = "failed to read complete guest image: " + rel_path;
                    return false;
                }
                bytes_ptr = &cached_storage;
            }
            const auto &bytes = *bytes_ptr;
            const auto length = static_cast<uint64_t>(bytes.size());
            MemoryBank &bank = bit->second;
            if (offset > bank.usable_bytes || length > bank.usable_bytes - offset) {
                err = "guest image '" + rel_path + "' (" + std::to_string(length) +
                      " bytes at offset " + std::to_string(offset) + ") exceeds bank '" + target +
                      "' usable_bytes (" + std::to_string(bank.usable_bytes) + ")";
                return false;
            }
            if (img.has("min_bytes") && bytes.size() < img.at("min_bytes").as_u64(0)) {
                err = "guest image '" + rel_path + "' is truncated below declared min_bytes";
                return false;
            }
            const auto digest = Sha256::hex(bytes.data(), bytes.size());
            if (img.has("sha256") && img.at("sha256").as_string() != digest) {
                err = "guest image sha256 mismatch: " + rel_path;
                return false;
            }
            std::copy(bytes.begin(), bytes.end(), bank.data.begin() + static_cast<ptrdiff_t>(offset));
            if (track_activity) bank.activity.mark(offset, length, true);
            loaded_image_hashes[target] = digest;
            JsonValue segment;
            segment["target_id"] = target;
            segment["offset"] = static_cast<int64_t>(offset);
            segment["length"] = static_cast<int64_t>(length);
            segment["sha256"] = digest;
            if (img.has("standby_cycles")) segment["standby_cycles"] = int64_t(sleep_cycles);
            if (img.has("poll_wait_cycles")) segment["poll_wait_cycles"] = img.at("poll_wait_cycles");
            if (img.at("data_only").as_bool()) segment["data_only"] = true;
            if (img.has("extra_audio_ids")) segment["extra_audio_ids"] = img.at("extra_audio_ids");
            loaded_segments.push_back(std::move(segment));

            // Activate the master owning this boot image
            if (target == "genesis.boot_rom_128k" && !m68k_id.empty()) {
                if (offset != 0 || bytes.size() < 8) {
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
                if (!pc_win || !pc_win->allow_exec || pc_win->target_id != target || init_pc > bytes.size() - 2) {
                    err = "invalid 68000 reset vector: initial PC outside loaded executable boot ROM";
                    return false;
                }
                // Check SP points to top of reachable writable RAM (init_sp - 4 must be writable).
                const AddrWindow *sp_win = (init_sp >= 4) ? find_window(m68k_id, init_sp - 4, 4) : nullptr;
                if ((init_sp & 1) || !sp_win || !sp_win->allow_write || !banks.count(sp_win->target_id) ||
                    banks.at(sp_win->target_id).read_only) {
                    err = "invalid 68000 reset vector: initial SP outside writable RAM";
                    return false;
                }
                m68k = std::make_unique<BoardM68k>(*this, m68k_id);
                m68k->reset_cpu();
                m68k_active = true;
            } else if (target == "atari2600.boot_rom_4k" && !cpu_6507_id.empty()) {
                cpu_6507.addr_mask = 0x1FFF;
                if (lock_doc.at("guest_abi").at("version").as_int() >= 11) {
                    const auto &windows = master_windows[cpu_6507_id];
                    memory_6507.init(windows, banks, write_counter(cpu_6507_id));
                    for (const auto &w : windows) {
                        // READY is byte 1. Validate the decoder at that byte too.
                        if (w.target_id == "board.bridge_2600_to_m68k" && plain_poll(w) &&
                            w.base < UINT16_MAX &&
                            find_window(cpu_6507_id, static_cast<uint32_t>(w.base + 1), 1) == &w) {
                            latch_6507 = &w;
                            break;
                        }
                    }
                }
                cpu_6507.bus_read = [this](uint16_t a) -> uint8_t {
                    uint32_t fast;
                    if (memory_6507.read(a, 1, fast)) return static_cast<uint8_t>(fast);
                    if (latch_6507 && a == latch_6507->base + 1) {
                        cpu_6507_clock.cycles += latch_6507->wait_states;
                        return latch_2600_to_m68k.ready ? 1 : 0;
                    }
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
                    if (memory_6507.write(a, 1, v)) return;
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
                const auto &windows = master_windows[cpu_nes_id];
                nes_memory.init(windows, banks, write_counter(cpu_nes_id));
                for (const auto &window : windows) {
                    if (window.target_id == "board.bridge_m68k_to_nes" && plain_poll(window)) {
                        nes_latch = &window;
                        break;
                    }
                }
                cpu_nes.bus_read = [this](uint16_t a) -> uint8_t {
                    uint32_t fast;
                    if (nes_memory.read(a, 1, fast)) return static_cast<uint8_t>(fast);
                    if (nes_latch && a == nes_latch->base) {
                        cpu_nes_clock.cycles += nes_latch->wait_states;
                        ++mbox_m68k_to_nes.dev_reads;
                        return mbox_m68k_to_nes.host_to_dev;
                    }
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
                    if (nes_memory.write(a, 1, v)) return;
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
                const auto *apu_window = find_window(cpu_nes_id, 0x4015, 1);
                if (nes_apu_present && apu_window && apu_window->target_id == "nes.apu_2a03") {
                    if (!nes_apu.capture(extended_audio, recording_seconds)) {
                        err = "cannot allocate NES audio capture";
                        return false;
                    }
                    nes_apu_active = true;
                }
            } else if (target == "snes.aram_64k" && !spc700_id.empty() && !img.at("data_only").as_bool()) {
                if (bank.data.size() < 65536 || img.at("entry_pc").as_u64() > UINT16_MAX) {
                    err = "SPC700 requires 64 KiB ARAM and a 16-bit entry";
                    return false;
                }
                uint16_t entry = static_cast<uint16_t>(img.at("entry_pc").as_u64(0x0200));
                spc700.reset(bank.data.data(), entry);
                spc700_active = true;
            } else if (target == "dreamcast.main_ram_16m" && img.has("sh4_entry") && !sh4_id.empty()) {
                if (banks.count("dreamcast.vram_8m") && banks.at("dreamcast.vram_8m").usable_bytes < 320u * 176u * 3u) {
                    err = "SH-4 RGB24 scanout exceeds VRAM";
                    return false;
                }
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
                sh4.standby_cycles = sleep_cycles;
                sh4_active = true;
            } else if (target == "genesis.z80_sram_8k" && img.has("entry_pc") && !z80_id.empty()) {
                uint16_t entry = static_cast<uint16_t>(img.at("entry_pc").as_u64(0x0000));
                z80_ram.init(master_windows[z80_id], banks, write_counter(z80_id));
                if (lock_doc.at("guest_abi").at("version").as_int() >= 11) {
                    for (const auto &w : master_windows[z80_id]) {
                        if (w.target_id == "board.bridge_m68k_to_z80" && plain_poll(w)) {
                            z80_latch = &w;
                            break;
                        }
                    }
                }
                z80.mem_read = [this](uint16_t a) -> uint8_t {
                    uint32_t fast; if (z80_ram.read(a, 1, fast)) return static_cast<uint8_t>(fast);
                    if (z80_latch && a == z80_latch->base) {
                        z80_clock.cycles += z80_latch->wait_states;
                        ++mbox_m68k_to_z80.dev_reads;
                        return mbox_m68k_to_z80.host_to_dev;
                    }
                    uint32_t w = 0;
                    uint8_t v = static_cast<uint8_t>(bus_read(z80_id, a, 1, false, w));
                    z80_clock.cycles += w;
                    if (fault.active) { z80.faulted = true; z80.fault_reason = fault.code.c_str(); }
                    return v;
                };
                z80.mem_write = [this](uint16_t a, uint8_t v) {
                    if (z80_ram.write(a, 1, v)) return;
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
                ec->core = ec->installed();
                // v11 also binds plain MIPS and SH-2 memory to the underlying
                // banks. Preserve all clock boundaries, waits and bus faults.
                if (ec->poll_wait_cycles || ec->z80 || ec->lr35902 || ec->c6502 || (ec->arm && !ec->big_endian) ||
                    ((ec->mips || ec->sh || ec->v30mz || ec->superfx || ec->tlcs900h || ec->c8048 || ec->cp1610)
                     && lock_doc.at("guest_abi").at("version").as_int() >= 11)) {
                    const auto &windows = master_windows[cid];
                    ec->direct = true;
                    bind_memory(*ec, warp_idle);
                    for (const auto &w : windows) {
                        auto port = extra_mailboxes.find(w.target_id);
                        if (port == extra_mailboxes.end() || !plain_poll(w)) continue;
                        ec->poll_address = static_cast<uint32_t>(w.base);
                        ec->poll_wait = w.wait_states;
                        ec->poll_port = &port->second;
                        break;
                    }
                    if (ec->poll_wait_cycles && !ec->poll_port) {
                        err = "poll_wait_cycles needs a plain readable byte latch";
                        return false;
                    }
                }
                uint32_t entry = static_cast<uint32_t>(img.at("entry_pc").as_u64(0));
                uint32_t sp = static_cast<uint32_t>(img.at("init_sp").as_u64(0));
                if (img.has("paired_audio_id")) {
                    if (!bind_audio(cid, img.at("paired_audio_id").as_string(), ec->clock, ec->sound, err))
                        return false;
                }
                if (img.has("extra_audio_ids")) {
                    if (!img.at("extra_audio_ids").is_array()) {
                        err = "extra_audio_ids must be an array";
                        return false;
                    }
                    for (const auto &aid : img.at("extra_audio_ids").as_array()) {
                        if (!bind_audio(cid, aid.as_string(), ec->clock, ec->sound, err)) return false;
                    }
                }
                if (ec->rsp || ec->jag) {
                    if (ec->active || (ec->rsp && (target != "n64.rsp_imem_4k" || entry > 4092 || (entry & 3))) ||
                        (ec->jag && (target != "jaguar.tom_local_ram_4k" || (entry & 1) ||
                                     entry < JaguarGpu::local_base || entry >= JaguarGpu::local_limit))) {
                        err = "invalid or repeated local processor image for " + cid;
                        return false;
                    }
                    auto read = [this,ec](uint32_t a, unsigned width) {
                        uint32_t waits = 0;
                        uint32_t result = bus_read(ec->instance_id, a, width, true, waits);
                        ec->clock.cycles += waits;
                        if (fault.active) {
                            if (ec->rsp) { ec->rsp->faulted = true; ec->rsp->fault_reason = fault.code.c_str(); }
                            else { ec->jag->faulted = true; ec->jag->fault_reason = fault.code.c_str(); }
                        }
                        return result;
                    };
                    auto write = [this,ec](uint32_t a, unsigned width, uint32_t v) {
                        uint32_t waits = 0;
                        bus_write(ec->instance_id, a, width, v, true, waits);
                        ec->clock.cycles += waits;
                    };
                    if (ec->rsp) {
                        ec->rsp->read32 = [read](uint32_t a) { return read(a, 4); };
                        ec->rsp->read8 = [read](uint32_t a) { return uint8_t(read(a, 1)); };
                        ec->rsp->write8 = [write](uint32_t a, uint8_t v) { write(a, 1, v); };
                        ec->rsp->reset(entry);
                    } else {
                        ec->jag->read16 = [read](uint32_t a) { return uint16_t(read(a, 2)); };
                        ec->jag->read32 = [read](uint32_t a) { return read(a, 4); };
                        ec->jag->write32 = [write](uint32_t a, uint32_t v) { write(a, 4, v); };
                        ec->jag->reset(entry);
                    }
                    ec->active = true;
                } else if (ec->mips) {
                    bool be = ec->big_endian;
                    ec->mips->read8 = [this, ec, be](uint32_t a) -> uint8_t {
                        uint32_t fast; if (ec->read_byte(a, fast)) return static_cast<uint8_t>(fast);
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->mips->faulted = true; ec->mips->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->mips->read16 = [this, ec, be](uint32_t a) -> uint16_t {
                        uint32_t fast; if (ec->ram.read(a, 2, fast, be)) return static_cast<uint16_t>(fast);
                        uint32_t w = 0; uint16_t v = static_cast<uint16_t>(bus_read(ec->instance_id, a, 2, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->mips->faulted = true; ec->mips->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->mips->read32 = [this, ec, be](uint32_t a) -> uint32_t {
                        uint32_t fast; if (ec->ram.read(a, 4, fast, be)) return fast;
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
                    ec->mips->standby_cycles = sleep_cycles;
                    ec->mips->gte_enabled = ec->instance_id == "ps1.cpu_r3000a" &&
                        lock_doc.at("guest_abi").at("version").as_int() >= 12;
                    ec->active = true;
                } else if (ec->sh) {
                    bool be = ec->big_endian;
                    ec->sh->read8 = [this, ec, be](uint32_t a) -> uint8_t {
                        uint32_t fast; if (ec->read_byte(a, fast)) return static_cast<uint8_t>(fast);
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->sh->faulted = true; ec->sh->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->sh->read16 = [this, ec, be](uint32_t a) -> uint16_t {
                        uint32_t fast; if (ec->ram.read(a, 2, fast, be)) return static_cast<uint16_t>(fast);
                        uint32_t w = 0; uint16_t v = static_cast<uint16_t>(bus_read(ec->instance_id, a, 2, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->sh->faulted = true; ec->sh->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->sh->read32 = [this, ec, be](uint32_t a) -> uint32_t {
                        uint32_t fast; if (ec->ram.read(a, 4, fast, be)) return fast;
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
                    ec->sh->reset(entry, sp, /*hold_in_reset=*/false, /*sh2=*/true);
                    ec->sh->standby_cycles = sleep_cycles;
                    ec->active = true;
                } else if (ec->z80) {
                    ec->z80->mem_read = [this, ec](uint16_t a) -> uint8_t {
                        uint32_t fast; if (ec->read_byte(a, fast)) return static_cast<uint8_t>(fast);
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->z80->faulted = true; ec->z80->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->z80->mem_write = [this, ec](uint16_t a, uint8_t v) {
                        if (ec->ram.write(a, 1, v)) return;
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->z80->faulted = true; ec->z80->fault_reason = fault.code.c_str(); }
                    };
                    ec->z80->reset(static_cast<uint16_t>(entry), static_cast<uint16_t>(sp ? sp : 0x1FF0));
                    ec->active = true;
                } else if (ec->lr35902) {
                    ec->lr35902->mem_read = [this, ec](uint16_t a) -> uint8_t {
                        uint32_t fast; if (ec->read_byte(a, fast)) return static_cast<uint8_t>(fast);
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->lr35902->faulted = true; ec->lr35902->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->lr35902->mem_write = [this, ec](uint16_t a, uint8_t v) {
                        if (ec->ram.write(a, 1, v)) return;
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->lr35902->faulted = true; ec->lr35902->fault_reason = fault.code.c_str(); }
                    };
                    ec->lr35902->reset(static_cast<uint16_t>(entry), static_cast<uint16_t>(sp ? sp : 0xDFF0));
                    ec->active = true;
                } else if (ec->c6502) {
                    ec->c6502->addr_mask = 0xFFFF;
                    ec->c6502->bus_read = [this, ec](uint16_t a) -> uint8_t {
                        uint32_t fast; if (ec->read_byte(a, fast)) return static_cast<uint8_t>(fast);
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->c6502->faulted = true; ec->c6502->fault_reason = fault.code.c_str(); ec->c6502->fault_address = a; } return v;
                    };
                    ec->c6502->bus_write = [this, ec](uint16_t a, uint8_t v) {
                        if (ec->ram.write(a, 1, v)) return;
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->c6502->faulted = true; ec->c6502->fault_reason = fault.code.c_str(); ec->c6502->fault_address = a; }
                    };
                    // A caller-supplied entry bypasses vector fetch. Do not
                    // perform a spurious unmapped read and then clear its fault.
                    if (img.has("entry_pc")) ec->c6502->reset_at(static_cast<uint16_t>(entry));
                    else ec->c6502->reset();
                    ec->active = true;
                } else if (ec->backend_kind == "m68000_moira") {
                    ec->m68k = std::make_unique<BoardM68k>(*this, ec->instance_id);
                    ec->core = ExtraCpu::Core::M68k;
                    if (ec->poll_wait_cycles) ec->m68k->sampled = ec;
                    ec->m68k->reset_cpu();
                    ec->active = true;
                } else if (ec->arm) {
                    bool be = ec->big_endian;
                    ec->arm->read8 = [this, ec, be](uint32_t a) -> uint8_t {
                        uint32_t fast; if (ec->read_byte(a, fast)) return static_cast<uint8_t>(fast);
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->arm->read16 = [this, ec, be](uint32_t a) -> uint16_t {
                        uint32_t fast; if (ec->ram.read(a, 2, fast)) return static_cast<uint16_t>(fast);
                        uint32_t w = 0; uint16_t v = static_cast<uint16_t>(bus_read(ec->instance_id, a, 2, be, w));
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->arm->read32 = [this, ec, be](uint32_t a) -> uint32_t {
                        uint32_t fast; if (ec->ram.read(a, 4, fast)) return fast;
                        uint32_t w = 0; uint32_t v = bus_read(ec->instance_id, a, 4, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->arm->write8 = [this, ec, be](uint32_t a, uint8_t v) {
                        if (ec->ram.write(a, 1, v)) return;
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); }
                    };
                    ec->arm->write16 = [this, ec, be](uint32_t a, uint16_t v) {
                        if (ec->ram.write(a, 2, v)) return;
                        uint32_t w = 0; bus_write(ec->instance_id, a, 2, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); }
                    };
                    // A direct GP0 word does not record a trace or charge a wait.
                    // Bind only if the full decoder selects this exact port.
                    const AddrWindow *gp0 = nullptr;
                    if (ps1_gpu_present && !be) {
                        for (const auto &w : master_windows[cid]) {
                            if (w.target_id == "ps1.gpu" && w.base <= UINT32_MAX && w.allow_write &&
                                (w.width_mask & 4) && !w.wait_states && w.via_id.empty() &&
                                w.byte_lane.empty() && !w.bank_count && w.cartridge == CartridgeBus::Kind::None &&
                                find_window(cid, static_cast<uint32_t>(w.base), 4) == &w) {
                                gp0 = &w;
                                break;
                            }
                        }
                    }
                    auto *stores = write_counter(cid);
                    auto *gp0_count = cid == "3do.cpu_arm60" ? &gp0_arm60 : &gp0_st018;
                    ec->arm->write32 = [this, ec, be, gp0, gp0_count, stores](uint32_t a, uint32_t v) {
                        if (gp0 && a == gp0->base) {
                            if (stores) ++*stores;
                            if (ps1_gpu.write(0, v)) {
                                ++*gp0_count;
                            } else {
                                trigger_fault("ps1_gpu_command", ec->instance_id, gp0->target_id,
                                    gp0->via_id, "write", ps1_gpu.error, ec->current_pc(), a, 4, ec->clock.to_ns());
                            }
                            if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); }
                            return;
                        }
                        if (ec->ram.write(a, 4, v)) return;
                        uint32_t w = 0; bus_write(ec->instance_id, a, 4, v, be, w);
                        ec->clock.cycles += w; if (fault.active) { ec->arm->faulted = true; ec->arm->fault_reason = fault.code.c_str(); }
                    };
                    ec->arm->plain = &ec->ram;
                    ec->arm->reset(entry, sp, be);
                    ec->arm->standby_cycles = sleep_cycles;
                    ec->active = true;
                } else if (ec->v30mz) {
                    ec->v30mz->mem_read = [this, ec](uint32_t a) -> uint8_t {
                        uint32_t fast; if (ec->read_byte(a, fast)) return static_cast<uint8_t>(fast);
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
                        uint32_t fast; if (ec->read_byte(a, fast)) return static_cast<uint8_t>(fast);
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
                        uint32_t fast; if (ec->ram.read(a * 2u, 2, fast, true)) return static_cast<uint16_t>(fast);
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
                        uint32_t fast; if (ec->read_byte(a, fast)) return static_cast<uint8_t>(fast);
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
                        uint32_t fast; if (ec->read_byte(a, fast)) return static_cast<uint8_t>(fast);
                        uint32_t w = 0; uint8_t v = static_cast<uint8_t>(bus_read(ec->instance_id, a, 1, false, w));
                        ec->clock.cycles += w; if (fault.active) { ec->superfx->faulted = true; ec->superfx->fault_reason = fault.code.c_str(); } return v;
                    };
                    ec->superfx->write8 = [this, ec](uint32_t a, uint8_t v) {
                        uint32_t w = 0; bus_write(ec->instance_id, a, 1, v, false, w);
                        ec->clock.cycles += w; if (fault.active) { ec->superfx->faulted = true; ec->superfx->fault_reason = fault.code.c_str(); }
                    };
                    ec->superfx->reset(static_cast<uint16_t>(entry));
                    ec->superfx->byte_transfers = lock_doc.at("guest_abi").at("version").as_int() >= 11;
                    ec->active = true;
                }
            }
        }
        // A cartridge's timeline begins at reset, including all silence before
        // the first guest write. A register access cannot start a new clock.
        if (cpu_6507_active && dpc_audios.count("atari2600.addon_dpc") &&
            !bind_audio(cpu_6507_id, "atari2600.addon_dpc", cpu_6507_clock, atari_sound, err))
            return false;
        if (cpu_nes_active) {
            for (const auto &id : nes_audio) {
                if (!bind_audio(cpu_nes_id, id, cpu_nes_clock, nes_sound, err)) return false;
            }
            for (const auto &w : master_windows[cpu_nes_id]) {
                if (!w.allow_write || (!vrc6_audios.count(w.target_id) && !opll_audios.count(w.target_id) &&
                    !ay_psgs.count(w.target_id) && !wave_psgs.count(w.target_id) && !dsp_audios.count(w.target_id)))
                    continue;
                if (audio_clocks.count(w.target_id) && audio_clocks.at(w.target_id) == &cpu_nes_clock) continue;
                if (!bind_audio(cpu_nes_id, w.target_id, cpu_nes_clock, nes_sound, err)) return false;
            }
        }
        if (cpu_6507_active) audio_clocks.emplace("atari2600.tia_audio", &cpu_6507_clock);
        if (spc700_active) audio_clocks.emplace("snes.dsp_sdsp", &spc700_clock);
        if (nes_apu_active) audio_clocks.emplace("nes.apu_2a03", &cpu_nes_clock);
        if (z80_active) {
            for (const char *id : {"genesis.fm_ym2612", "genesis.psg_sn76489"}) {
                if (!audio_clocks.emplace(id, &z80_clock).second) {
                    err = std::string("duplicate audio clock binding: ") + id;
                    return false;
                }
            }
            z80_sound.batched.emplace_back([this](unsigned n) { ym2612.tick(n, z80_clock.hz, kAudioSampleRate); });
            z80_sound.batched.emplace_back([this](unsigned n) { psg.tick(n, z80_clock.hz, kAudioSampleRate); });
        }
        if (cpu_nes_active && nes_apu_active && audio_clocks.at("nes.apu_2a03") == &cpu_nes_clock)
            nes_apu_clock.batched.emplace_back([this](unsigned n) { nes_apu.advance(n); });
        for (const auto &id : direct_audio) {
            if (!bind_audio(m68k_id, id, m68k_clock, m68k_sound, err)) return false;
        }
        if (man.has("mix_q8")) {
            const auto &profile = man.at("mix_q8");
            if (!profile.is_object()) {
                err = "mix_q8 requires an object of fixed-point gains";
                return false;
            }
            for (const auto &[id, value] : profile.as_object()) {
                if (!value.is_int() || value.as_int() < 0 ||
                    value.as_int() > (id == "master" ? 4096 : 1024) ||
                    (id != "master" && !audio_clocks.count(id))) {
                    err = "unknown, unclocked or invalid mix_q8 channel: " + id;
                    return false;
                }
                if (id == "master") master_gain_q8 = static_cast<int32_t>(value.as_int());
                else gain_q8[id] = static_cast<int32_t>(value.as_int());
            }
        }
        if (man.has("save")) {
            const auto &save = man.at("save");
            const auto &id = save.at("target_id").as_string();
            const auto bank = banks.find(id);
            const auto start = save.at("offset").as_u64(), count = save.at("length").as_u64();
            if (!save.at("offset").is_int() || !save.at("length").is_int() || bank == banks.end() ||
                bank->second.read_only || !count || count > BoardBattery::max_bytes ||
                start > bank->second.data.size() || count > bank->second.data.size() - start) {
                err = "save requires a writable target_id range of 1..1048576 bytes";
                return false;
            }
            save_region = {id, static_cast<size_t>(start), static_cast<size_t>(count)};
        }
        if (man.has("media")) {
            const auto &disc = man.at("media");
            if (!media.present) {
                err = "media requires a board with board.media_drive";
                return false;
            }
            const auto &name = disc.at("path").as_string(), &sha = disc.at("sha256").as_string();
            if (name.empty() || sha.size() != 64) {
                err = "media requires a path and its sha256";
                return false;
            }
            if (!media.mount((base_dir / board_path_utf8(name)).lexically_normal(), sha, err)) return false;
        }
        for (auto &[id, windows] : master_windows)
            for (auto &w : windows) w.sound = audio_clocks.count(w.target_id) != 0;
        for (auto *cpu : extra_cpu_order) if (cpu->active) bind_local_memory(*cpu);
        return true;
    }

    void bind_memory(ExtraCpu &cpu, bool warping) {
        if (cpu.m68k) cpu.m68k->bind_memory(warping);
        if (cpu.direct)
            cpu.ram.init(master_windows[cpu.instance_id], banks, write_counter(cpu.instance_id),
                         warping ? nullptr : &decoder_transactions);
    }

    // An ARM program may run ahead in a memory that the board maps for its
    // processor alone. A route to that memory would mean a device, and a
    // processor that drives sound has to keep step with its devices.
    void bind_local_memory(ExtraCpu &cpu) {
        if (!cpu.arm || !cpu.sound.empty() || cpu.sampler) return;
        const auto memory = cpu.ram.window(cpu.arm->r[15]);
        if (!memory.bank || memory.bank == player_ram || memory.size < 64) return;
        const auto &bank = memory.bank->instance_id;
        size_t mapped = 0;
        for (const auto &[id, windows] : master_windows)
            for (const auto &w : windows) mapped += w.target_id == bank || w.via_id == bank;
        const auto &routes = lock_doc.at("routes").as_array();
        const auto routed = [&](const JsonValue &route) {
            return route.at("from_id").as_string() == bank || route.at("to_id").as_string() == bank;
        };
        if (mapped == 1 && std::none_of(routes.begin(), routes.end(), routed))
            cpu.ahead = std::make_unique<ArmLocalRun>(*cpu.arm, memory);
    }

    // The image manifest chooses the memory. Only the host chooses the file.
    bool mount_save(const fs::path &file, std::string &err) {
        if (save_region.bank.empty()) {
            err = "the image manifest declares no save memory";
            return false;
        }
        return battery.load(file, banks.at(save_region.bank), save_region.offset, save_region.length,
                            loaded_segments, err);
    }

    bool load_inputs(const std::string &path, std::string &err) {
        std::string text;
        if (!read_text_file(path, text, err)) return false;
        JsonValue doc;
        if (!parse_json(text, doc, err)) return false;
        input_sha256 = Sha256::hex(text);
        if (!doc.at("events").is_array() || doc.at("events").as_array().size() > 65536) {
            err = "expected an array of at most 65536 input events";
            return false;
        }
        for (const auto &ev : doc.at("events").as_array()) {
            const auto &device = ev.at("device_id").as_string();
            const bool pad = play_bus && (device == "board.play_controls" ||
                             (player_ram && device == "board.player_io")) && ev.at("pin").as_string() == "buttons";
            const bool axes = play_bus && axes_port && device == "board.play_controls" && ev.at("pin").as_string() == "axes";
            const bool swcha = ev.at("device_id").as_string() == "atari2600.riot_6532" && ev.at("pin").as_string() == "swcha";
            const bool look = BoardPlayWindow::looks(play_mask);
            const uint32_t allowed = axes ? UINT32_MAX : pad ? play_mask | (look ? 0xffff0000u : 0u) : 255u;
            if ((!pad && !axes && !swcha) ||
                !ev.at("time_ns").is_int() || ev.at("time_ns").as_int() < 0 ||
                !ev.at("value").is_int() || ev.at("value").as_int() < 0 ||
                (ev.at("value").as_u64() & ~uint64_t(allowed)) != 0) {
                err = "expected nonnegative time_ns and RIOT swcha byte or routed play buttons 0.." +
                      std::to_string(play_mask);
                if (look) err += " with optional motion bytes in bits 16..31";
                if (axes_port) err += " or a 32-bit axes word";
                return false;
            }
            InputEvent ie;
            ie.time_ns = ev.at("time_ns").as_u64(0);
            ie.device_id = ev.at("device_id").as_string();
            ie.pin = ev.at("pin").as_string();
            ie.value = static_cast<uint32_t>(ev.at("value").as_u64());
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
        if (!parse_board_number(off_str, off)) {
            err = "invalid overlay offset: " + off_str;
            return false;
        }
        std::vector<uint8_t> bytes;
        if (!hex_to_bytes(hex_str, bytes)) {
            err = "invalid overlay hex bytes: " + hex_str;
            return false;
        }
        MemoryBank &b = bit->second;
        if (off > b.usable_bytes || bytes.size() > b.usable_bytes - off) {
            err = "overlay exceeds bank usable_bytes";
            return false;
        }
        std::copy(bytes.begin(), bytes.end(), b.data.begin() + static_cast<ptrdiff_t>(off));
        if (track_activity) b.activity.mark(off, bytes.size(), true);
        JsonValue applied;
        applied["target_id"] = bank_id;
        applied["offset"] = static_cast<int64_t>(off);
        applied["length"] = static_cast<int64_t>(bytes.size());
        applied["sha256"] = Sha256::hex(bytes.data(), bytes.size());
        applied_overlays.push_back(std::move(applied));
        return true;
    }

    void deliver_due_inputs(uint64_t now_ns) {
        while (next_input < inputs.size() && inputs[next_input].time_ns <= now_ns) {
            auto &ev = inputs[next_input++];
            ++step_wake_writes; // a scheduled input ends any settled wait
            if (ev.device_id == "atari2600.riot_6532" && ev.pin == "swcha") {
                riot.swcha_input = static_cast<uint8_t>(ev.value);
                ev.delivered = true;
                record_trace(now_ns, "harness_input", ev.device_id, "pin_set", 0, 0x0280, ev.value, 1, 0, "SWCHA");
            } else if (ev.device_id == "board.play_controls" || ev.device_id == "board.player_io") {
                (ev.pin == "axes" ? play_axes : play_keys) = ev.value;
                ev.delivered = true;
                record_trace(now_ns, "harness_input", ev.device_id, "pin_set", 0, 0, ev.value, 4, 0, ev.pin);
            }
        }
    }

    std::vector<uint8_t> render_composited_rgb() {
        if (!play_rgb.empty()) return play_rgb;
        if (ps1_gpu_present || player_ram) return std::vector<uint8_t>(screen_width() * screen_height() * 3, 0);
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

    // When the sample with this number is due. The first one is number 1, one period after the start of the recording.
    uint64_t video_sample_ns(uint64_t number) const {
        return video_from_ns + (number * 1000000000ULL + video_capture_fps - 1) / video_capture_fps;
    }

    void maybe_capture_video_frame(uint64_t now_ns) {
        if (video_capture_fps == 0 ||
            (video_frames_dir.empty() && !video_rgb_out.is_open() && !snes_comparator)) return;
        if (now_ns < video_from_ns) return;
        video_frames_due = mul_u64_div_floor(now_ns - video_from_ns, video_capture_fps, 1000000000);
        const unsigned limit = max_video_frames_override ? max_video_frames_override
            : (recording_seconds ? recording_seconds * video_capture_fps : (extended_audio ? 1800 : 1200));
        while (captured_video_frames < video_frames_due && captured_video_frames < limit) {
            const uint32_t frame_idx = captured_video_frames++;
            const auto requested_ns = next_video_capture_ns;
            next_video_capture_ns = video_sample_ns(captured_video_frames + 1ULL);
            if (snes_comparator && snes_comparator->stride > 1 && frame_idx % snes_comparator->stride != 0 &&
                video_frames_dir.empty() && !video_rgb_out.is_open()) continue;
            auto comp_rgb = render_composited_rgb();
            const uint32_t sw = screen_width();
            const uint32_t sh = screen_height();
            if (!video_frames_dir.empty()) {
                char name[32];
                std::snprintf(name, sizeof(name), "frame_%04u.ppm", frame_idx);
                std::string dummy_sha;
                write_ppm_file(video_frames_dir / name, sw, sh, comp_rgb, dummy_sha);
                JsonValue sample;
                sample["file"] = name;
                sample["requested_ns"] = static_cast<int64_t>(requested_ns);
                sample["observed_ns"] = static_cast<int64_t>(now_ns);
                if (ps1_gpu_present || player_ram) sample["publication"] = play_frames;
                sample["sha256"] = dummy_sha;
                video_samples.push_back(std::move(sample));
                if (!panel_frames_dir.empty()) {
                    std::snprintf(name, sizeof(name), "%06u.bmp", captured_video_frames);
                    std::string err;
                    auto path = panel_frames_dir / name;
                    if (!activity_view->save_panel(path.string(), err)) throw EvidenceWriteFailure{path};
                }
            }
            if (video_rgb_out.is_open()) {
                if (video_rgb_crop_256 && (sw != SnesDumpLayout::kWidth || sh != SnesDumpLayout::kHeight)) {
                    std::vector<uint8_t> cropped(SnesDumpLayout::kFrameBytes);
                    for (uint32_t y = 0; y < SnesDumpLayout::kHeight; ++y) {
                        const uint32_t r = std::min((y * sh + SnesDumpLayout::kHeight - 1) / SnesDumpLayout::kHeight, sh - 1);
                        const uint8_t *src_row = comp_rgb.data() + size_t(r) * sw * 3;
                        uint8_t *dst_row = cropped.data() + size_t(y) * SnesDumpLayout::kWidth * 3;
                        for (uint32_t x = 0; x < SnesDumpLayout::kWidth; ++x) {
                            const uint32_t c = std::min((x * sw + SnesDumpLayout::kWidth - 1) / SnesDumpLayout::kWidth, sw - 1);
                            std::memcpy(dst_row + size_t(x) * 3, src_row + size_t(c) * 3, 3);
                        }
                    }
                    video_rgb_out.write(reinterpret_cast<const char *>(cropped.data()),
                                        static_cast<std::streamsize>(cropped.size()));
                } else {
                    video_rgb_out.write(reinterpret_cast<const char *>(comp_rgb.data()),
                                        static_cast<std::streamsize>(comp_rgb.size()));
                }
                if (!video_rgb_out) throw EvidenceWriteFailure{video_rgb_path};
            }
            if (snes_pipe) {
                if (frame_idx % snes_comparator->stride == 0)
                    snes_pipe->submit(frame_idx, sw, sh, std::move(comp_rgb));
            } else if (snes_comparator && frame_idx % snes_comparator->stride == 0 &&
                !snes_comparator->observe_frame(frame_idx, comp_rgb.data(), sw, sh, snes_compare_error)) {
                throw std::runtime_error(snes_compare_error);
            }
        }
        if (captured_video_frames == limit)
            next_video_capture_ns = video_sample_ns(video_frames_due + 1);
    }

    // Deterministic exact rational multi-clock execution loop.
    uint64_t steps_completed = 0, boundary_ns = 0;
    std::string run(uint64_t max_ticks, uint32_t timeout_ms, uint64_t until_us) {
        std::string status = run_loop(max_ticks, timeout_ms, until_us);
        // A frame whose composition was deferred by --skip-video is still the
        // final picture. Compose it once so evidence and hosts see it.
        if (deferred_publish && pce_mixed) {
            play_rgb = pce_video.compose(vdp);
            deferred_publish = false;
        }
        return status;
    }

    // Idle warp state for one scheduler slot. A processor is settled after
    // kWarpSettleSteps consecutive steps inside its declared idle range that
    // wrote nothing and read no device with side effects, with no write in
    // that time that it could observe. Require a recurring PC and stable
    // period as well. Skip only whole turns of the declared polling loop:
    // the next real instruction must keep its original phase relative to
    // the timer, input changes and writes by other processors.
    struct WarpSlot {
        bool eligible = false, settled = false, at_anchor = false;
        bool timer_capable = false, timer_only = false, primary_only = false;
        uint32_t streak = 0, anchor_pc = 0;
        uint64_t anchor_cycles = 0, period = 0, wake_ns = UINT64_MAX;
        uint64_t wake_epoch = 0;
        RationalClock *clock = nullptr;
        const uint64_t *own_stores = nullptr;
        std::vector<const uint64_t *> watched;
    };

    std::string run_loop(uint64_t max_ticks, uint32_t timeout_ms, uint64_t until_us) {
        BoardScheduler scheduler;
        schedule = &scheduler;
        const auto status = dispatch_loop(scheduler, max_ticks, timeout_ms, until_us);
        settle(dispatched);
        schedule = nullptr;
        flush_sound();
        return status;
    }

    void flush_sound() {
        for (auto *clock : {&m68k_sound, &atari_sound, &nes_sound, &z80_sound, &nes_apu_clock}) clock->flush();
        for (auto *cpu : extra_cpu_order) cpu->sound.flush();
    }

    // A place in bus order. Equal times follow the slots.
    struct Dispatch {
        RationalClock start;
        int slot = -1;
    };
    Dispatch dispatched; // In progress, or the last one.
    BoardScheduler *schedule = nullptr;
    std::vector<ExtraCpu *> ahead; // Processors that can run ahead of it.
    // Dispatch every instruction by itself. The result is the same, only slower.
    bool single_steps = false;

    void step_ahead(ExtraCpu &cpu, uint64_t next_event_ns, uint64_t instructions) {
        if (cpu.event_ns != next_event_ns) {
            cpu.event_ns = next_event_ns;
            cpu.event_cycles = next_event_ns == UINT64_MAX ? UINT64_MAX
                : mul_u64_div_ceil(next_event_ns, cpu.clock.hz, 1000000000ULL);
        }
        if (cpu.clock.cycles >= cpu.event_cycles) return;
        auto &run = *cpu.ahead;
        run.run(cpu.event_cycles - cpu.clock.cycles, instructions,
                cpu.profile ? cpu.profile->begin : 0, cpu.profile ? cpu.profile->end : 0);
        cpu.clock.cycles += run.cycles();
        steps_completed += run.instructions();
        if (cpu.profile) cpu.profile->other += run.cycles();
    }

    // Put every processor that passed this place in bus order back in front
    // of it. Returns whether there was one.
    bool settle(const Dispatch &place) {
        bool moved = false;
        for (auto *cpu : ahead) {
            auto &run = *cpu->ahead;
            if (!run.instructions()) continue;
            const auto due = [&](const RationalClock &at) {
                return cpu->slot < place.slot ? !RationalClock::less(place.start, at)
                                              : RationalClock::less(at, place.start);
            };
            const uint64_t begin = cpu->clock.cycles - run.cycles();
            if (due({begin + run.last_start(), cpu->clock.hz})) {
                run.commit(cpu->stores);
                continue;
            }
            moved = true;
            cpu->clock.cycles = begin;
            steps_completed -= run.instructions();
            if (cpu->profile) cpu->profile->other -= run.cycles();
            run.undo();
            while (due(cpu->clock)) {
                const auto cycles = cpu->step();
                cpu->clock.cycles += cycles;
                if (cpu->profile) cpu->profile->account(cpu->current_pc(), cycles);
                ++steps_completed;
            }
            schedule->refresh(cpu->leaf);
        }
        return moved;
    }

    std::string dispatch_loop(BoardScheduler &scheduler, uint64_t max_ticks, uint32_t timeout_ms, uint64_t until_us) {
        std::vector<ExtraCpu *> active;
        for (auto *cpu : extra_cpu_order) if (cpu->active) active.push_back(cpu);
        // Bind once in scheduler slot order. No string lookup in the hot path.
        std::vector<IdleProfile *> profiles;
        if (!idle_profiles.empty()) {
            auto bind = [&](const std::string &id) {
                auto it = idle_profiles.find(id);
                profiles.push_back(it == idle_profiles.end() ? nullptr : &it->second);
            };
            for (const auto *id : {&m68k_id, &cpu_6507_id, &spc700_id, &cpu_nes_id, &sh4_id, &z80_id}) bind(*id);
            for (auto *cpu : active) bind(cpu->instance_id);
        }
        if (m68k_active) scheduler.add(0, m68k_clock);
        if (cpu_6507_active) scheduler.add(1, cpu_6507_clock);
        if (spc700_active) scheduler.add(2, spc700_clock);
        if (cpu_nes_active) scheduler.add(3, cpu_nes_clock);
        const BoardScheduler::Master resettable{4, &sh4_clock, 0};
        if (z80_active) scheduler.add(5, z80_clock);
        std::vector<BoardScheduler::Master> controlled;
        for (size_t i = 0; i < active.size(); ++i) {
            const int id = 6 + static_cast<int>(i);
            active[i]->slot = id;
            active[i]->profile = profiles.empty() ? nullptr : profiles[static_cast<size_t>(id)];
            if (active[i]->rsp || active[i]->jag) controlled.push_back({id, &active[i]->clock, 0});
            else active[i]->leaf = scheduler.add(id, active[i]->clock);
        }
        scheduler.start();
        gates_changed = true;
        BoardScheduler::Master gated{-1, nullptr, 0};
        for (auto &[id, sampler] : samplers) sampler.recording = !skip_audio;
        const auto start = std::chrono::steady_clock::now();
        const auto deadline = start + std::chrono::milliseconds(timeout_ms);
        auto epoch = start;
        uint64_t next_pump = 0, next_audio = 33333333, next_event_ns = 0;

        // Idle warp needs declared idle ranges and is never used while a
        // window paces the run against the wall clock.
        const bool warping = warp_idle && !play_window && !profiles.empty();
        std::vector<WarpSlot> warp(warping ? profiles.size() : 0);
        std::vector<int> scheduled;
        // A settled wait looks at the clocks of its peers and at every bus
        // access. Both have to follow bus order step by step.
        ahead.clear();
        for (auto *cpu : active) if (cpu->ahead && !warping && !single_steps) {
            cpu->stores = write_counter(cpu->instance_id);
            cpu->event_ns = 0;
            cpu->event_cycles = 0;
            ahead.push_back(cpu);
        }
        if (warping) {
            if (m68k) m68k->bind_memory(true);
            for (auto *cpu : active) bind_memory(*cpu, true);
            if (m68k) m68k->bind_write_counter(&store_counts[m68k_id]);
            if (z80_active) z80_ram.set_writes(&store_counts[z80_id]);
            if (cpu_6507_active) memory_6507.set_writes(&store_counts[cpu_6507_id]);
            if (cpu_nes_active) nes_memory.set_writes(&store_counts[cpu_nes_id]);
            for (auto *cpu : active) {
                auto *counter = &store_counts[cpu->instance_id];
                cpu->ram.set_writes(counter);
                if (cpu->m68k) cpu->m68k->bind_write_counter(counter);
            }
            std::vector<std::string> ids{m68k_id, cpu_6507_id, spc700_id, cpu_nes_id, sh4_id, z80_id};
            std::vector<bool> on{m68k_active, cpu_6507_active, spc700_active, cpu_nes_active, false, z80_active};
            for (auto *cpu : active) {
                ids.push_back(cpu->instance_id);
                on.push_back(!(cpu->rsp || cpu->jag));
            }
            for (size_t s = 0; s < ids.size(); ++s) if (on[s]) scheduled.push_back(int(s));
            for (size_t s = 0; s < warp.size(); ++s) {
                auto &ws = warp[s];
                ws.eligible = profiles[s] && on[s] && (s == 0 || s == 5 || s >= 6);
                if (!ws.eligible) continue;
                ws.clock = s == 0 ? &m68k_clock : s == 5 ? &z80_clock : &active[s - 6]->clock;
                ws.own_stores = &store_counts[ids[s]];
                // Physical bank counts also cover aliased and fast RAM
                // writes, and avoid waking on unrelated stores by a peer.
                std::set<const uint64_t *> counts;
                for (const auto &w : master_windows[ids[s]]) {
                    auto b = banks.find(w.target_id);
                    if (w.allow_read && b != banks.end() && !b->second.read_only)
                        counts.insert(&b->second.write_count);
                }
                ws.watched.assign(counts.begin(), counts.end());
                // FlatMemory rejects overlapping windows. Restrict fast
                // reads in a timer-only poll to the immutable boot ROM.
                if (s == 0 && (skip_audio || m68k_sound.empty())) {
                    for (const auto &w : master_windows[ids[s]]) {
                        auto b = banks.find(w.target_id);
                        if (w.allow_read && !w.base && !w.bank_count && !w.bank_register &&
                            !w.bank_size && !w.alias_mask && w.cartridge == CartridgeBus::Kind::None &&
                            b != banks.end() && b->second.read_only && profiles[s]->end <= w.size) {
                            m68k->idle_rom_end = w.size;
                            m68k->idle_rom_window = &w;
                            ws.timer_capable = true;
                        }
                    }
                }
                // Workers polling local memory or a private latch need
                // only the primary clock if no other worker can write a
                // readable target. Unknown devices retain the full barrier.
                ws.primary_only = s != 0 && on[0] && controlled.empty() && !sh4_active;
                if (!ws.primary_only) continue;
                for (const auto &w : master_windows[ids[s]]) if (w.allow_read) {
                    // Video ports can also modify backing memory indirectly.
                    if (w.cartridge != CartridgeBus::Kind::None ||
                        w.target_id.find(".vram") != std::string::npos ||
                        w.target_id.find(".cram") != std::string::npos ||
                        (!banks.count(w.target_id) && !extra_mailboxes.count(w.target_id) &&
                         w.target_id != "board.bridge_m68k_to_z80" && !is_output_only_target(w.target_id)))
                        ws.primary_only = false;
                    for (int writer : scheduled) if (writer && size_t(writer) != s) {
                        for (const auto &out : master_windows[ids[size_t(writer)]]) {
                            if (!out.allow_write) continue;
                            if (out.target_id == w.target_id || out.target_id == w.via_id ||
                                (!banks.count(out.target_id) && !extra_mailboxes.count(out.target_id) &&
                                 !bank_selectors.count(out.target_id) && !is_output_only_target(out.target_id) &&
                                 out.target_id != "board.bridge_m68k_to_z80"))
                                ws.primary_only = false;
                        }
                    }
                    if (!ws.primary_only) break;
                }
            }
        }
        auto wake_epoch = [&](const WarpSlot &ws) {
            uint64_t sum = step_wake_writes;
            for (const auto *p : ws.watched) sum += *p;
            return sum;
        };
        auto slot_clock = [&](int s) -> const RationalClock & {
            switch (s) {
            case 0: return m68k_clock;
            case 1: return cpu_6507_clock;
            case 2: return spc700_clock;
            case 3: return cpu_nes_clock;
            case 4: return sh4_clock;
            case 5: return z80_clock;
            default: return active[size_t(s - 6)]->clock;
            }
        };
        auto tick_warp_audio = [&](int s, uint64_t delta) {
            ExtraCpu *extra = s >= 6 ? active[size_t(s - 6)] : nullptr;
            AicaSampler *sampler = extra ? extra->sampler : nullptr;
            if (skip_audio && !sampler) return true;
            while (delta) {
                const unsigned chunk = unsigned(std::min<uint64_t>(delta, 1u << 20));
                delta -= chunk;
                if (sampler) sampler->tick(chunk, extra->clock.hz, kAudioSampleRate);
                if (skip_audio) {
                    // Only what the guest can observe has to follow the clock.
                } else if (s == 0) m68k_sound.advance(chunk);
                else if (s == 5) z80_sound.advance(chunk);
                else extra->sound.advance(chunk);
                if (std::chrono::steady_clock::now() >= deadline) return false;
            }
            return true;
        };
        uint64_t writes_before = 0;

        bool running_ahead = !ahead.empty();
        uint64_t last_step = steps_completed + max_ticks; // Jumps count against it.
        unsigned until_check = 1;
        for (;;) {
            if (steps_completed >= last_step) {
                // The budget counts instructions in bus order.
                running_ahead = false;
                if (!settle(dispatched)) return "tick_limit";
                continue;
            }
            if (--until_check == 0) {
                until_check = 1024;
                auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start).count();
                if (elapsed_ms >= static_cast<int64_t>(timeout_ms)) {
                    return "timeout";
                }
            }

            if (gates_changed) {
                gated = sh4_active && !sh4.reset_held ? resettable : BoardScheduler::Master{-1, nullptr};
                for (const auto &candidate : controlled) {
                    if (!active[size_t(candidate.id - 6)]->released()) continue;
                    if (!gated.clock || RationalClock::less(*candidate.clock, *gated.clock))
                        gated = candidate; // candidates are in increasing ID order
                }
                gates_changed = false;
            }
            const auto master = scheduler.next(gated.clock ? &gated : nullptr);
            const bool external = master.id == gated.id;
            const int chosen = master.id;
            if (chosen < 0) return "no_active_masters";
            const RationalClock best = *master.clock; // before instruction and bus waits

            const auto dispatch_ns = external ? best.to_ns() : scheduler.winner_ns();
            if (dispatch_ns >= next_event_ns) {
                // A transfer can finish sooner than the event that a stretch
                // was meant for. Every instruction before it comes first.
                if (settle({{next_event_ns, 1000000000}, -1})) continue;
                flush_sound();
                // The capture interval is [0, deadline). No dispatch, input or
                // video sampling at the first boundary at or beyond the deadline.
                if (until_us && dispatch_ns >= until_us * 1000) {
                    boundary_ns = dispatch_ns;
                    return "guest_time_limit";
                }
                if (play_window && dispatch_ns >= next_pump) {
                    const auto ns = dispatch_ns;
                    // A slow board clock can advance seconds in one instruction.
                    // Keep waiting responsive and honor the wall-clock budget.
                    using Clock = std::chrono::steady_clock;
                    const auto target = ns >= uint64_t{timeout_ms} * 1000000 ? deadline :
                        std::min(deadline, epoch + std::chrono::duration_cast<Clock::duration>(
                            std::chrono::nanoseconds(ns)));
                    auto now = Clock::now();
                    do {
                        if (now >= deadline) return "timeout";
                        if (now < target)
                            std::this_thread::sleep_until(std::min(target, now + std::chrono::milliseconds(8)));
                        if (!play_window->pump()) return "window_closed";
                        now = Clock::now();
                    } while (now < target);
                    if (now >= deadline) return "timeout";
                    if (now - target > std::chrono::milliseconds(40)) epoch += now - target;
                    next_pump = ns + 8000000;
                }
                if (streaming && dispatch_ns >= next_audio) {
                    if (!stream_board_audio(*this, monitor, monitor.error)) return "stream_fault";
                    next_audio += 33333333;
                }
                if (next_input < inputs.size()) deliver_due_inputs(dispatch_ns);
                if (video_capture_fps > 0 && dispatch_ns >= next_video_capture_ns) {
                    maybe_capture_video_frame(dispatch_ns);
                }

                // Both move data in the same memories, so the earlier goes first.
                while (dispatch_ns >= std::min(media.due_ns, ps1_dma.due_ns)) {
                    if (media.due_ns <= ps1_dma.due_ns) {
                        media.advance();
                        continue;
                    }
                    const auto due = ps1_dma.due_ns;
                    if (ps1_dma.advance()) continue;
                    trigger_fault("ps1_dma_transfer", ps1_dma_id, mdec_id, "", "write", ps1_dma.error, 0, 0, 4, due);
                    return "bus_fault";
                }
                media.rearm = ps1_dma.rearm = false;

                next_event_ns = until_us ? until_us * 1000 : UINT64_MAX;
                next_event_ns = std::min({next_event_ns, media.due_ns, ps1_dma.due_ns});
                if (play_window) next_event_ns = std::min(next_event_ns, next_pump);
                if (streaming) next_event_ns = std::min(next_event_ns, next_audio);
                if (next_input < inputs.size()) next_event_ns = std::min(next_event_ns, inputs[next_input].time_ns);
                if (video_capture_fps > 0) next_event_ns = std::min(next_event_ns, next_video_capture_ns);
            }

            dispatched = {best, chosen};
            const bool warp_slot = warping && !external && warp[size_t(chosen)].eligible;
            if (warp_slot) {
                auto &ws = warp[size_t(chosen)];
                if (ws.settled && ws.at_anchor && dispatch_ns < ws.wake_ns &&
                    wake_epoch(ws) == ws.wake_epoch) {
                    uint64_t target = std::min(next_event_ns, ws.wake_ns);
                    // A settled ROM loop polling only the 60 Hz clock
                    // cannot observe another CPU. A worker isolated from
                    // its peers can also skip to that primary timer edge.
                    const bool timer_wait = ws.timer_only && ws.wake_ns != UINT64_MAX;
                    const auto &primary = warp[0];
                    const bool primary_wait = ws.primary_only && primary.settled &&
                        primary.timer_only && primary.wake_ns != UINT64_MAX;
                    if (primary_wait) target = std::min(target, primary.wake_ns);
                    if (!timer_wait && !primary_wait) for (int s : scheduled) {
                        if (s == chosen) continue;
                        const auto &other = warp[size_t(s)];
                        const uint64_t horizon = other.settled && wake_epoch(other) == other.wake_epoch
                            ? other.wake_ns : slot_clock(s).to_ns();
                        target = std::min(target, horizon);
                        if (target <= dispatch_ns) break;
                    }
                    if (gated.clock) target = std::min(target, gated.clock->to_ns());
                    if (target != UINT64_MAX && target > dispatch_ns) {
                        // A tick-only run may have a replay event arbitrarily
                        // far in the future. Never spend more than a guest
                        // second in a single jump, even with media disabled.
                        target = dispatch_ns + std::min<uint64_t>(target - dispatch_ns, 1000000000ULL);
                        RationalClock &clock = *ws.clock;
                        const uint64_t want = mul_u64_div_ceil(target, clock.hz, 1000000000ULL);
                        if (want > clock.cycles && want - clock.cycles >= ws.period) {
                            const uint64_t delta = (want - clock.cycles) / ws.period * ws.period;
                            clock.cycles += delta;
                            ws.anchor_cycles += delta;
                            if (!tick_warp_audio(chosen, delta)) return "timeout";
                            profiles[size_t(chosen)]->idle += delta;
                            ++warp_jumps;
                            warp_cycles += delta;
                            --last_step;
                            scheduler.refresh();
                            continue;
                        }
                    }
                }
                step_io_reads = 0;
                writes_before = step_bus_writes + *ws.own_stores;
            }

            ExtraCpu *extra = nullptr;
            switch (chosen) {
            case 0: {
                const auto cycles = m68k->step();
                m68k_clock.cycles += cycles;
                if (!skip_audio) m68k_sound.advance(cycles);
                break;
            }
            case 1: {
                const auto cycles = cpu_6507.step();
                cpu_6507_clock.cycles += cycles;
                // Bus callbacks may already have advanced the master clock by
                // wait states. Only charge them once, including for peripherals.
                const auto elapsed = static_cast<unsigned>(cpu_6507_clock.cycles - best.cycles);
                if (elapsed) {
                    riot.tick(elapsed);
                    if (!skip_audio) {
                        tia.tick_audio(elapsed, cpu_6507_clock.hz, kAudioSampleRate);
                        atari_sound.advance(elapsed);
                    }
                }
                break;
            }
            case 2: {
                const auto cycles = spc700.step();
                spc700_clock.cycles += cycles;
                break;
            }
            case 3: {
                const auto cycles = cpu_nes.step();
                cpu_nes_clock.cycles += cycles;
                const auto elapsed = cpu_nes_clock.cycles - best.cycles;
                nes_apu_clock.advance(elapsed);
                if (!skip_audio) nes_sound.advance(elapsed);
                break;
            }
            case 4: {
                const auto cycles = sh4.step();
                sh4_clock.cycles += cycles;
                break;
            }
            case 5: {
                const auto cycles = z80.step();
                z80_clock.cycles += cycles;
                if (!skip_audio) z80_sound.advance(z80_clock.cycles - best.cycles);
                break;
            }
            default: {
                extra = active[static_cast<size_t>(chosen - 6)];
                if (extra->ahead) extra->ahead->commit(extra->stores);
                const auto cycles = extra->step();
                extra->clock.cycles += cycles;
                const auto elapsed = extra->clock.cycles - best.cycles;
                if (extra->sampler)
                    extra->sampler->tick(static_cast<unsigned>(elapsed), extra->clock.hz, kAudioSampleRate);
                if (!skip_audio) extra->sound.advance(elapsed);
                if (extra->faulted() && !fault.active) {
                    trigger_fault(extra->fault_reason(), extra->instance_id, extra->instance_id,
                                  extra->instance_id, "exec", "extra CPU execution fault", extra->current_pc(),
                                  extra->current_pc(), 1, extra->clock.to_ns());
                    return "cpu_fault";
                }
            }
            }

            if (!profiles.empty() && profiles[chosen]) {
                // The cores retain the instruction PC after step(). Use the
                // selected clock's delta so MMIO and polling waits count once.
                const uint32_t pc = chosen == 0 ? m68k->instruction_pc : chosen == 1 ? cpu_6507.instruction_pc :
                    chosen == 2 ? spc700.instruction_pc : chosen == 3 ? cpu_nes.instruction_pc :
                    chosen == 4 ? sh4.instruction_pc : chosen == 5 ? z80.instruction_pc :
                    extra->current_pc();
                profiles[chosen]->account(pc, master.clock->cycles - best.cycles);
                if (warp_slot) {
                    auto &ws = warp[size_t(chosen)];
                    const auto *prof = profiles[size_t(chosen)];
                    // Microsecond reads change too rapidly to skip. Other
                    // device reads may acknowledge or consume a register.
                    const bool quiet = pc >= prof->begin && pc < prof->end &&
                        step_bus_writes + *ws.own_stores == writes_before && !(step_io_reads & (2 | 8));
                    if (!quiet) {
                        ws.settled = false;
                        ws.streak = 0;
                    } else {
                        const uint64_t observed = wake_epoch(ws);
                        // If the counter changed part way through settling,
                        // the pending branch may already be leaving the loop.
                        if (!ws.streak || observed != ws.wake_epoch || dispatch_ns >= ws.wake_ns) {
                            ws.settled = false;
                            ws.streak = 0;
                            ws.wake_epoch = observed;
                            ws.wake_ns = UINT64_MAX;
                            ws.anchor_pc = pc;
                            ws.period = 0;
                            ws.timer_only = ws.timer_capable;
                        }
                        if (step_io_reads & (2 | 4 | 8 | 16)) ws.timer_only = false;
                        if ((step_io_reads & 1) && ws.wake_ns == UINT64_MAX) {
                            const uint64_t tick = dispatch_ns * 60 / 1000000000ULL + 1;
                            ws.wake_ns = (tick * 1000000000ULL + 59) / 60;
                        }
                        ws.at_anchor = pc == ws.anchor_pc;
                        if (ws.at_anchor) {
                            if (ws.streak) {
                                const auto period = master.clock->cycles - ws.anchor_cycles;
                                ws.settled = ws.streak >= kWarpSettleSteps && period && period == ws.period;
                                ws.period = period;
                            }
                            ws.anchor_cycles = master.clock->cycles;
                        }
                        if (ws.streak < kWarpSettleSteps) ++ws.streak;
                    }
                }
            }
            if (media.rearm || ps1_dma.rearm) {
                next_event_ns = std::min({next_event_ns, media.due_ns, ps1_dma.due_ns});
                media.rearm = ps1_dma.rearm = false;
            }
            ++steps_completed;
            if (fault.active) return "bus_fault";
            // The other processors have their own check above.
            const auto stopped = [&](const auto &cpu, const std::string &id, const char *what,
                                     uint32_t address, uint8_t width, const RationalClock &clock) {
                if (!cpu.faulted) return false;
                trigger_fault(cpu.fault_reason ? cpu.fault_reason : "cpu_fault", id, id, id, "exec", what,
                              cpu.instruction_pc, address, width, clock.to_ns());
                return true;
            };
            if ((chosen == 1 && stopped(cpu_6507, cpu_6507_id, "6507 execution fault",
                                        cpu_6507.fault_address, 1, cpu_6507_clock)) ||
                (chosen == 3 && stopped(cpu_nes, cpu_nes_id, "6502 execution fault",
                                        cpu_nes.fault_address, 1, cpu_nes_clock)) ||
                (chosen == 2 && stopped(spc700, spc700_id, "SPC700 execution fault",
                                        spc700.instruction_pc, 1, spc700_clock)) ||
                (chosen == 4 && stopped(sh4, sh4_id, "SH-4 execution fault",
                                        sh4.instruction_pc, 2, sh4_clock)) ||
                (chosen == 5 && stopped(z80, z80_id, "Z80A execution fault",
                                        z80.instruction_pc, 1, z80_clock))) return "cpu_fault";
            if (running_ahead && extra && extra->ahead) step_ahead(*extra, next_event_ns, last_step - steps_completed);
            if (external) gates_changed = true;
            else scheduler.refresh(master.index);
        }
    }
};

void BoardM68k::bind_memory(bool warping) {
    ram_.init(board_.master_windows[master_id_], board_.banks, board_.write_counter(master_id_),
              warping ? nullptr : &board_.decoder_transactions);
}

void BoardM68k::reset_cpu() {
    bind_memory(board_.warp_idle);
    setModel(moira::Model::M68000);
    clock = 0;
    instructions = 0;
    wait_cycles = 0;
    moira::Moira::reset();
    instruction_pc = getPC();
}

unsigned BoardM68k::step() {
    last_sync_cycles_ = 0;
    instruction_pc = getPC();
    try {
        execute();
        ++instructions;
    } catch (const BoardAccessFaultException &) {
        return 0;
    }
    return static_cast<unsigned>(last_sync_cycles_ > 0 ? last_sync_cycles_ : 4);
}

moira::u8 BoardM68k::read8(moira::u32 addr) const {
    uint32_t fast;
    if (!board_.fault.active && ram_.read(addr & 0xffffffu, 1, fast)) {
        if ((addr & 0xffffffu) >= idle_rom_end) board_.step_io_reads |= 16;
        return static_cast<moira::u8>(fast);
    }
    uint32_t waits = 0;
    uint32_t v;
    if (board_.fault.active || !sampled || !sampled->read_latch(addr & 0xffffffu, v, waits))
        v = board_.bus_read(master_id_, addr & 0xFFFFFFu, 1, true, waits);
    const_cast<BoardM68k *>(this)->wait_cycles += waits;
    const_cast<BoardM68k *>(this)->last_sync_cycles_ += static_cast<int>(waits);
    if (board_.fault.active) throw BoardAccessFaultException{};
    return static_cast<moira::u8>(v & 0xFFu);
}
moira::u16 BoardM68k::read16(moira::u32 addr) const {
    uint32_t fast;
    if (!board_.fault.active && ram_.read(addr & 0xffffffu, 2, fast)) {
        if ((addr & 0xffffffu) >= idle_rom_end) board_.step_io_reads |= 16;
        return static_cast<moira::u16>((fast << 8) | (fast >> 8));
    }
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
    if (!board_.fault.active && ram_.write(addr & 0xffffffu, 1, val)) return;
    uint32_t waits = 0;
    board_.bus_write(master_id_, addr & 0xFFFFFFu, 1, val, true, waits);
    const_cast<BoardM68k *>(this)->wait_cycles += waits;
    const_cast<BoardM68k *>(this)->last_sync_cycles_ += static_cast<int>(waits);
    if (board_.fault.active) throw BoardAccessFaultException{};
}
void BoardM68k::write16(moira::u32 addr, moira::u16 val) const {
    if (!board_.fault.active && ram_.write(addr & 0xffffffu, 2, (val << 8) | (val >> 8))) return;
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
    verify::output() << json_canonical(obj) << "\n";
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
    ResolveReport r = resolve_machine_file(lock_path);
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

static int run_custom_board(int argc, const char *const *argv) {
    using namespace boothush::board;
    std::string board_path, images_path, input_path, evidence_dir;
    uint64_t ticks = 10000;
    uint64_t until_us = 0;
    uint32_t timeout_ms = 10000;
    uint32_t video_fps = 0;
    uint64_t video_from_us = 0;
    bool warp_idle = false, skip_audio = false, skip_video = false, single_steps = false;
    bool rgb_256 = false, snes_audio = false;
    uint64_t snes_stride = 0, snes_top_diffs = 0, snes_diff_scale = 0, snes_audio_first = 0, snes_audio_count = 0;
    bool snes_audio_first_set = false, snes_audio_count_set = false;
    double snes_min_psnr = -1.0, snes_min_channel_psnr = -1.0, snes_max_channel_psnr_spread = -1.0, snes_min_p01_psnr = -1.0, snes_min_p05_psnr = -1.0, snes_min_p10_psnr = -1.0, snes_min_p25_psnr = -1.0, snes_min_p50_psnr = -1.0, snes_min_p75_psnr = -1.0, snes_min_p90_psnr = -1.0, snes_max_mae = -1.0, snes_max_channel_mae = -1.0, snes_max_channel_mae_spread = -1.0, snes_max_mean_rmse = -1.0, snes_max_p25_mae = -1.0, snes_max_p50_mae = -1.0, snes_max_p75_mae = -1.0, snes_max_p90_mae = -1.0, snes_max_p95_mae = -1.0, snes_max_p99_mae = -1.0, snes_min_worst_psnr = -1.0, snes_max_worst_mae = -1.0, snes_max_worst_bbox_frac = -1.0, snes_min_exact_frac = -1.0, snes_min_exact_frame_frac = -1.0, snes_min_q3_frac = -1.0, snes_min_worst_q3_frac = -1.0, snes_max_channel_bias = -1.0, snes_max_luma_diff = -1.0, snes_max_p50_luma_diff = -1.0, snes_max_p95_luma_diff = -1.0, snes_max_frame_luma_diff = -1.0, snes_max_luma_std_diff = -1.0, snes_max_luma_step_delta = -1.0, snes_min_luma_corr = -2.0, snes_min_audio_corr = -2.0, snes_min_rms_ratio = -1.0, snes_max_rms_ratio = -1.0, snes_min_rms_p10_ratio = -1.0, snes_max_rms_p10_ratio = -1.0, snes_min_rms_p25_ratio = -1.0, snes_max_rms_p25_ratio = -1.0, snes_min_rms_p50_ratio = -1.0, snes_max_rms_p50_ratio = -1.0, snes_min_rms_p95_ratio = -1.0, snes_max_rms_p95_ratio = -1.0, snes_min_rms_max_ratio = -1.0, snes_max_rms_max_ratio = -1.0, snes_min_peak_ratio = -1.0, snes_max_peak_ratio = -1.0, snes_min_active_rms_ratio = -1.0, snes_max_active_rms_ratio = -1.0, snes_min_active_audio_frac = -1.0, snes_max_audio_mean_rms_diff = -1.0, snes_max_audio_p50_rms_diff = -1.0, snes_max_audio_p95_rms_diff = -1.0, snes_max_audio_max_rms_diff = -1.0, snes_max_psnr_drop = -1.0, snes_max_channel_psnr_drop = -1.0, snes_max_channel_psnr_spread_increase = -1.0, snes_max_channel_mae_spread_increase = -1.0, snes_max_p01_psnr_drop = -1.0, snes_max_p05_psnr_drop = -1.0, snes_max_p10_psnr_drop = -1.0, snes_max_p25_psnr_drop = -1.0, snes_max_p50_psnr_drop = -1.0, snes_max_p75_psnr_drop = -1.0, snes_max_p90_psnr_drop = -1.0, snes_max_worst_psnr_drop = -1.0, snes_max_mae_increase = -1.0, snes_max_p25_mae_increase = -1.0, snes_max_p75_mae_increase = -1.0, snes_max_p90_mae_increase = -1.0, snes_max_p95_mae_increase = -1.0, snes_max_p50_luma_diff_increase = -1.0, snes_max_p95_luma_diff_increase = -1.0, snes_max_rmse_increase = -1.0, snes_max_exact_frac_drop = -1.0, snes_max_q3_frac_drop = -1.0, snes_max_luma_corr_drop = -1.0, snes_max_audio_corr_drop = -1.0, snes_max_rms_ratio_drift = -1.0, snes_max_rms_p50_ratio_drift = -1.0, snes_max_rms_p95_ratio_drift = -1.0, snes_max_rms_max_ratio_drift = -1.0, snes_max_active_rms_ratio_drift = -1.0, snes_max_peak_ratio_drift = -1.0, snes_max_audio_mean_rms_diff_increase = -1.0, snes_max_audio_p50_rms_diff_increase = -1.0, snes_max_audio_p95_rms_diff_increase = -1.0;
    int snes_max_video_lag = -1, snes_max_audio_lag = -1;
    int64_t snes_max_audio_clip = -1, snes_min_audio_peak = -1, snes_max_audio_peak = -1, snes_max_audio_silent_frames = -1, snes_max_audio_silence_delta = -1, snes_max_diff_frames = -1, snes_min_exact_frames = -1, snes_min_nonblack_frames = -1, snes_max_black_frame_delta = -1, snes_max_channel_err = -1, snes_min_peak_levels = -1;
    std::string idle_labels, rgb_path, dump_dir, snes_report, snes_summary_md, snes_diff_dir, snes_csv, snes_audio_csv, snes_scenes, snes_baseline, snes_roi;
    std::vector<std::string> idle_ranges, snes_ranges;
    bool strict_full = false;
    bool coalesce_polls = false;
    bool window_requested = false, check_stream = false, look_controls = false, gamepad = false;
    unsigned stem_seconds = 0;
    unsigned recording_seconds = 0;
    bool dashboard = false;
    Scanlines scanlines = Scanlines::off;
    bool filter_set = false;
    std::string labels, dashboard_bmp, panel_frames, activity_json;
    std::set<std::string> mute_audio;
    std::vector<std::string> overlays;
    std::vector<std::string> inspect_specs; // BANK_ID:OFFSET:LENGTH
    std::string battery_spec, battery_path, save_path;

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
        else if (arg == "--warp-idle") warp_idle = true;
        else if (arg == "--skip-audio") skip_audio = true;
        else if (arg == "--skip-video") skip_video = true;
        else if (arg == "--skip-media") skip_audio = skip_video = true;
        else if (arg == "--single-steps") single_steps = true;
        else if (arg == "--video-rgb-256") rgb_256 = true;
        else if (arg == "--snes-audio") snes_audio = true;
        else if (arg == "--snes-stride" && i + 1 < argc) {
            if (snes_stride || !parse_board_number(argv[++i], snes_stride, 216000) || !snes_stride) {
                print_error_json("invalid_arguments", "supply --snes-stride once, in 1..216000");
                return 2;
            }
        }
        else if (arg == "--snes-top-diffs" && i + 1 < argc) {
            if (snes_top_diffs || !parse_board_number(argv[++i], snes_top_diffs, 5) || !snes_top_diffs) {
                print_error_json("invalid_arguments", "supply --snes-top-diffs once, in 1..5");
                return 2;
            }
        }
        else if (arg == "--snes-diff-scale" && i + 1 < argc) {
            if (snes_diff_scale || !parse_board_number(argv[++i], snes_diff_scale, 16) || !snes_diff_scale) {
                print_error_json("invalid_arguments", "supply --snes-diff-scale once, in 1..16");
                return 2;
            }
        }
        else if (arg == "--snes-audio-first" && i + 1 < argc) {
            if (snes_audio_first_set || !parse_board_number(argv[++i], snes_audio_first, 216000ULL)) {
                print_error_json("invalid_arguments", "supply --snes-audio-first once, in 0..216000");
                return 2;
            }
            snes_audio_first_set = true;
        }
        else if (arg == "--snes-audio-count" && i + 1 < argc) {
            if (snes_audio_count_set || !parse_board_number(argv[++i], snes_audio_count, 216000ULL)) {
                print_error_json("invalid_arguments", "supply --snes-audio-count once, in 0..216000");
                return 2;
            }
            snes_audio_count_set = true;
        }
        else if (arg == "--idle-range" && i + 1 < argc) idle_ranges.emplace_back(argv[++i]);
        else if (arg == "--snes-range" && i + 1 < argc) snes_ranges.emplace_back(argv[++i]);
        else if ((arg == "--idle-labels" || arg == "--video-rgb" || arg == "--compare-snes" ||
                  arg == "--snes-report" || arg == "--snes-summary-md" || arg == "--snes-diff-dir" ||
                  arg == "--snes-csv" || arg == "--snes-audio-csv" || arg == "--snes-scenes" || arg == "--snes-baseline" ||
                  arg == "--snes-roi") && i + 1 < argc) {
            auto &value = arg == "--idle-labels" ? idle_labels : arg == "--video-rgb" ? rgb_path :
                          arg == "--compare-snes" ? dump_dir : arg == "--snes-report" ? snes_report :
                          arg == "--snes-summary-md" ? snes_summary_md :
                          arg == "--snes-diff-dir" ? snes_diff_dir : arg == "--snes-csv" ? snes_csv :
                          arg == "--snes-audio-csv" ? snes_audio_csv :
                          arg == "--snes-scenes" ? snes_scenes :
                          arg == "--snes-baseline" ? snes_baseline : snes_roi;
            if (!value.empty() || !*argv[i+1] || std::string_view(argv[i+1]).starts_with("--")) {
                print_error_json("invalid_arguments", "supply " + arg + " once with a nonempty path");
                return 2;
            }
            value = argv[++i];
        }
        else if (arg == "--min-psnr" && i + 1 < argc) {
            if (snes_min_psnr >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_psnr, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --min-psnr once in 0..99");
                return 2;
            }
        }
        else if (arg == "--min-channel-psnr" && i + 1 < argc) {
            if (snes_min_channel_psnr >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_channel_psnr, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --min-channel-psnr once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-channel-psnr-spread" && i + 1 < argc) {
            if (snes_max_channel_psnr_spread >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_channel_psnr_spread, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-channel-psnr-spread once in 0..99");
                return 2;
            }
        }
        else if (arg == "--min-p01-psnr" && i + 1 < argc) {
            if (snes_min_p01_psnr >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_p01_psnr, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --min-p01-psnr once in 0..99");
                return 2;
            }
        }
        else if (arg == "--min-p05-psnr" && i + 1 < argc) {
            if (snes_min_p05_psnr >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_p05_psnr, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --min-p05-psnr once in 0..99");
                return 2;
            }
        }
        else if (arg == "--min-p10-psnr" && i + 1 < argc) {
            if (snes_min_p10_psnr >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_p10_psnr, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --min-p10-psnr once in 0..99");
                return 2;
            }
        }
        else if (arg == "--min-p25-psnr" && i + 1 < argc) {
            if (snes_min_p25_psnr >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_p25_psnr, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --min-p25-psnr once in 0..99");
                return 2;
            }
        }
        else if (arg == "--min-p50-psnr" && i + 1 < argc) {
            if (snes_min_p50_psnr >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_p50_psnr, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --min-p50-psnr once in 0..99");
                return 2;
            }
        }
        else if (arg == "--min-p75-psnr" && i + 1 < argc) {
            if (snes_min_p75_psnr >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_p75_psnr, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --min-p75-psnr once in 0..99");
                return 2;
            }
        }
        else if (arg == "--min-p90-psnr" && i + 1 < argc) {
            if (snes_min_p90_psnr >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_p90_psnr, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --min-p90-psnr once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-mae" && i + 1 < argc) {
            if (snes_max_mae >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_mae, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-mae once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-channel-mae" && i + 1 < argc) {
            if (snes_max_channel_mae >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_channel_mae, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-channel-mae once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-channel-mae-spread" && i + 1 < argc) {
            if (snes_max_channel_mae_spread >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_channel_mae_spread, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-channel-mae-spread once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p25-mae" && i + 1 < argc) {
            if (snes_max_p25_mae >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p25_mae, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p25-mae once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p50-mae" && i + 1 < argc) {
            if (snes_max_p50_mae >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p50_mae, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p50-mae once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p75-mae" && i + 1 < argc) {
            if (snes_max_p75_mae >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p75_mae, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p75-mae once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p90-mae" && i + 1 < argc) {
            if (snes_max_p90_mae >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p90_mae, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p90-mae once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p95-mae" && i + 1 < argc) {
            if (snes_max_p95_mae >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p95_mae, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p95-mae once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-diff-frames" && i + 1 < argc) {
            uint64_t dv = 0;
            if (snes_max_diff_frames >= 0 || !parse_board_number(argv[++i], dv, 216000ULL)) {
                print_error_json("invalid_arguments", "supply --max-diff-frames once in 0..216000");
                return 2;
            }
            snes_max_diff_frames = static_cast<int64_t>(dv);
        }
        else if (arg == "--min-exact-frames" && i + 1 < argc) {
            uint64_t ev = 0;
            if (snes_min_exact_frames >= 0 || !parse_board_number(argv[++i], ev, 216000ULL)) {
                print_error_json("invalid_arguments", "supply --min-exact-frames once in 0..216000");
                return 2;
            }
            snes_min_exact_frames = static_cast<int64_t>(ev);
        }
        else if (arg == "--min-nonblack-frames" && i + 1 < argc) {
            uint64_t nv = 0;
            if (snes_min_nonblack_frames >= 0 || !parse_board_number(argv[++i], nv, 216000ULL)) {
                print_error_json("invalid_arguments", "supply --min-nonblack-frames once in 0..216000");
                return 2;
            }
            snes_min_nonblack_frames = static_cast<int64_t>(nv);
        }
        else if (arg == "--max-black-frame-delta" && i + 1 < argc) {
            uint64_t bv = 0;
            if (snes_max_black_frame_delta >= 0 || !parse_board_number(argv[++i], bv, 216000ULL)) {
                print_error_json("invalid_arguments", "supply --max-black-frame-delta once in 0..216000");
                return 2;
            }
            snes_max_black_frame_delta = static_cast<int64_t>(bv);
        }
        else if (arg == "--max-channel-err" && i + 1 < argc) {
            uint64_t cv = 0;
            if (snes_max_channel_err >= 0 || !parse_board_number(argv[++i], cv, 255ULL)) {
                print_error_json("invalid_arguments", "supply --max-channel-err once in 0..255");
                return 2;
            }
            snes_max_channel_err = static_cast<int64_t>(cv);
        }
        else if (arg == "--min-worst-psnr" && i + 1 < argc) {
            if (snes_min_worst_psnr >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_worst_psnr, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --min-worst-psnr once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-worst-mae" && i + 1 < argc) {
            if (snes_max_worst_mae >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_worst_mae, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-worst-mae once in 0..255");
                return 2;
            }
        }
        else if (arg == "--min-exact-frac" && i + 1 < argc) {
            if (snes_min_exact_frac >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_exact_frac, 0.0, 1.0)) {
                print_error_json("invalid_arguments", "supply --min-exact-frac once in 0..1");
                return 2;
            }
        }
        else if (arg == "--max-worst-bbox-frac" && i + 1 < argc) {
            if (snes_max_worst_bbox_frac >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_worst_bbox_frac, 0.0, 1.0)) {
                print_error_json("invalid_arguments", "supply --max-worst-bbox-frac once in 0..1");
                return 2;
            }
        }
        else if (arg == "--min-peak-levels" && i + 1 < argc) {
            uint64_t pv = 0;
            if (snes_min_peak_levels >= 0 || !parse_board_number(argv[++i], pv, 256)) {
                print_error_json("invalid_arguments", "supply --min-peak-levels once in 0..256");
                return 2;
            }
            snes_min_peak_levels = static_cast<int64_t>(pv);
        }
        else if (arg == "--min-exact-frame-frac" && i + 1 < argc) {
            if (snes_min_exact_frame_frac >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_exact_frame_frac, 0.0, 1.0)) {
                print_error_json("invalid_arguments", "supply --min-exact-frame-frac once in 0..1");
                return 2;
            }
        }
        else if (arg == "--min-q3-frac" && i + 1 < argc) {
            if (snes_min_q3_frac >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_q3_frac, 0.0, 1.0)) {
                print_error_json("invalid_arguments", "supply --min-q3-frac once in 0..1");
                return 2;
            }
        }
        else if (arg == "--min-worst-q3-frac" && i + 1 < argc) {
            if (snes_min_worst_q3_frac >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_worst_q3_frac, 0.0, 1.0)) {
                print_error_json("invalid_arguments", "supply --min-worst-q3-frac once in 0..1");
                return 2;
            }
        }
        else if (arg == "--max-channel-bias" && i + 1 < argc) {
            if (snes_max_channel_bias >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_channel_bias, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-channel-bias once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-luma-diff" && i + 1 < argc) {
            if (snes_max_luma_diff >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_luma_diff, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-luma-diff once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p50-luma-diff" && i + 1 < argc) {
            if (snes_max_p50_luma_diff >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p50_luma_diff, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p50-luma-diff once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p95-luma-diff" && i + 1 < argc) {
            if (snes_max_p95_luma_diff >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p95_luma_diff, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p95-luma-diff once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-frame-luma-diff" && i + 1 < argc) {
            if (snes_max_frame_luma_diff >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_frame_luma_diff, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-frame-luma-diff once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-luma-std-diff" && i + 1 < argc) {
            if (snes_max_luma_std_diff >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_luma_std_diff, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-luma-std-diff once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-mean-rmse" && i + 1 < argc) {
            if (snes_max_mean_rmse >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_mean_rmse, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-mean-rmse once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p99-mae" && i + 1 < argc) {
            if (snes_max_p99_mae >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p99_mae, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p99-mae once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-luma-step-delta" && i + 1 < argc) {
            if (snes_max_luma_step_delta >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_luma_step_delta, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-luma-step-delta once in 0..255");
                return 2;
            }
        }
        else if (arg == "--min-luma-corr" && i + 1 < argc) {
            if (snes_min_luma_corr >= -1.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_luma_corr, -1.0, 1.0)) {
                print_error_json("invalid_arguments", "supply --min-luma-corr once in -1..1");
                return 2;
            }
        }
        else if (arg == "--max-video-lag" && i + 1 < argc) {
            uint64_t lv = 0;
            if (snes_max_video_lag >= 0 || !parse_board_number(argv[++i], lv, 5)) {
                print_error_json("invalid_arguments", "supply --max-video-lag once in 0..5");
                return 2;
            }
            snes_max_video_lag = static_cast<int>(lv);
        }
        else if (arg == "--max-psnr-drop" && i + 1 < argc) {
            if (snes_max_psnr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_psnr_drop, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-psnr-drop once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-channel-psnr-drop" && i + 1 < argc) {
            if (snes_max_channel_psnr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_channel_psnr_drop, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-channel-psnr-drop once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-channel-psnr-spread-increase" && i + 1 < argc) {
            if (snes_max_channel_psnr_spread_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_channel_psnr_spread_increase, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-channel-psnr-spread-increase once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-channel-mae-spread-increase" && i + 1 < argc) {
            if (snes_max_channel_mae_spread_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_channel_mae_spread_increase, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-channel-mae-spread-increase once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p01-psnr-drop" && i + 1 < argc) {
            if (snes_max_p01_psnr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p01_psnr_drop, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-p01-psnr-drop once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-p05-psnr-drop" && i + 1 < argc) {
            if (snes_max_p05_psnr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p05_psnr_drop, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-p05-psnr-drop once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-p10-psnr-drop" && i + 1 < argc) {
            if (snes_max_p10_psnr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p10_psnr_drop, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-p10-psnr-drop once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-p25-psnr-drop" && i + 1 < argc) {
            if (snes_max_p25_psnr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p25_psnr_drop, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-p25-psnr-drop once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-p50-psnr-drop" && i + 1 < argc) {
            if (snes_max_p50_psnr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p50_psnr_drop, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-p50-psnr-drop once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-p75-psnr-drop" && i + 1 < argc) {
            if (snes_max_p75_psnr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p75_psnr_drop, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-p75-psnr-drop once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-p90-psnr-drop" && i + 1 < argc) {
            if (snes_max_p90_psnr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p90_psnr_drop, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-p90-psnr-drop once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-worst-psnr-drop" && i + 1 < argc) {
            if (snes_max_worst_psnr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_worst_psnr_drop, 0.0, 99.0)) {
                print_error_json("invalid_arguments", "supply --max-worst-psnr-drop once in 0..99");
                return 2;
            }
        }
        else if (arg == "--max-mae-increase" && i + 1 < argc) {
            if (snes_max_mae_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_mae_increase, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-mae-increase once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p25-mae-increase" && i + 1 < argc) {
            if (snes_max_p25_mae_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p25_mae_increase, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p25-mae-increase once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p75-mae-increase" && i + 1 < argc) {
            if (snes_max_p75_mae_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p75_mae_increase, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p75-mae-increase once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p90-mae-increase" && i + 1 < argc) {
            if (snes_max_p90_mae_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p90_mae_increase, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p90-mae-increase once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p95-mae-increase" && i + 1 < argc) {
            if (snes_max_p95_mae_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p95_mae_increase, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p95-mae-increase once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p50-luma-diff-increase" && i + 1 < argc) {
            if (snes_max_p50_luma_diff_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p50_luma_diff_increase, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p50-luma-diff-increase once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-p95-luma-diff-increase" && i + 1 < argc) {
            if (snes_max_p95_luma_diff_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_p95_luma_diff_increase, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-p95-luma-diff-increase once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-rmse-increase" && i + 1 < argc) {
            if (snes_max_rmse_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rmse_increase, 0.0, 255.0)) {
                print_error_json("invalid_arguments", "supply --max-rmse-increase once in 0..255");
                return 2;
            }
        }
        else if (arg == "--max-exact-frac-drop" && i + 1 < argc) {
            if (snes_max_exact_frac_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_exact_frac_drop, 0.0, 1.0)) {
                print_error_json("invalid_arguments", "supply --max-exact-frac-drop once in 0..1");
                return 2;
            }
        }
        else if (arg == "--max-q3-frac-drop" && i + 1 < argc) {
            if (snes_max_q3_frac_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_q3_frac_drop, 0.0, 1.0)) {
                print_error_json("invalid_arguments", "supply --max-q3-frac-drop once in 0..1");
                return 2;
            }
        }
        else if (arg == "--max-luma-corr-drop" && i + 1 < argc) {
            if (snes_max_luma_corr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_luma_corr_drop, 0.0, 2.0)) {
                print_error_json("invalid_arguments", "supply --max-luma-corr-drop once in 0..2");
                return 2;
            }
        }
        else if (arg == "--max-audio-corr-drop" && i + 1 < argc) {
            if (snes_max_audio_corr_drop >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_audio_corr_drop, 0.0, 2.0)) {
                print_error_json("invalid_arguments", "supply --max-audio-corr-drop once in 0..2");
                return 2;
            }
        }
        else if (arg == "--max-rms-ratio-drift" && i + 1 < argc) {
            if (snes_max_rms_ratio_drift >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rms_ratio_drift, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-rms-ratio-drift once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-rms-p50-ratio-drift" && i + 1 < argc) {
            if (snes_max_rms_p50_ratio_drift >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rms_p50_ratio_drift, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-rms-p50-ratio-drift once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-rms-p95-ratio-drift" && i + 1 < argc) {
            if (snes_max_rms_p95_ratio_drift >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rms_p95_ratio_drift, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-rms-p95-ratio-drift once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-rms-max-ratio-drift" && i + 1 < argc) {
            if (snes_max_rms_max_ratio_drift >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rms_max_ratio_drift, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-rms-max-ratio-drift once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-active-rms-ratio-drift" && i + 1 < argc) {
            if (snes_max_active_rms_ratio_drift >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_active_rms_ratio_drift, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-active-rms-ratio-drift once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-peak-ratio-drift" && i + 1 < argc) {
            if (snes_max_peak_ratio_drift >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_peak_ratio_drift, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-peak-ratio-drift once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-audio-mean-rms-diff-increase" && i + 1 < argc) {
            if (snes_max_audio_mean_rms_diff_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_audio_mean_rms_diff_increase, 0.0, 32768.0)) {
                print_error_json("invalid_arguments", "supply --max-audio-mean-rms-diff-increase once in 0..32768");
                return 2;
            }
        }
        else if (arg == "--max-audio-p50-rms-diff-increase" && i + 1 < argc) {
            if (snes_max_audio_p50_rms_diff_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_audio_p50_rms_diff_increase, 0.0, 32768.0)) {
                print_error_json("invalid_arguments", "supply --max-audio-p50-rms-diff-increase once in 0..32768");
                return 2;
            }
        }
        else if (arg == "--max-audio-p95-rms-diff-increase" && i + 1 < argc) {
            if (snes_max_audio_p95_rms_diff_increase >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_audio_p95_rms_diff_increase, 0.0, 32768.0)) {
                print_error_json("invalid_arguments", "supply --max-audio-p95-rms-diff-increase once in 0..32768");
                return 2;
            }
        }
        else if (arg == "--min-audio-corr" && i + 1 < argc) {
            if (snes_min_audio_corr >= -1.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_audio_corr, -1.0, 1.0)) {
                print_error_json("invalid_arguments", "supply --min-audio-corr once in -1..1");
                return 2;
            }
        }
        else if (arg == "--min-rms-ratio" && i + 1 < argc) {
            if (snes_min_rms_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_rms_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --min-rms-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-rms-ratio" && i + 1 < argc) {
            if (snes_max_rms_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rms_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-rms-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--min-rms-p10-ratio" && i + 1 < argc) {
            if (snes_min_rms_p10_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_rms_p10_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --min-rms-p10-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-rms-p10-ratio" && i + 1 < argc) {
            if (snes_max_rms_p10_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rms_p10_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-rms-p10-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--min-rms-p25-ratio" && i + 1 < argc) {
            if (snes_min_rms_p25_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_rms_p25_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --min-rms-p25-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-rms-p25-ratio" && i + 1 < argc) {
            if (snes_max_rms_p25_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rms_p25_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-rms-p25-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--min-rms-p50-ratio" && i + 1 < argc) {
            if (snes_min_rms_p50_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_rms_p50_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --min-rms-p50-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-rms-p50-ratio" && i + 1 < argc) {
            if (snes_max_rms_p50_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rms_p50_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-rms-p50-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--min-rms-p95-ratio" && i + 1 < argc) {
            if (snes_min_rms_p95_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_rms_p95_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --min-rms-p95-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-rms-p95-ratio" && i + 1 < argc) {
            if (snes_max_rms_p95_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rms_p95_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-rms-p95-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--min-rms-max-ratio" && i + 1 < argc) {
            if (snes_min_rms_max_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_rms_max_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --min-rms-max-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-rms-max-ratio" && i + 1 < argc) {
            if (snes_max_rms_max_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_rms_max_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-rms-max-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--min-peak-ratio" && i + 1 < argc) {
            if (snes_min_peak_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_peak_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --min-peak-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-peak-ratio" && i + 1 < argc) {
            if (snes_max_peak_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_peak_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-peak-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--min-active-rms-ratio" && i + 1 < argc) {
            if (snes_min_active_rms_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_active_rms_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --min-active-rms-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--max-active-rms-ratio" && i + 1 < argc) {
            if (snes_max_active_rms_ratio >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_active_rms_ratio, 0.0, 10.0)) {
                print_error_json("invalid_arguments", "supply --max-active-rms-ratio once in 0..10");
                return 2;
            }
        }
        else if (arg == "--min-active-audio-frac" && i + 1 < argc) {
            if (snes_min_active_audio_frac >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_min_active_audio_frac, 0.0, 1.0)) {
                print_error_json("invalid_arguments", "supply --min-active-audio-frac once in 0..1");
                return 2;
            }
        }
        else if (arg == "--max-audio-mean-rms-diff" && i + 1 < argc) {
            if (snes_max_audio_mean_rms_diff >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_audio_mean_rms_diff, 0.0, 32768.0)) {
                print_error_json("invalid_arguments", "supply --max-audio-mean-rms-diff once in 0..32768");
                return 2;
            }
        }
        else if (arg == "--max-audio-p50-rms-diff" && i + 1 < argc) {
            if (snes_max_audio_p50_rms_diff >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_audio_p50_rms_diff, 0.0, 32768.0)) {
                print_error_json("invalid_arguments", "supply --max-audio-p50-rms-diff once in 0..32768");
                return 2;
            }
        }
        else if (arg == "--max-audio-p95-rms-diff" && i + 1 < argc) {
            if (snes_max_audio_p95_rms_diff >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_audio_p95_rms_diff, 0.0, 32768.0)) {
                print_error_json("invalid_arguments", "supply --max-audio-p95-rms-diff once in 0..32768");
                return 2;
            }
        }
        else if (arg == "--max-audio-max-rms-diff" && i + 1 < argc) {
            if (snes_max_audio_max_rms_diff >= 0.0 || !SnesComparator::parse_double_opt(argv[++i], snes_max_audio_max_rms_diff, 0.0, 32768.0)) {
                print_error_json("invalid_arguments", "supply --max-audio-max-rms-diff once in 0..32768");
                return 2;
            }
        }
        else if (arg == "--max-audio-lag" && i + 1 < argc) {
            uint64_t lv = 0;
            if (snes_max_audio_lag >= 0 || !parse_board_number(argv[++i], lv, 5)) {
                print_error_json("invalid_arguments", "supply --max-audio-lag once in 0..5");
                return 2;
            }
            snes_max_audio_lag = static_cast<int>(lv);
        }
        else if (arg == "--max-audio-clip" && i + 1 < argc) {
            uint64_t cv = 0;
            if (snes_max_audio_clip >= 0 || !parse_board_number(argv[++i], cv, 100000000ULL)) {
                print_error_json("invalid_arguments", "supply --max-audio-clip once in 0..100000000");
                return 2;
            }
            snes_max_audio_clip = static_cast<int64_t>(cv);
        }
        else if (arg == "--min-audio-peak" && i + 1 < argc) {
            uint64_t mpk = 0;
            if (snes_min_audio_peak >= 0 || !parse_board_number(argv[++i], mpk, 32767ULL)) {
                print_error_json("invalid_arguments", "supply --min-audio-peak once in 0..32767");
                return 2;
            }
            snes_min_audio_peak = static_cast<int64_t>(mpk);
        }
        else if (arg == "--max-audio-peak" && i + 1 < argc) {
            uint64_t pkv = 0;
            if (snes_max_audio_peak >= 0 || !parse_board_number(argv[++i], pkv, 32767ULL)) {
                print_error_json("invalid_arguments", "supply --max-audio-peak once in 0..32767");
                return 2;
            }
            snes_max_audio_peak = static_cast<int64_t>(pkv);
        }
        else if (arg == "--max-audio-silent-frames" && i + 1 < argc) {
            uint64_t sv = 0;
            if (snes_max_audio_silent_frames >= 0 || !parse_board_number(argv[++i], sv, 216000ULL)) {
                print_error_json("invalid_arguments", "supply --max-audio-silent-frames once in 0..216000");
                return 2;
            }
            snes_max_audio_silent_frames = static_cast<int64_t>(sv);
        }
        else if (arg == "--max-audio-silence-delta" && i + 1 < argc) {
            uint64_t sdv = 0;
            if (snes_max_audio_silence_delta >= 0 || !parse_board_number(argv[++i], sdv, 216000ULL)) {
                print_error_json("invalid_arguments", "supply --max-audio-silence-delta once in 0..216000");
                return 2;
            }
            snes_max_audio_silence_delta = static_cast<int64_t>(sdv);
        }
        else if (arg == "--until-us" && i + 1 < argc) {
            if (until_us || !parse_board_number(argv[++i], until_us, 3600000000ULL) || !until_us) {
                print_error_json("invalid_arguments", "supply --until-us once, in 1..3600000000");
                return 2;
            }
        }
        else if ((arg == "--ticks" || arg == "--timeout-ms" || arg == "--video-fps") && i + 1 < argc) {
            uint64_t parsed = 0;
            const uint64_t maximum = arg == "--ticks" ? INT64_MAX : arg == "--timeout-ms" ? 3600000 : 60;
            if (!parse_board_number(argv[++i], parsed, maximum) || !parsed) {
                print_error_json("invalid_arguments", "invalid or out-of-range " + arg);
                return 2;
            }
            if (arg == "--ticks") ticks = parsed;
            else if (arg == "--timeout-ms") timeout_ms = static_cast<uint32_t>(parsed);
            else video_fps = static_cast<uint32_t>(parsed);
        }
        else if (arg == "--video-from-us" && i + 1 < argc) {
            if (video_from_us || !parse_board_number(argv[++i], video_from_us, 3600000000ULL) || !video_from_us) {
                print_error_json("invalid_arguments", "supply --video-from-us once in 1..3600000000");
                return 2;
            }
        }
        else if (arg == "--mute-audio" && i + 1 < argc) mute_audio.insert(argv[++i]);
        else if (arg == "--overlay" && i + 1 < argc) overlays.push_back(argv[++i]);
        else if (arg == "--inspect-bank" && i + 1 < argc) inspect_specs.push_back(argv[++i]);
        else if ((arg == "--battery" || arg == "--battery-file") && i + 1 < argc) {
            auto &value = arg == "--battery" ? battery_spec : battery_path;
            if (!value.empty() || !*argv[i + 1] || std::string(argv[i + 1]).starts_with("--")) {
                print_error_json("invalid_arguments", "supply " + arg + " once with a nonempty value");
                return 2;
            }
            value = argv[++i];
        }
        else if (arg == "--save-file" && i + 1 < argc && save_path.empty() && *argv[i + 1]) save_path = argv[++i];
        else if (arg == "--strict-full") strict_full = true;
        else if (arg == "--coalesce-polls") coalesce_polls = true;
        else if (arg == "--scanlines" && i + 1 < argc) {
            if (filter_set || !parse_scanlines(argv[++i], scanlines)) {
                print_error_json("invalid_arguments", "supply --scanlines off|soft|strong once");
                return 2;
            }
            filter_set = true;
        }
        else if (arg == "--play-window") window_requested = true;
        else if (arg == "--gamepad") gamepad = true;
        else if (arg == "--look-controls") look_controls = true;
        else if (arg == "--check-stream") check_stream = true;
        else if (arg == "--long-audio" && !stem_seconds) stem_seconds = 30;
        else if (arg == "--extended-audio" && !stem_seconds) stem_seconds = 60;
        else if (arg == "--capture-seconds" && i+1<argc && !stem_seconds) {
            uint64_t seconds = 0;
            if (!parse_board_number(argv[++i], seconds, 240) || !seconds) {
                print_error_json("invalid_arguments", "--capture-seconds must be in 1..240");
                return 2;
            }
            recording_seconds = stem_seconds = static_cast<unsigned>(seconds);
        }
        else if (arg == "--dashboard") dashboard = true;
        else if (arg == "--dashboard-labels" && i + 1 < argc) labels = argv[++i];
        else if (arg == "--dashboard-bmp" && i + 1 < argc) dashboard_bmp = argv[++i];
        else if (arg == "--dashboard-frames" && i + 1 < argc) panel_frames = argv[++i];
        else if (arg == "--activity-json" && i + 1 < argc) activity_json = argv[++i];
        else {
            print_error_json("invalid_arguments", "unknown or incomplete option for --machine custom: " + arg);
            return 2;
        }
    }

    const bool capture_panel = !dashboard_bmp.empty() || !panel_frames.empty();
    const bool capture_stream = !rgb_path.empty() || !dump_dir.empty();
    const bool live_snes = dump_dir == "-";
    if ((snes_stride && dump_dir.empty()) ||
        (live_snes && (!until_us || !rgb_path.empty() || !evidence_dir.empty() || !battery_path.empty() || !save_path.empty()))) {
        print_error_json("invalid_arguments", "--compare-snes - requires --until-us and excludes evidence, RGB files and saves. "
                         "--snes-stride requires --compare-snes");
        return 2;
    }
    if (!video_fps && capture_stream) video_fps = 60;
    if ((rgb_256 && rgb_path.empty()) ||
        (dump_dir.empty() && (snes_audio || !snes_report.empty() || !snes_summary_md.empty() || !snes_diff_dir.empty() || !snes_csv.empty() || !snes_audio_csv.empty() ||
                              !snes_scenes.empty() || !snes_baseline.empty() || !snes_roi.empty() || snes_top_diffs > 0 || snes_diff_scale > 0 || !snes_ranges.empty() ||
                              snes_min_psnr >= 0.0 || snes_min_channel_psnr >= 0.0 || snes_max_channel_psnr_spread >= 0.0 || snes_min_p01_psnr >= 0.0 || snes_min_p05_psnr >= 0.0 || snes_min_p10_psnr >= 0.0 || snes_min_p25_psnr >= 0.0 || snes_min_p50_psnr >= 0.0 || snes_min_p75_psnr >= 0.0 || snes_min_p90_psnr >= 0.0 || snes_max_mae >= 0.0 || snes_max_channel_mae >= 0.0 || snes_max_channel_mae_spread >= 0.0 || snes_max_mean_rmse >= 0.0 || snes_max_p25_mae >= 0.0 || snes_max_p50_mae >= 0.0 || snes_max_p75_mae >= 0.0 || snes_max_p90_mae >= 0.0 || snes_max_p95_mae >= 0.0 || snes_max_p99_mae >= 0.0 ||
                              snes_min_worst_psnr >= 0.0 || snes_max_worst_mae >= 0.0 || snes_max_worst_bbox_frac >= 0.0 || snes_min_exact_frac >= 0.0 || snes_min_exact_frame_frac >= 0.0 || snes_min_q3_frac >= 0.0 || snes_min_worst_q3_frac >= 0.0 || snes_max_channel_bias >= 0.0 || snes_max_luma_diff >= 0.0 || snes_max_p50_luma_diff >= 0.0 || snes_max_p95_luma_diff >= 0.0 || snes_max_frame_luma_diff >= 0.0 || snes_max_luma_std_diff >= 0.0 || snes_max_luma_step_delta >= 0.0 || snes_min_luma_corr >= -1.0 || snes_max_video_lag >= 0 ||
                              snes_max_psnr_drop >= 0.0 || snes_max_channel_psnr_drop >= 0.0 || snes_max_channel_psnr_spread_increase >= 0.0 || snes_max_channel_mae_spread_increase >= 0.0 || snes_max_p01_psnr_drop >= 0.0 || snes_max_p05_psnr_drop >= 0.0 || snes_max_p10_psnr_drop >= 0.0 || snes_max_p25_psnr_drop >= 0.0 || snes_max_p50_psnr_drop >= 0.0 || snes_max_p75_psnr_drop >= 0.0 || snes_max_p90_psnr_drop >= 0.0 || snes_max_worst_psnr_drop >= 0.0 || snes_max_mae_increase >= 0.0 || snes_max_p25_mae_increase >= 0.0 || snes_max_p75_mae_increase >= 0.0 || snes_max_p90_mae_increase >= 0.0 || snes_max_p95_mae_increase >= 0.0 || snes_max_p50_luma_diff_increase >= 0.0 || snes_max_p95_luma_diff_increase >= 0.0 || snes_max_rmse_increase >= 0.0 || snes_max_exact_frac_drop >= 0.0 || snes_max_q3_frac_drop >= 0.0 || snes_max_luma_corr_drop >= 0.0 || snes_max_audio_corr_drop >= 0.0 || snes_max_rms_ratio_drift >= 0.0 || snes_max_rms_p50_ratio_drift >= 0.0 || snes_max_rms_p95_ratio_drift >= 0.0 || snes_max_rms_max_ratio_drift >= 0.0 || snes_max_active_rms_ratio_drift >= 0.0 || snes_max_peak_ratio_drift >= 0.0 || snes_max_audio_mean_rms_diff_increase >= 0.0 || snes_max_audio_p50_rms_diff_increase >= 0.0 || snes_max_audio_p95_rms_diff_increase >= 0.0 || snes_max_diff_frames >= 0 || snes_min_exact_frames >= 0 || snes_min_nonblack_frames >= 0 || snes_max_black_frame_delta >= 0 || snes_max_channel_err >= 0 || snes_min_peak_levels >= 0 ||
                              snes_min_audio_corr >= -1.0 || snes_min_rms_ratio >= 0.0 || snes_max_rms_ratio >= 0.0 || snes_min_rms_p10_ratio >= 0.0 || snes_max_rms_p10_ratio >= 0.0 || snes_min_rms_p25_ratio >= 0.0 || snes_max_rms_p25_ratio >= 0.0 || snes_min_rms_p50_ratio >= 0.0 || snes_max_rms_p50_ratio >= 0.0 || snes_min_rms_p95_ratio >= 0.0 || snes_max_rms_p95_ratio >= 0.0 || snes_min_rms_max_ratio >= 0.0 || snes_max_rms_max_ratio >= 0.0 || snes_min_peak_ratio >= 0.0 || snes_max_peak_ratio >= 0.0 || snes_min_active_rms_ratio >= 0.0 || snes_max_active_rms_ratio >= 0.0 || snes_min_active_audio_frac >= 0.0 || snes_max_audio_mean_rms_diff >= 0.0 || snes_max_audio_p50_rms_diff >= 0.0 || snes_max_audio_p95_rms_diff >= 0.0 || snes_max_audio_max_rms_diff >= 0.0 ||
                              snes_audio_first_set || snes_audio_count_set ||
                              snes_max_audio_lag >= 0 || snes_max_audio_clip >= 0 || snes_min_audio_peak >= 0 || snes_max_audio_peak >= 0 || snes_max_audio_silent_frames >= 0 || snes_max_audio_silence_delta >= 0)) ||
        ((snes_max_psnr_drop >= 0.0 || snes_max_channel_psnr_drop >= 0.0 || snes_max_channel_psnr_spread_increase >= 0.0 || snes_max_channel_mae_spread_increase >= 0.0 || snes_max_p01_psnr_drop >= 0.0 || snes_max_p05_psnr_drop >= 0.0 || snes_max_p10_psnr_drop >= 0.0 || snes_max_p25_psnr_drop >= 0.0 || snes_max_p50_psnr_drop >= 0.0 || snes_max_p75_psnr_drop >= 0.0 || snes_max_p90_psnr_drop >= 0.0 || snes_max_worst_psnr_drop >= 0.0 || snes_max_mae_increase >= 0.0 || snes_max_p25_mae_increase >= 0.0 || snes_max_p75_mae_increase >= 0.0 || snes_max_p90_mae_increase >= 0.0 || snes_max_p95_mae_increase >= 0.0 || snes_max_p50_luma_diff_increase >= 0.0 || snes_max_p95_luma_diff_increase >= 0.0 || snes_max_rmse_increase >= 0.0 || snes_max_exact_frac_drop >= 0.0 || snes_max_q3_frac_drop >= 0.0 || snes_max_luma_corr_drop >= 0.0 || snes_max_audio_corr_drop >= 0.0 || snes_max_rms_ratio_drift >= 0.0 || snes_max_rms_p50_ratio_drift >= 0.0 || snes_max_rms_p95_ratio_drift >= 0.0 || snes_max_rms_max_ratio_drift >= 0.0 || snes_max_active_rms_ratio_drift >= 0.0 || snes_max_peak_ratio_drift >= 0.0 || snes_max_audio_mean_rms_diff_increase >= 0.0 || snes_max_audio_p50_rms_diff_increase >= 0.0 || snes_max_audio_p95_rms_diff_increase >= 0.0) && snes_baseline.empty()) ||
        (snes_min_rms_ratio >= 0.0 && snes_max_rms_ratio >= 0.0 && snes_min_rms_ratio > snes_max_rms_ratio) ||
        (snes_min_rms_p10_ratio >= 0.0 && snes_max_rms_p10_ratio >= 0.0 && snes_min_rms_p10_ratio > snes_max_rms_p10_ratio) ||
        (snes_min_rms_p25_ratio >= 0.0 && snes_max_rms_p25_ratio >= 0.0 && snes_min_rms_p25_ratio > snes_max_rms_p25_ratio) ||
        (snes_min_rms_p50_ratio >= 0.0 && snes_max_rms_p50_ratio >= 0.0 && snes_min_rms_p50_ratio > snes_max_rms_p50_ratio) ||
        (snes_min_rms_p95_ratio >= 0.0 && snes_max_rms_p95_ratio >= 0.0 && snes_min_rms_p95_ratio > snes_max_rms_p95_ratio) ||
        (snes_min_rms_max_ratio >= 0.0 && snes_max_rms_max_ratio >= 0.0 && snes_min_rms_max_ratio > snes_max_rms_max_ratio) ||
        (snes_min_peak_ratio >= 0.0 && snes_max_peak_ratio >= 0.0 && snes_min_peak_ratio > snes_max_peak_ratio) ||
        (snes_min_active_rms_ratio >= 0.0 && snes_max_active_rms_ratio >= 0.0 && snes_min_active_rms_ratio > snes_max_active_rms_ratio) ||
        (snes_min_audio_peak >= 0 && snes_max_audio_peak >= 0 && snes_min_audio_peak > snes_max_audio_peak) ||
        ((snes_top_diffs > 0 || snes_diff_scale > 0) && snes_diff_dir.empty()) ||
        (!dump_dir.empty() && video_fps != 60) || (skip_audio && snes_audio) ||
        ((snes_min_audio_corr >= -1.0 || snes_min_rms_ratio >= 0.0 || snes_max_rms_ratio >= 0.0 || snes_min_rms_p10_ratio >= 0.0 || snes_max_rms_p10_ratio >= 0.0 || snes_min_rms_p25_ratio >= 0.0 || snes_max_rms_p25_ratio >= 0.0 || snes_min_rms_p50_ratio >= 0.0 || snes_max_rms_p50_ratio >= 0.0 || snes_min_rms_p95_ratio >= 0.0 || snes_max_rms_p95_ratio >= 0.0 || snes_min_rms_max_ratio >= 0.0 || snes_max_rms_max_ratio >= 0.0 || snes_min_peak_ratio >= 0.0 || snes_max_peak_ratio >= 0.0 || snes_min_active_rms_ratio >= 0.0 || snes_max_active_rms_ratio >= 0.0 || snes_min_active_audio_frac >= 0.0 || snes_audio_first_set || snes_audio_count_set || snes_max_audio_mean_rms_diff >= 0.0 || snes_max_audio_p50_rms_diff >= 0.0 || snes_max_audio_p95_rms_diff >= 0.0 || snes_max_audio_max_rms_diff >= 0.0 || snes_max_audio_lag >= 0 || snes_max_audio_clip >= 0 || snes_min_audio_peak >= 0 || snes_max_audio_peak >= 0 || snes_max_audio_silent_frames >= 0 || snes_max_audio_silence_delta >= 0) && !snes_audio) ||
        snes_ranges.size() > 128 || idle_ranges.size() > 512) {
        print_error_json("invalid_arguments", "--video-rgb-256 requires --video-rgb, SNES options require "
                         "--compare-snes at 60 fps and --snes-audio requires audio enabled "
                         "(maximum 128 SNES ranges and 512 idle ranges)");
        return 2;
    }
    if ((window_requested || check_stream) && (warp_idle || skip_video || skip_audio || capture_stream)) {
        print_error_json("invalid_arguments", "warp, media skipping and RGB comparison require headless execution without streaming");
        return 2;
    }
    if (filter_set && !window_requested && dashboard_bmp.empty()) {
        print_error_json("invalid_arguments", "--scanlines requires --play-window or --dashboard-bmp");
        return 2;
    }
    if (battery_spec.empty() != battery_path.empty()) {
        print_error_json("invalid_arguments", "--battery BANK:OFFSET:LENGTH requires --battery-file PATH and vice versa");
        return 2;
    }
    if (!save_path.empty() && !battery_path.empty()) {
        print_error_json("invalid_arguments", "choose --save-file or --battery-file");
        return 2;
    }
    if (gamepad && !window_requested) {
        print_error_json("invalid_arguments", "--gamepad requires --play-window");
        return 2;
    }
    const bool track_activity = dashboard || capture_panel || !activity_json.empty();
    if ((dashboard && !window_requested) || (capture_panel && window_requested) ||
        (!panel_frames.empty() && !video_fps) || (!labels.empty() && !track_activity)) {
        print_error_json("invalid_arguments",
                         "--dashboard requires --play-window, --dashboard-bmp and --dashboard-frames are headless, "
                         "--dashboard-frames requires --video-fps, --dashboard-labels needs an activity output");
        return 2;
    }
    if (video_from_us && (!video_fps || !dump_dir.empty() || (until_us && video_from_us >= until_us))) {
        print_error_json("invalid_arguments",
                         "--video-from-us requires --video-fps or --video-rgb, must lie before --until-us and excludes --compare-snes");
        return 2;
    }
    for (const auto &path : {activity_json, dashboard_bmp, panel_frames, rgb_path, snes_report}) {
        std::error_code ec;
        if (!path.empty() && fs::exists(board_path_utf8(path), ec)) {
            print_error_json("output_error", "refusing to overwrite existing output: " + path);
            return 2;
        }
    }
    if ((window_requested && (check_stream || !input_path.empty())) ||
        ((window_requested || check_stream) && !evidence_dir.empty())) {
        print_error_json("invalid_arguments", "live play excludes replay and evidence, stream checks exclude evidence");
        return 2;
    }
    if (board_path.empty() || images_path.empty() || ticks == 0 || timeout_ms == 0 ||
        (((stem_seconds && !snes_audio) || (video_fps && !capture_stream) || !panel_frames.empty()) && evidence_dir.empty()) ||
        inspect_specs.size() > 128 || overlays.size() > 128) {
        print_error_json("invalid_arguments",
                         "usage: --machine custom --board LOCK.json --images IMAGES.json [--input REPLAY.json] "
                         "--ticks N --timeout-ms N [--look-controls] [--evidence DIR [--long-audio|--extended-audio]] [--mute-audio ID] [--overlay BANK:OFF:HEX]");
        return 2;
    }

    // Validate locked board first.
    ResolveReport vr = resolve_machine_file(board_path);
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
        verify::output() << json_canonical(out) << "\n";
        return 1;
    }

    // Ensure fresh evidence directory if requested.
    if (!evidence_dir.empty()) {
        std::error_code ec;
        if (fs::exists(board_path_utf8(evidence_dir), ec)) {
            print_error_json("existing_evidence_dir", "refusing to overwrite existing evidence directory: " + evidence_dir);
            return 2;
        }
    }

    CustomBoardMachine machine;
    machine.warp_idle = warp_idle;
    machine.skip_audio = skip_audio;
    machine.single_steps = single_steps;
    machine.skip_video = skip_video && evidence_dir.empty() && !capture_panel && !capture_stream;
    machine.track_activity = track_activity;
    machine.extended_audio = stem_seconds == 60;
    machine.recording_seconds = recording_seconds;
    machine.coalesce_polls = coalesce_polls;
    std::string err;
    if (!machine.init_from_lock(vr.lock_doc, err)) {
        print_error_json("board_init_error", err);
        return 2;
    }
    auto parse_range = [&](const std::string &spec, uint64_t limit, BankInspection &request) {
        const auto c1 = spec.find(':');
        const auto c2 = c1 == std::string::npos ? c1 : spec.find(':', c1 + 1);
        request.id = spec.substr(0, c1);
        auto bank = machine.banks.find(request.id);
        return c2 != std::string::npos && bank != machine.banks.end() &&
               parse_board_number(spec.substr(c1 + 1, c2 - c1 - 1), request.offset, bank->second.usable_bytes) &&
               parse_board_number(spec.substr(c2 + 1), request.length, limit) && request.length &&
               request.length <= bank->second.usable_bytes - request.offset;
    };
    std::vector<BankInspection> inspections_requested;
    for (const auto &spec : inspect_specs) {
        BankInspection request;
        if (!parse_range(spec, 4096, request)) {
            print_error_json("invalid_inspection", "invalid bank, offset or length: " + spec);
            return 2;
        }
        inspections_requested.push_back(std::move(request));
    }
    for (const auto &id : mute_audio) {
        const auto &installed = vr.lock_doc.at("instances").as_array();
        if (std::none_of(installed.begin(), installed.end(), [&](const JsonValue &inst) {
                const auto &role = inst.at("role").as_string();
                return inst.at("instance_id").as_string() == id && !inst.at("disabled").as_bool() &&
                       (role == "audio" || role == "audio_dsp") && backend_is_implemented(inst.at("backend_kind").as_string());
            })) {
            print_error_json("invalid_audio_source", "mute requires a supported audio source: " + id);
            return 2;
        }
    }
    if (!machine.load_images(images_path, err)) {
        print_error_json("image_load_error", err);
        return 2;
    }
    auto &battery = machine.battery;
    if (!save_path.empty() && !machine.mount_save(board_path_utf8(save_path), err)) {
        print_error_json("battery_load_error", err);
        return 2;
    }
    if (!battery_spec.empty()) {
        BankInspection range;
        if (!parse_range(battery_spec, BoardBattery::max_bytes, range)) {
            print_error_json("invalid_battery", "invalid bank, offset or length: " + battery_spec);
            return 2;
        }
        if (!battery.load(battery_path, machine.banks.at(range.id), range.offset, range.length,
                          machine.loaded_segments, err)) {
            print_error_json("battery_load_error", err);
            return 2;
        }
    }
    machine.connect_player();
    if (look_controls) {
        if (!machine.play_bus || machine.player_ram ||
            vr.lock_doc.at("guest_abi").at("version").as_int() != 10 || machine.play_mask != 1023) {
            print_error_json("unsupported_play_profile", "--look-controls requires the v10 play port");
            return 2;
        }
        machine.play_mask |= BoardPlayWindow::look_mask;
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
    if (!machine.load_probes(labels, err)) {
        print_error_json("invalid_dashboard_labels", err);
        return 2;
    }
    if (!machine.load_probes(idle_labels, err, true)) {
        print_error_json("invalid_idle_labels", err);
        return 2;
    }
    for (const auto &spec : idle_ranges) {
        if (!machine.add_idle_range(spec, err)) {
            print_error_json("invalid_idle_range", err);
            return 2;
        }
    }
    if (warp_idle && machine.idle_profiles.empty()) {
        print_error_json("invalid_idle_range", "--warp-idle needs --idle-range or labels with idle_begin and idle_end");
        return 2;
    }
    if (!dump_dir.empty()) {
        machine.snes_comparator = std::make_unique<SnesComparator>();
        auto &comp = *machine.snes_comparator;
        comp.default_dump_dir = board_path_utf8(dump_dir);
        if (!snes_diff_dir.empty()) comp.diff_dir = board_path_utf8(snes_diff_dir);
        if (!snes_csv.empty()) comp.csv_path = board_path_utf8(snes_csv);
        if (!snes_audio_csv.empty()) comp.audio_csv_path = board_path_utf8(snes_audio_csv);
        comp.compare_audio = snes_audio;
        comp.min_psnr = snes_min_psnr;
        comp.min_channel_psnr = snes_min_channel_psnr;
        comp.max_channel_psnr_spread = snes_max_channel_psnr_spread;
        comp.min_p01_psnr = snes_min_p01_psnr;
        comp.min_p05_psnr = snes_min_p05_psnr;
        comp.min_p10_psnr = snes_min_p10_psnr;
        comp.min_p25_psnr = snes_min_p25_psnr;
        comp.min_p50_psnr = snes_min_p50_psnr;
        comp.min_p75_psnr = snes_min_p75_psnr;
        comp.min_p90_psnr = snes_min_p90_psnr;
        comp.max_mae = snes_max_mae;
        comp.max_channel_mae = snes_max_channel_mae;
        comp.max_channel_mae_spread = snes_max_channel_mae_spread;
        comp.max_mean_rmse = snes_max_mean_rmse;
        comp.max_p25_mae = snes_max_p25_mae;
        comp.max_p50_mae = snes_max_p50_mae;
        comp.max_p75_mae = snes_max_p75_mae;
        comp.max_p90_mae = snes_max_p90_mae;
        comp.max_p95_mae = snes_max_p95_mae;
        comp.max_p99_mae = snes_max_p99_mae;
        comp.min_worst_psnr = snes_min_worst_psnr;
        comp.max_worst_mae = snes_max_worst_mae;
        comp.max_worst_bbox_frac = snes_max_worst_bbox_frac;
        comp.min_exact_frac = snes_min_exact_frac;
        comp.min_exact_frame_frac = snes_min_exact_frame_frac;
        comp.min_q3_frac = snes_min_q3_frac;
        comp.min_worst_q3_frac = snes_min_worst_q3_frac;
        comp.max_channel_bias = snes_max_channel_bias;
        comp.max_luma_diff = snes_max_luma_diff;
        comp.max_p50_luma_diff = snes_max_p50_luma_diff;
        comp.max_p95_luma_diff = snes_max_p95_luma_diff;
        comp.max_frame_luma_diff = snes_max_frame_luma_diff;
        comp.max_luma_std_diff = snes_max_luma_std_diff;
        comp.max_luma_step_delta = snes_max_luma_step_delta;
        comp.min_luma_corr = snes_min_luma_corr;
        comp.max_video_lag = snes_max_video_lag;
        comp.max_psnr_drop = snes_max_psnr_drop;
        comp.max_channel_psnr_drop = snes_max_channel_psnr_drop;
        comp.max_channel_psnr_spread_increase = snes_max_channel_psnr_spread_increase;
        comp.max_channel_mae_spread_increase = snes_max_channel_mae_spread_increase;
        comp.max_p01_psnr_drop = snes_max_p01_psnr_drop;
        comp.max_p05_psnr_drop = snes_max_p05_psnr_drop;
        comp.max_p10_psnr_drop = snes_max_p10_psnr_drop;
        comp.max_p25_psnr_drop = snes_max_p25_psnr_drop;
        comp.max_p50_psnr_drop = snes_max_p50_psnr_drop;
        comp.max_p75_psnr_drop = snes_max_p75_psnr_drop;
        comp.max_p90_psnr_drop = snes_max_p90_psnr_drop;
        comp.max_worst_psnr_drop = snes_max_worst_psnr_drop;
        comp.max_mae_increase = snes_max_mae_increase;
        comp.max_p25_mae_increase = snes_max_p25_mae_increase;
        comp.max_p75_mae_increase = snes_max_p75_mae_increase;
        comp.max_p90_mae_increase = snes_max_p90_mae_increase;
        comp.max_p95_mae_increase = snes_max_p95_mae_increase;
        comp.max_p50_luma_diff_increase = snes_max_p50_luma_diff_increase;
        comp.max_p95_luma_diff_increase = snes_max_p95_luma_diff_increase;
        comp.max_rmse_increase = snes_max_rmse_increase;
        comp.max_exact_frac_drop = snes_max_exact_frac_drop;
        comp.max_q3_frac_drop = snes_max_q3_frac_drop;
        comp.max_luma_corr_drop = snes_max_luma_corr_drop;
        comp.max_audio_corr_drop = snes_max_audio_corr_drop;
        comp.max_rms_ratio_drift = snes_max_rms_ratio_drift;
        comp.max_rms_p50_ratio_drift = snes_max_rms_p50_ratio_drift;
        comp.max_rms_p95_ratio_drift = snes_max_rms_p95_ratio_drift;
        comp.max_rms_max_ratio_drift = snes_max_rms_max_ratio_drift;
        comp.max_active_rms_ratio_drift = snes_max_active_rms_ratio_drift;
        comp.max_peak_ratio_drift = snes_max_peak_ratio_drift;
        comp.max_audio_mean_rms_diff_increase = snes_max_audio_mean_rms_diff_increase;
        comp.max_audio_p50_rms_diff_increase = snes_max_audio_p50_rms_diff_increase;
        comp.max_audio_p95_rms_diff_increase = snes_max_audio_p95_rms_diff_increase;
        comp.min_audio_corr = snes_min_audio_corr;
        comp.min_rms_ratio = snes_min_rms_ratio;
        comp.max_rms_ratio = snes_max_rms_ratio;
        comp.min_rms_p10_ratio = snes_min_rms_p10_ratio;
        comp.max_rms_p10_ratio = snes_max_rms_p10_ratio;
        comp.min_rms_p25_ratio = snes_min_rms_p25_ratio;
        comp.max_rms_p25_ratio = snes_max_rms_p25_ratio;
        comp.min_rms_p50_ratio = snes_min_rms_p50_ratio;
        comp.max_rms_p50_ratio = snes_max_rms_p50_ratio;
        comp.min_rms_p95_ratio = snes_min_rms_p95_ratio;
        comp.max_rms_p95_ratio = snes_max_rms_p95_ratio;
        comp.min_rms_max_ratio = snes_min_rms_max_ratio;
        comp.max_rms_max_ratio = snes_max_rms_max_ratio;
        comp.min_peak_ratio = snes_min_peak_ratio;
        comp.max_peak_ratio = snes_max_peak_ratio;
        comp.min_active_rms_ratio = snes_min_active_rms_ratio;
        comp.max_active_rms_ratio = snes_max_active_rms_ratio;
        comp.min_active_audio_frac = snes_min_active_audio_frac;
        comp.audio_first = static_cast<uint32_t>(snes_audio_first);
        comp.audio_count = static_cast<uint32_t>(snes_audio_count);
        comp.max_audio_mean_rms_diff = snes_max_audio_mean_rms_diff;
        comp.max_audio_p50_rms_diff = snes_max_audio_p50_rms_diff;
        comp.max_audio_p95_rms_diff = snes_max_audio_p95_rms_diff;
        comp.max_audio_max_rms_diff = snes_max_audio_max_rms_diff;
        comp.max_audio_lag = snes_max_audio_lag;
        comp.max_audio_clip = snes_max_audio_clip;
        comp.min_audio_peak = snes_min_audio_peak;
        comp.max_audio_peak = snes_max_audio_peak;
        comp.max_audio_silent_frames = snes_max_audio_silent_frames;
        comp.max_audio_silence_delta = snes_max_audio_silence_delta;
        comp.max_diff_frames = snes_max_diff_frames;
        comp.min_exact_frames = snes_min_exact_frames;
        comp.min_nonblack_frames = snes_min_nonblack_frames;
        comp.max_black_frame_delta = snes_max_black_frame_delta;
        comp.max_channel_err_limit = snes_max_channel_err;
        comp.min_peak_levels = snes_min_peak_levels;
        if (!snes_summary_md.empty()) {
            std::error_code sm_ec;
            if (fs::exists(board_path_utf8(snes_summary_md), sm_ec)) {
                print_error_json("output_error", "refusing to overwrite existing output: " + snes_summary_md);
                return 2;
            }
        }
        comp.live = live_snes;
        comp.stride = snes_stride ? static_cast<uint32_t>(snes_stride) : 1;
        comp.top_diffs = snes_top_diffs ? static_cast<uint32_t>(snes_top_diffs) : 1;
        comp.diff_scale = snes_diff_scale ? static_cast<uint32_t>(snes_diff_scale) : 4;
        if (!snes_roi.empty()) {
            if (!SnesComparator::parse_roi_spec(snes_roi, comp.roi_x, comp.roi_y, comp.roi_w, comp.roi_h, err)) {
                print_error_json("invalid_arguments", err);
                return 2;
            }
            comp.has_roi = true;
        }
        if (!snes_baseline.empty()) {
            comp.baseline_path = board_path_utf8(snes_baseline);
            if (!SnesComparator::load_baseline_file(comp.baseline_path, comp.baseline_doc, err)) {
                print_error_json("invalid_snes_baseline", err);
                return 2;
            }
        }
        if (!snes_scenes.empty()) {
            if (!SnesComparator::load_scenes_file(board_path_utf8(snes_scenes), comp.default_dump_dir, comp.ranges, err)) {
                print_error_json("invalid_snes_range", err);
                return 2;
            }
        }
        for (const auto &spec : snes_ranges) {
            SnesCompareRange range;
            if (!SnesComparator::parse_range_spec(spec, comp.default_dump_dir, range, err)) {
                print_error_json("invalid_snes_range", err);
                return 2;
            }
            comp.ranges.push_back(std::move(range));
        }
        if (comp.ranges.size() > 128) {
            print_error_json("invalid_arguments", "maximum 128 SNES ranges");
            return 2;
        }
        // Sampling starts at 1/60 s and excludes the stop boundary.
        const uint32_t frames = until_us ? uint32_t((until_us * 60 - 1) / 1000000) : 0;
        if (!comp.open(frames, err)) {
            print_error_json("invalid_snes_dump", err);
            return 2;
        }
        if (evidence_dir.empty() && rgb_path.empty())
            machine.max_video_frames_override = comp.max_requested_port_frame();
    }
    // Extended evidence is opt-in. Live streaming uses the normal buffers.
    auto configure_stem = [&](const std::string &id, auto &dev) {
        if (stem_seconds) dev.stem_limit = kAudioSampleRate * stem_seconds;
        if (mute_audio.count(id)) dev.muted = true;
    };
    configure_stem("atari2600.tia_audio", machine.tia);
    configure_stem("snes.dsp_sdsp", machine.spc700.dsp);
    configure_stem("genesis.fm_ym2612", machine.ym2612);
    configure_stem("genesis.psg_sn76489", machine.psg);
    if (mute_audio.count("nes.apu_2a03")) machine.nes_apu_muted = true;
    auto configure_pool = [&](auto &pool) {
        for (auto &[id, dev] : pool) configure_stem(id, dev);
    };
    configure_pool(machine.extra_psgs);
    configure_pool(machine.gb_apus);
    configure_pool(machine.pokeys);
    configure_pool(machine.pwms);
    configure_pool(machine.ps1_spus);
    configure_pool(machine.ay_psgs);
    configure_pool(machine.wave_psgs);
    configure_pool(machine.mikey_audios);
    configure_pool(machine.o2_audios);
    configure_pool(machine.dsp_audios);
    configure_pool(machine.samplers);
    configure_pool(machine.extra_tias);
    configure_pool(machine.vrc6_audios);
    configure_pool(machine.opll_audios);
    configure_pool(machine.dpc_audios);

    if (!evidence_dir.empty()) {
        std::error_code ec;
        if (!fs::create_directories(board_path_utf8(evidence_dir), ec)) {
            print_error_json("output_error", "cannot create a fresh evidence directory: " + evidence_dir);
            return 2;
        }
    }
    if (video_fps > 0) {
        if (!evidence_dir.empty()) {
            std::error_code ec;
            machine.video_frames_dir = board_path_utf8(evidence_dir) / "frames";
            if (!fs::create_directory(machine.video_frames_dir, ec)) throw EvidenceWriteFailure{machine.video_frames_dir};
        }
        if (!rgb_path.empty()) {
            machine.video_rgb_path = board_path_utf8(rgb_path);
            machine.video_rgb_out.open(machine.video_rgb_path, std::ios::binary);
            if (!machine.video_rgb_out) throw EvidenceWriteFailure{machine.video_rgb_path};
            machine.video_rgb_crop_256 = rgb_256;
        }
        machine.video_capture_fps = video_fps;
        machine.video_from_ns = video_from_us * 1000;
        machine.next_video_capture_ns = machine.video_sample_ns(1);
    }

    BoardPlayWindow window;
    window.set_display(machine.pce_mixed, scanlines);
    BoardPlaySound sound;
    if (capture_panel) {
        if (!window.configure_dashboard(labels, err)) {
            print_error_json("dashboard_error", err);
            return 2;
        }
        if (!panel_frames.empty()) {
            std::error_code ec;
            if (!fs::create_directories(panel_frames, ec)) {
                print_error_json("output_error", "cannot create fresh panel directory: " + panel_frames);
                return 2;
            }
            machine.panel_frames_dir = panel_frames;
        }
    }
    if (window_requested || check_stream) {
        if ((window_requested && (!machine.play_bus || !machine.player_active())) ||
            (check_stream && machine.audio_clocks.empty() && !(machine.player_ram && machine.play_bus))) {
            print_error_json("unsupported_play_profile", "expected an active player for windowed play or a clocked audio source or player_io for stream checks");
            return 2;
        }
        if (window_requested) {
            if (!window.open(err, machine.play_mask, machine.ps1_gpu_present, dashboard, labels, gamepad)) {
                print_error_json("play_window_error", err);
                return 2;
            }
            machine.play_window = &window;
        }
        machine.streaming = !machine.audio_clocks.empty();
        machine.monitor.channels = machine.audio_channels();
#ifndef BOOTHUSH_BOARD_WINDOW_TEST
        if (window_requested && machine.streaming) {
            if (sound.open(machine.monitor.error, machine.monitor.channels)) machine.monitor.device = &sound;
            else std::cerr << machine.monitor.error << ". Continuing silently.\n";
        }
#endif
    }
    if (dashboard || capture_panel) {
        machine.activity_view = &window;
        window.activity(machine.activity_frame(0));
    }
    if (live_snes)
        machine.snes_pipe = std::make_unique<SnesLiveStream>(*machine.snes_comparator, timeout_ms);
    std::string stop_status = machine.run(ticks, timeout_ms, until_us);
    if (machine.snes_pipe) machine.snes_pipe->finish();
    if (machine.video_rgb_out.is_open()) {
        machine.video_rgb_out.close();
        if (!machine.video_rgb_out) throw EvidenceWriteFailure{machine.video_rgb_path};
    }
    if (machine.streaming && !stream_board_audio(machine, machine.monitor, machine.monitor.error, true))
        stop_status = "stream_fault";
    int exit_code = (stop_status == (until_us ? "guest_time_limit" : "tick_limit") ||
                     stop_status == "window_closed") ? 0 : 1;

    // Sidecars stay outside the deterministic manifest. Preserve the last
    // publication for the dashboard. Counters in the report extend to stop.
    if (!dashboard_bmp.empty()) {
        if (machine.play_rgb.empty()) {
            print_error_json("dashboard_error", "no game frame published before stop");
            return 2;
        }
        if (!window.save_dashboard(dashboard_bmp, machine.play_rgb, err)) {
            print_error_json("output_error", err);
            return 2;
        }
    }
    if (!activity_json.empty() && !write_text_file(activity_json, json_pretty(machine.activity_report()), false, err)) {
        print_error_json("output_error", err);
        return 2;
    }

    // Build deterministic run summary & evidence artifacts.
    JsonValue manifest;
    manifest["schema_version"] = "boothush.custom_run.v1";
    if (warp_idle || skip_audio || skip_video) {
        manifest["warp"]["enabled"] = warp_idle;
        manifest["warp"]["jumps"] = machine.warp_jumps;
        manifest["warp"]["cycles"] = machine.warp_cycles;
        manifest["warp"]["skip_audio"] = machine.skip_audio;
        manifest["warp"]["skip_video"] = machine.skip_video;
    }
    manifest["status"] = stop_status;
    if (window_requested || (!dashboard_bmp.empty() && (filter_set || machine.pce_mixed))) {
        manifest["presentation"]["scanlines"] = std::string(scanline_name(window.scanlines()));
        manifest["presentation"]["source_width"] = int64_t(machine.pce_mixed ? 256 : machine.screen_width());
        manifest["presentation"]["source_height"] = int64_t(machine.pce_mixed ? 224 : machine.screen_height());
    }
    if (window_requested || check_stream) {
        manifest["play"]["input"] = window_requested ? "window_messages" : "headless";
#ifdef BOOTHUSH_BOARD_WINDOW_TEST
        if (window_requested) manifest["play"]["input"] = "hidden_test_messages";
#endif
        manifest["play"]["mixed_samples"] = machine.monitor.samples;
        if (machine.stereo) manifest["play"]["audio_channels"] = uint64_t{machine.audio_channels()};
        manifest["play"]["pcm_sha256"] = machine.monitor.digest();
        manifest["play"]["submitted_samples"] = sound.queued_frames;
        manifest["play"]["rejected_samples"] = sound.dropped_frames;
        manifest["play"]["queue_full_blocks"] = sound.queue_full;
        manifest["play"]["suppressed_samples"] = window_requested ?
            machine.monitor.samples - sound.queued_frames - sound.dropped_frames : uint64_t{0};
        manifest["play"]["output_failures"] = sound.failures;
        if (!machine.monitor.error.empty()) manifest["play"]["audio_error"] = machine.monitor.error;
    }
    manifest["board_id"] = machine.board_id;
    manifest["lock_sha256"] = machine.lock_sha256;
    manifest["ticks_limit"] = static_cast<int64_t>(ticks);
    if (until_us) {
        manifest["requested_stop_us"] = until_us;
        manifest["ticks_completed"] = machine.steps_completed;
        if (machine.boundary_ns) manifest["stop_boundary_ns"] = machine.boundary_ns;
    }
    manifest["exit_code"] = exit_code;
    manifest["execution_scope"] = vr.validation_summary.at("full_board_runnable").as_bool(false)
                                      ? "full_board"
                                      : "locked_board_implemented_prefix";

    JsonValue img_hashes(JsonValue::Object{});
    for (const auto &[k, v] : machine.loaded_image_hashes) img_hashes[k] = v;
    manifest["guest_image_hashes"] = std::move(img_hashes);
    manifest["guest_image_segments"] = std::move(machine.loaded_segments);
    manifest["applied_overlays"] = std::move(machine.applied_overlays);
    if (!input_path.empty()) manifest["input_sha256"] = machine.input_sha256;
    if (video_fps) {
        if (!rgb_path.empty()) {
            manifest["video"]["rgb_width"] = int64_t(rgb_256 ? 256 : machine.screen_width());
            manifest["video"]["rgb_height"] = int64_t(rgb_256 ? 224 : machine.screen_height());
        }
        manifest["video"]["capture_fps"] = static_cast<int64_t>(video_fps);
        if (video_from_us) manifest["video"]["from_us"] = static_cast<int64_t>(video_from_us);
        manifest["video"]["captured_frames"] = static_cast<int64_t>(machine.captured_video_frames);
        manifest["video"]["dropped_frames"] = static_cast<int64_t>(machine.video_frames_due - machine.captured_video_frames);
        manifest["video"]["samples"] = std::move(machine.video_samples);
    }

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
    if (machine.play_bus) {
        manifest["input_accounting"]["controls_reads"] = static_cast<int64_t>(machine.key_reads);
        if (machine.player_ram) {
            manifest["video"]["player_io"] = vr.lock_doc.at("guest_abi").at("player_io");
            manifest["video"]["source_format"] = machine.pce_mixed ? "PCE_VDC_GENESIS_VDP" : "RGB332";
            manifest["video"]["width"] = int64_t(machine.screen_width());
            manifest["video"]["height"] = int64_t(machine.screen_height());
        }
        if (look_controls) manifest["input_accounting"]["look_controls"] = true;
        if (machine.motors_port) {
            manifest["input_accounting"]["motor_writes"] = static_cast<int64_t>(machine.motor_writes);
            manifest["input_accounting"]["motors"] = static_cast<int64_t>(machine.motors(machine.boundary_ns));
        }
        manifest["video"]["published_frames"] = static_cast<int64_t>(machine.play_frames);
        manifest["video"]["last_publish_ns"] = static_cast<int64_t>(machine.last_publish_ns);
    }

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
        if (ec->rsp || ec->jag) {
            auto &cop = manifest["devices"][ec->instance_id];
            cop["starts"] = ec->releases;
            cop["halted"] = !ec->released();
            cop["execution_cycles"] = ec->rsp ? ec->rsp->cycles : ec->jag->cycles;
            if (ec->jag) cop["halts"] = ec->jag->halts;
            if (ec->rsp) cop["status"] = uint64_t(ec->rsp->status());
        }
        if (ec->mips && ec->mips->gte_enabled) {
            const auto &gte = ec->mips->gte;
            auto &cop = manifest["devices"]["ps1.gte_cop2"];
            cop["commands"] = gte.commands;
            cop["cycles"] = gte.cycles;
            cop["reads"] = gte.reads;
            cop["writes"] = gte.writes;
            cop["rgb2"] = uint64_t(gte.rgb[2]);
            cop["flag"] = uint64_t(gte.flag);
        }
        if (ec->poll_wait_cycles) {
            m["poll_wait_cycles"] = int64_t(ec->poll_wait_cycles);
            m["repeated_polls"] = int64_t(ec->repeated_polls);
            m["poll_delay_cycles"] = int64_t(ec->repeated_polls * ec->poll_wait_cycles);
        }
        masters[ec->instance_id] = std::move(m);
    }
    manifest["masters"] = std::move(masters);

    // Bridge & device counters
    machine.cartridges.report(manifest["devices"]);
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
    if (machine.pce_vdc) {
        auto &v = manifest["devices"]["pce.vdc_huc6270"];
        v["writes"] = static_cast<int64_t>(machine.pce_video.vdc_writes);
        v["scroll_x"] = static_cast<int64_t>(machine.pce_video.regs[7]);
        v["scroll_y"] = static_cast<int64_t>(machine.pce_video.regs[8]);
    }
    if (machine.pce_vce)
        manifest["devices"]["pce.vce_huc6260"]["writes"] = static_cast<int64_t>(machine.pce_video.vce_writes);
    manifest["devices"]["genesis.vdp_315_5313"]["ctrl_writes"] = static_cast<int64_t>(machine.vdp.ctrl_writes);
    manifest["devices"]["genesis.vdp_315_5313"]["data_writes"] = static_cast<int64_t>(machine.vdp.data_writes);
    if (machine.aux_bus) {
        manifest["devices"]["board.display_compositor"]["frames"] = int64_t(machine.composite_frames);
        manifest["devices"]["board.bank_sel_m68k_xfer"]["writes"] = int64_t(machine.bank_selector_writes);
    }
    manifest["devices"]["bank_selector_writes"] = static_cast<int64_t>(machine.bank_selector_writes);
    if (machine.sh4_active) {
        manifest["devices"]["board.sh4_reset_ctrl"]["releases"] = static_cast<int64_t>(machine.sh4_reset_releases);
    }
    if (machine.sh4_active || machine.tmu0_reads) {
        manifest["devices"]["dreamcast.tmu0"]["reads"] = static_cast<int64_t>(machine.tmu0_reads);
    }
    if (machine.z80_active) {
        manifest["devices"]["board.bridge_m68k_to_z80"]["host_writes"] = static_cast<int64_t>(machine.mbox_m68k_to_z80.host_writes);
        manifest["devices"]["board.bridge_m68k_to_z80"]["dev_writes"] = static_cast<int64_t>(machine.mbox_m68k_to_z80.dev_writes);
    }
    if (machine.audio_clocks.count("snes.dsp_sdsp")) {
        manifest["devices"]["snes.dsp_sdsp"]["reg_writes"] = static_cast<int64_t>(machine.spc700.dsp.reg_writes);
        manifest["devices"]["snes.dsp_sdsp"]["kon_events"] = static_cast<int64_t>(machine.spc700.dsp.kon_events);
    }
    if (machine.audio_clocks.count("genesis.fm_ym2612")) {
        manifest["devices"]["genesis.fm_ym2612"]["reg_writes"] = static_cast<int64_t>(machine.ym2612.reg_writes);
        manifest["devices"]["genesis.fm_ym2612"]["key_on_events"] = static_cast<int64_t>(machine.ym2612.key_on_events);
    }
    if (machine.audio_clocks.count("genesis.psg_sn76489")) {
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
            if (machine.aux_bus) {
                manifest["devices"][id]["dev_reads"] = int64_t(mb.dev_reads);
                manifest["devices"][id]["host_reads"] = int64_t(mb.host_reads);
            }
        }
    }
    for (const auto &[id, dev] : machine.extra_psgs) if (dev.writes > 0) manifest["devices"][id]["writes"] = static_cast<int64_t>(dev.writes);
    for (const auto &[id, dev] : machine.gb_apus) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.pokeys) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.ay_psgs) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.wave_psgs) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.mikey_audios) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.o2_audios) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.extra_tias) if (dev.audio_writes > 0) manifest["devices"][id]["audio_writes"] = static_cast<int64_t>(dev.audio_writes);
    for (const auto &[id, dev] : machine.pwms) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.dsp_audios) if (dev.reg_writes > 0) manifest["devices"][id]["reg_writes"] = static_cast<int64_t>(dev.reg_writes);
    for (const auto &[id, dev] : machine.samplers) if (dev.reg_writes > 0) {
        auto &device = manifest["devices"][id];
        device["reg_writes"] = dev.reg_writes;
        device["key_ons"] = dev.key_ons;
        device["samples_read"] = dev.samples_read;
        device["peak_channels"] = uint64_t{dev.peak_channels};
        device["playing_channels"] = uint64_t{dev.playing()};
        device["clipped_samples"] = dev.clipped;
    }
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

    if (machine.ps1_gpu_present) {
        const auto &gpu = machine.ps1_gpu;
        auto &device = manifest["devices"]["ps1.gpu"];
        device["gp0_words"] = gpu.gp0_words;
        device["gp1_words"] = gpu.gp1_words;
        device["gp0_arm60"] = machine.gp0_arm60;
        device["gp0_st018"] = machine.gp0_st018;
        if (machine.mdec_present) {
            const auto &dma = machine.ps1_dma;
            device["gp0_r3000a"] = machine.gp0_r3000a;
            device["gp0_dma"] = dma.words[Ps1Dma::Gpu];
            manifest["devices"][mdec_id] = machine.mdec_report();
            auto &channels = manifest["devices"][ps1_dma_id];
            channels["reg_writes"] = dma.reg_writes;
            constexpr const char *names[] = {"mdec_in", "mdec_out", "gpu"};
            for (size_t i = 0; i < Ps1Dma::kChannels; ++i) {
                channels[names[i]]["transfers"] = dma.transfers[i];
                channels[names[i]]["words"] = dma.words[i];
            }
        }
        device["unpublished_gp0_words"] = gpu.gp0_words - machine.gp0_at_present;
        device["pending"] = gpu.pending();
        device["triangles"] = gpu.triangles;
        device["rectangles"] = gpu.rectangles;
        device["uploads"] = gpu.uploads;
        device["fills"] = gpu.fills;
        device["display_disabled"] = gpu.display_disabled;
        device["display_reads"] = gpu.display_reads;
        device["pixels_written"] = gpu.pixels_written;
        device["vram_reads"] = gpu.vram_reads;
        auto &bank = machine.banks.at("ps1.vram_1m");
        bank.read_count += gpu.vram_reads;
        bank.write_count += gpu.pixels_written;
        bank.max_offset_written = std::max<uint64_t>(bank.max_offset_written, gpu.high_water_written_offset);
        if (machine.pvr_present) manifest["devices"]["dreamcast.pvr2_clx2"] = machine.pvr_report();
        if (machine.has_saturn_background) manifest["devices"]["saturn.vdp2"] = machine.vdp2_report();
        if (machine.has_saturn_video) manifest["devices"]["saturn.vdp1"] = machine.vdp1_report();
        if (machine.has_32x_video) manifest["devices"]["sega32x.vdp_315_5781"] = machine.vdp32x_report();
        manifest["video"]["source"] = machine.pvr_present ? "dreamcast.pvr2_clx2" : "ps1.gpu";
        manifest["video"]["native_width"] = int(machine.screen_width());
        manifest["video"]["native_height"] = int(machine.screen_height());
    }

    if (!machine.raster_ports.empty()) machine.report_raster(manifest["devices"]);
    if (machine.media.present) {
        auto &drive = manifest["devices"][media_drive_id];
        drive["sectors"] = int64_t(machine.media.sectors());
        if (machine.media.sectors()) drive["sha256"] = machine.media.digest;
        drive["reads"] = int64_t(machine.media.reads);
        drive["sectors_read"] = int64_t(machine.media.sectors_read);
        drive["save_commits"] = int64_t(machine.media.commits);
        drive["failures"] = int64_t(machine.media.failures);
    }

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
    for (const auto &[bid, off, len] : inspections_requested) {
        auto bit = machine.banks.find(bid);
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
    if (coalesce_polls) {
        manifest["trace"]["mode"] = "coalesce_polls_v1";
        manifest["trace"]["coalesced"] = static_cast<int64_t>(machine.trace_coalesced);
        manifest["trace"]["observed"] = static_cast<int64_t>(
            machine.trace.size() + machine.trace_dropped + machine.trace_coalesced);
    }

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

    const auto ed = board_path_utf8(evidence_dir);
    // Write full evidence directory if requested.
    if (!evidence_dir.empty()) {

        // 1. Trace JSONL
        {
            std::ostringstream toss;
            for (const auto &ev : machine.trace) {
                JsonValue row;
                row["id"] = static_cast<int64_t>(ev.id);
                if (coalesce_polls) {
                    row["first_event"] = static_cast<int64_t>(ev.first_event);
                    if (ev.repetitions) {
                        row["repetitions"] = static_cast<int64_t>(ev.repetitions);
                        row["last_event"] = static_cast<int64_t>(ev.last_event);
                        row["last_time_ns"] = static_cast<int64_t>(ev.last_time_ns);
                    }
                }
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
            if (!write_text_file(board_path_text(ed / "trace.jsonl"), tstr, false, io_err))
                throw EvidenceWriteFailure{ed / "trace.jsonl"};
        }

        // 2. Video captures (SH-4 3D VRAM [optional] + Genesis VDP + TIA HUD + Board Compositor)
        bool has_sh4_vram = machine.sh4_active && machine.banks.count("dreamcast.vram_8m") &&
                            machine.banks["dreamcast.vram_8m"].write_count > 0;
        if (!machine.play_rgb.empty()) {
            std::string sha;
            write_ppm_file(ed / "frame.ppm", machine.screen_width(), machine.screen_height(), machine.play_rgb, sha);
            manifest["video"]["width"] = int64_t(machine.screen_width());
            manifest["video"]["height"] = int64_t(machine.screen_height());
            manifest["video"]["frame_ppm_sha256"] = sha;
        } else if (!machine.player_ram && (has_sh4_vram || machine.vdp.data_writes > 0 || machine.tia.scanlines_rendered > 0)) {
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
        }

    }
    // Use exactly the evidence mixer for in-memory audio comparisons.
    std::vector<int16_t> mix_pcm;
    if (!skip_audio && (!evidence_dir.empty() || snes_audio)) {
        // 3. Synchronized per-source lossless WAV stems & final deterministic mix
        const size_t n_tia = machine.tia.stem_pcm.size();
        const size_t n_dsp = machine.spc700.dsp.stem_pcm.size();
        const size_t n_ym = machine.ym2612.stem_pcm.size();
        const size_t n_psg = machine.psg.stem_pcm.size();
        const size_t n_nes = machine.nes_apu_active ? machine.nes_apu.samples().size() : 0;
        // Boards with a stereo source keep both sides, all others one.
        const unsigned channels = machine.audio_channels();
        struct ExtraStem { std::string id; const std::vector<int16_t> *left, *right; };
        std::vector<ExtraStem> extra_stems;
        for (const auto &[id, dev] : machine.extra_psgs) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.gb_apus) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.pokeys) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.pwms) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.ps1_spus) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.ay_psgs) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.wave_psgs) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.mikey_audios) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.o2_audios) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.dsp_audios) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.samplers) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_right});
        for (const auto &[id, dev] : machine.extra_tias) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.vrc6_audios) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.opll_audios) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        for (const auto &[id, dev] : machine.dpc_audios) if (!dev.stem_pcm.empty()) extra_stems.push_back({id, &dev.stem_pcm, &dev.stem_pcm});
        size_t n_mix = std::max({n_tia, n_dsp, n_ym, n_psg, n_nes});
        for (const auto &stem : extra_stems) n_mix = std::max(n_mix, stem.left->size());
        if (n_mix > 0) {
            std::vector<int16_t> tia_aligned(n_mix, 0);
            std::vector<int16_t> dsp_aligned(n_mix, 0);
            std::vector<int16_t> ym_aligned(n_mix, 0);
            std::vector<int16_t> psg_aligned(n_mix, 0);
            std::vector<int16_t> nes_aligned(n_mix, 0);
            std::vector<int64_t> mix_acc(n_mix * channels, 0);
            mix_pcm.resize(mix_acc.size());
            std::copy(machine.tia.stem_pcm.begin(), machine.tia.stem_pcm.end(), tia_aligned.begin());
            std::copy(machine.spc700.dsp.stem_pcm.begin(), machine.spc700.dsp.stem_pcm.end(), dsp_aligned.begin());
            std::copy(machine.ym2612.stem_pcm.begin(), machine.ym2612.stem_pcm.end(), ym_aligned.begin());
            std::copy(machine.psg.stem_pcm.begin(), machine.psg.stem_pcm.end(), psg_aligned.begin());
            if (machine.nes_apu_active && !machine.nes_apu_muted) {
                const auto &ns = machine.nes_apu.samples();
                for (size_t i = 0; i < ns.size() && i < n_mix; ++i) {
                    nes_aligned[i] = static_cast<int16_t>(ns[i] / 2);
                }
            }
            auto mix_in = [&](const std::string &id, const std::vector<int16_t> &left,
                              const std::vector<int16_t> &right, int divisor) {
                const auto gain = machine.trim(id);
                for (unsigned c = 0; c < channels; ++c) {
                    const auto &pcm = c ? right : left;
                    for (size_t i = 0; i < pcm.size(); ++i)
                        mix_acc[i * channels + c] += static_cast<int64_t>(pcm[i]) * gain / (256 * divisor);
                }
            };
            mix_in("atari2600.tia_audio", tia_aligned, tia_aligned, 1);
            mix_in("snes.dsp_sdsp", dsp_aligned, dsp_aligned, 1);
            mix_in("genesis.fm_ym2612", ym_aligned, ym_aligned, 1);
            mix_in("genesis.psg_sn76489", psg_aligned, psg_aligned, 1);
            mix_in("nes.apu_2a03", nes_aligned, nes_aligned, 1);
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
            bool truncated = false;
            auto put_stem = [&](const std::string &id, const AudioStats &stats,
                                size_t source_samples) {
                auto it = machine.audio_clocks.find(id);
                const RationalClock *clock = it == machine.audio_clocks.end() ? nullptr : it->second;
                const uint64_t due = clock ? static_cast<uint64_t>(
                    static_cast<__uint128_t>(clock->cycles) * kAudioSampleRate / clock->hz) : 0;
                const uint64_t missing = due > source_samples ? due - source_samples : 0;
                auto stem = put_stats(stats);
                stem["gain_q8"] = static_cast<int64_t>(machine.trim(id));
                if (clock) {
                    stem["clock_hz"] = static_cast<int64_t>(clock->hz);
                    stem["clock_cycles"] = static_cast<int64_t>(clock->cycles);
                    stem["clocked_by_68000"] = clock == &machine.m68k_clock || clock == &machine.direct_nes_clock;
                    if (clock == &machine.cpu_nes_clock) stem["clock_master_id"] = machine.cpu_nes_id;
                    else if (clock == &machine.cpu_6507_clock) stem["clock_master_id"] = machine.cpu_6507_id;
                    else if (clock == &machine.spc700_clock) stem["clock_master_id"] = machine.spc700_id;
                    else if (clock == &machine.z80_clock) stem["clock_master_id"] = machine.z80_id;
                    else if (clock == &machine.m68k_clock || clock == &machine.direct_nes_clock)
                        stem["clock_master_id"] = machine.m68k_id;
                    else for (const auto &[cpu_id, ec] : machine.extra_cpus) {
                        if (clock == &ec->clock) stem["clock_master_id"] = cpu_id;
                    }
                }
                stem["source_samples"] = static_cast<int64_t>(source_samples);
                stem["expected_samples"] = static_cast<int64_t>(due);
                stem["padded_samples"] = static_cast<int64_t>(n_mix - source_samples);
                stem["dropped_samples"] = static_cast<int64_t>(missing);
                stem["truncated"] = missing != 0;
                manifest["audio"]["stems"][id] = std::move(stem);
                truncated = truncated || missing != 0;
            };
            AudioStats st_tia, st_dsp, st_ym, st_psg, st_nes, st_mix;
            manifest["audio"]["sample_rate_hz"] = static_cast<int64_t>(kAudioSampleRate);
            if (machine.stereo) manifest["audio"]["channels"] = uint64_t{channels};
            if (stem_seconds) manifest["audio"]["stem_limit_samples"] = static_cast<int64_t>(kAudioSampleRate * stem_seconds);
            // Preserve legacy silent tracks on boards that install these
            // devices, without inventing TIA and S-DSP stems on small boards.
            const auto &instances = machine.lock_doc.at("instances").as_array();
            auto installed = [&](const char *id) {
                return std::any_of(instances.begin(), instances.end(), [&](const JsonValue &inst) {
                    return inst.at("instance_id").as_string() == id && !inst.at("disabled").as_bool();
                });
            };
            if (!evidence_dir.empty() && installed("atari2600.tia_audio")) {
                write_wav_file(ed / "stem_atari2600_tia_audio.wav", tia_aligned, kAudioSampleRate, st_tia);
                put_stem("atari2600.tia_audio", st_tia, n_tia);
            }
            if (!evidence_dir.empty() && installed("snes.dsp_sdsp")) {
                write_wav_file(ed / "stem_snes_dsp_sdsp.wav", dsp_aligned, kAudioSampleRate, st_dsp);
                put_stem("snes.dsp_sdsp", st_dsp, n_dsp);
            }
            if (!evidence_dir.empty() && machine.audio_clocks.count("genesis.fm_ym2612")) {
                write_wav_file(ed / "stem_genesis_fm_ym2612.wav", ym_aligned, kAudioSampleRate, st_ym);
                put_stem("genesis.fm_ym2612", st_ym, n_ym);
            }
            if (!evidence_dir.empty() && machine.audio_clocks.count("genesis.psg_sn76489")) {
                write_wav_file(ed / "stem_genesis_psg_sn76489.wav", psg_aligned, kAudioSampleRate, st_psg);
                put_stem("genesis.psg_sn76489", st_psg, n_psg);
            }
            if (!evidence_dir.empty() && machine.nes_apu_active) {
                write_wav_file(ed / "stem_nes_apu_2a03.wav", nes_aligned, kAudioSampleRate, st_nes);
                put_stem("nes.apu_2a03", st_nes, n_nes);
            }
            const int32_t extra_divisor = (extra_stems.size() > 8) ? 3 : 1;
            for (const auto &[id, left, right] : extra_stems) {
                mix_in(id, *left, *right, extra_divisor);
                if (evidence_dir.empty()) continue;
                const uint16_t sides = left == right ? 1 : 2;
                std::vector<int16_t> aligned(n_mix * sides, 0);
                for (size_t i = 0; i < left->size(); ++i) {
                    aligned[i * sides] = (*left)[i];
                    aligned[i * sides + sides - 1] = (*right)[i];
                }
                std::string fname = "stem_";
                for (char ch : id) fname.push_back((ch == '.' || ch == '-') ? '_' : ch);
                fname += ".wav";
                AudioStats st;
                write_wav_file(ed / fname, aligned, kAudioSampleRate, st, sides);
                put_stem(id, st, left->size());
                if (sides > 1) manifest["audio"]["stems"][id]["channels"] = uint64_t{sides};
            }
            // Keep deterministic headroom for ensembles. Gain depends only on
            // routed sources, so muting a part cannot boost the remaining ones.
            const int32_t master_divisor = extra_stems.size() >= 5 ? 2 : 1;
            int64_t peak_before_clamp = 0;
            int64_t overflows = 0;
            for (size_t i = 0; i < mix_acc.size(); ++i) {
                mix_acc[i] = mix_acc[i] * machine.master_gain_q8 / (256 * master_divisor);
                peak_before_clamp = std::max(peak_before_clamp, std::abs(mix_acc[i]));
                if (mix_acc[i] > 32767 || mix_acc[i] < -32768) ++overflows;
                mix_pcm[i] = static_cast<int16_t>(std::clamp<int64_t>(mix_acc[i], -32768, 32767));
            }
            if (!evidence_dir.empty()) {
                write_wav_file(ed / "mix.wav", mix_pcm, kAudioSampleRate, st_mix, static_cast<uint16_t>(channels));
                manifest["audio"]["mix"] = put_stats(st_mix);
                if (machine.aux_bus)
                    manifest["devices"]["board.audio_mixer"]["nonzero_samples"] = int64_t(st_mix.nonzero);
                manifest["audio"]["mix"]["peak_before_clamp"] = static_cast<int64_t>(peak_before_clamp);
                manifest["audio"]["mix"]["overrange_samples"] = overflows;
                manifest["audio"]["mix"]["extra_stem_divisor"] = static_cast<int64_t>(extra_divisor);
                manifest["audio"]["mix"]["master_divisor"] = static_cast<int64_t>(master_divisor);
                manifest["audio"]["mix"]["master_gain_q8"] = static_cast<int64_t>(machine.master_gain_q8);
                manifest["audio"]["truncated"] = truncated;
            }
        }
    }
    if (machine.snes_comparator) {
        auto &comp = *machine.snes_comparator;
        if (!comp.write_worst_diffs(err)) {
            print_error_json("output_error", err);
            return 2;
        }
        std::string audio_error;
        // Its reference is mono, and the S-DSP is on both sides of the mix.
        if (const auto channels = machine.audio_channels(); channels > 1) {
            for (size_t i = 0; i < mix_pcm.size(); i += channels) mix_pcm[i / channels] = mix_pcm[i];
            mix_pcm.resize(mix_pcm.size() / channels);
        }
        auto report = comp.build_report(snes_audio ? &mix_pcm : nullptr, nullptr, &audio_error);
        if (!audio_error.empty() || (!snes_ranges.empty() &&
            machine.captured_video_frames < comp.max_requested_port_frame()) || !machine.captured_video_frames) {
            report["status"] = "error";
            report["error"] = audio_error.empty() ? "requested port frames were not captured" : audio_error;
            if (!exit_code) manifest["exit_code"] = exit_code = 1;
        } else if (report.at("status").as_string() != "ok") {
            if (!exit_code) manifest["exit_code"] = exit_code = 1;
        }
        if (!snes_report.empty() && !write_text_file(snes_report, json_pretty(report), false, err)) {
            print_error_json("output_error", err);
            return 2;
        }
        if (!snes_summary_md.empty() && !write_text_file(snes_summary_md, SnesComparator::format_summary_md(report), false, err)) {
            print_error_json("output_error", err);
            return 2;
        }
        manifest["snes_comparison"] = std::move(report);
    }
    if (!evidence_dir.empty()) {
        // 4. Write run_manifest.json
        std::string io_err;
        if (!write_text_file(board_path_text(ed / "run_manifest.json"), json_pretty(manifest), false, io_err))
            throw EvidenceWriteFailure{ed / "run_manifest.json"};
    }

    if (battery.mounted() && (stop_status == "window_closed" || stop_status == "guest_time_limit") &&
        !battery.save(err)) {
        print_error_json("battery_save_error", err);
        return 2;
    }
    verify::output() << json_canonical(manifest) << "\n";
    return exit_code;
}

extern "C" int boothush_verify_suite_cli(int argc, const char *const *argv) {
    using namespace boothush::board;
    try {
        return verify::run(argc, argv);
    } catch (const std::invalid_argument &error) {
        print_error_json("invalid_suite", error.what());
    } catch (const std::exception &error) {
        print_error_json("suite_runtime_error", error.what());
    }
    return 2;
}

extern "C" int boothush_snes_inspect_cli(int argc, const char *const *argv) {
    try { return boothush::board::run_inspect_snes_cli(argc, argv); }
    catch (const std::exception &e) { boothush::board::print_error_json("snes_inspect_error", e.what()); return 2; }
}

extern "C" int boothush_snes_compare_cli(int argc, const char *const *argv) {
    try { return boothush::board::run_compare_snes_cli(argc, argv); }
    catch (const std::exception &e) { boothush::board::print_error_json("snes_compare_error", e.what()); return 2; }
}

extern "C" int boothush_custom_board_cli(int argc, const char *const *argv) {
    using namespace boothush::board;
    if (argc > 1 && std::string_view(argv[1]) == "--board-present") {
        try { return present_capture(argc, argv); }
        catch (const std::exception &error) {
            std::cerr << "board-present: " << error.what() << '\n';
            return 2;
        }
    }
    try {
        return run_custom_board(argc, argv);
    } catch (const EvidenceWriteFailure &failure) {
        print_error_json("output_error", "incomplete evidence: " + board_path_text(failure.path));
    } catch (const BoardAccessFaultException &) {
        print_error_json("image_load_error", "bus fault during processor reset");
    } catch (const std::exception &error) {
        print_error_json("board_runtime_error", error.what());
    }
    return 2;
}

#ifndef BOOTHUSH_BOARD_WINDOW_TEST
#include "board_api.inl"
#endif
