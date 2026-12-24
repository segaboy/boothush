#pragma once

#include "board_memory.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <vector>

namespace boothush::board {

// Where the v21 board connects the chip, and where it connects its memory.
struct AicaPort {
    const char *cpu;
    uint32_t registers, memory;
};
constexpr std::array<AicaPort, 3> aica_ports{{
    {"dreamcast.aica_arm7", 0x00800000, 0},
    {"3do.cpu_arm60", 0x1b200000, 0x1b000000},
    {"dreamcast.cpu_sh4", 0x00700000, 0x00800000},
}};
constexpr const char *aica_id = "dreamcast.aica_dsp", *aica_memory_id = "dreamcast.audio_ram_2m";
constexpr uint32_t aica_memory_bytes = 2 << 20;

// The sample player of the Yamaha AICA. It has the chip's register layout,
// 64 channels, its sample formats, loops, pitch, envelopes, levels, pan, the
// channel monitor and the three timers. Everything is integer arithmetic, so
// a run gives the same samples on every host. The LFO, the filter, the noise
// source, the effect DSP and interrupts are not modelled. A guest that asks
// for one of them gets a bus fault instead of a wrong sound.
class AicaSampler {
public:
    static constexpr uint32_t channel_count = 64, channel_stride = 0x80;
    static constexpr uint32_t channel_bytes = channel_count * channel_stride;
    static constexpr uint32_t common_base = 0x2800, common_bytes = 0x800;

    MemoryBank *ram = nullptr;   // A power of two in size.
    const char *error = nullptr; // Why the last access was refused.
    bool muted = false;          // Silent, but the channels keep running.
    bool recording = true;       // Off while the host skips all sound.
    uint64_t reg_writes = 0, key_commands = 0, key_ons = 0, samples_read = 0, clipped = 0;
    unsigned peak_channels = 0;
    std::vector<int16_t> stem_pcm, stem_right; // The left and the right side.
    uint32_t stem_limit = 44100 * 15;

    unsigned playing() const { return static_cast<unsigned>(std::popcount(active_)); }

    bool read(uint32_t offset, uint8_t width, uint32_t &value) {
        const uint32_t word = offset & ~3u, lane = offset & 3;
        uint32_t full = 0;
        error = nullptr;
        if (word < channel_bytes) {
            const unsigned r = word % channel_stride / 4;
            if (r < Registers) full = channels_[word / channel_stride].reg[r];
        } else if (!read_common(word - common_base, lane + width > 1, full)) {
            return refuse("the AICA has no readable register there");
        }
        value = full >> (8 * lane) & (0xffffffffu >> (32 - 8 * width));
        return true;
    }

    // Each 16-bit register sits in the lower half of a 32-bit word.
    bool write(uint32_t offset, uint8_t width, uint32_t value) {
        const uint32_t word = offset & ~3u, lane = offset & 3;
        error = nullptr;
        ++reg_writes;
        if (lane > 1) return true;
        const uint32_t mask = width == 1 ? 0xffu << (8 * lane) : 0xffffu;
        const uint32_t bits = value << (8 * lane) & mask;
        if (word >= channel_bytes) return write_common(word - common_base, mask, bits);
        auto &c = channels_[word / channel_stride];
        const unsigned r = word % channel_stride / 4;
        if (r >= Registers) return !bits || refuse("AICA channels have no register there");
        const auto next = static_cast<uint16_t>((c.reg[r] & ~mask) | bits);
        if (!supported(r, next)) return false;
        c.reg[r] = r == Control ? static_cast<uint16_t>(next & ~KeyExecute) : next;
        update(c, r);
        return r != Control || !(next & KeyExecute) || key_channels();
    }

    // The sound clock is the ARM7 clock divided by 1,024.
    void tick(unsigned cycles, uint64_t clock_hz, uint64_t rate = 44100) {
        elapsed_ += uint64_t{cycles} * rate;
        while (elapsed_ >= clock_hz) {
            elapsed_ -= clock_hz;
            sample_period();
        }
    }

private:
    // Word numbers in the 128 bytes of a channel.
    enum Register : unsigned {
        Control, Start, LoopStart, LoopEnd, Decay, Release, Pitch, Lfo, Effect, Direct, Level,
        Filter, FilterLast = Filter + 4, Registers = 18,
    };
    enum : uint16_t {
        KeyExecute = 0x8000, KeyOn = 0x4000, Noise = 0x400, Loop = 0x200, // Control
        LoopLink = 0x4000,                                                // Release
        LevelOff = 0x40, FilterOff = 0x20,                                // Level
    };
    enum Format : uint8_t { Pcm16, Pcm8, Adpcm, AdpcmStream };
    enum Phase : uint8_t { Attacking, Decaying, Sustaining, Releasing };

    // Attenuation counts in 64 steps for each octave of amplitude, 6.02 dB.
    // The envelope covers 1,024 steps with 22 bits behind the point.
    static constexpr unsigned kEnvelopeBits = 22, kPositionBits = 18;
    static constexpr unsigned kSilent = 1024;
    static constexpr uint32_t kAttackStart = 640u << kEnvelopeBits;

    struct Channel {
        std::array<uint16_t, Registers> reg{};
        Phase phase = Releasing;
        bool passed_end = false;              // Until the monitor has read it.
        uint32_t base = 0;                    // Bytes in the sound memory.
        uint32_t at = 0, part = 0, step = 0;  // Sample, its fraction, the pitch.
        int32_t now = 0, next = 0;            // The samples around the position.
        int32_t signal = 0, quant = 0;        // The ADPCM decoder, and its
        int32_t loop_signal = 0, loop_quant = 0; // state at the loop start.
        uint32_t envelope = UINT32_MAX;
        uint32_t attack = 0, decay = 0, sustain = 0, release = 0;
        unsigned left = kSilent, right = kSilent;
    };
    struct Timer {
        uint8_t count = 0, prescale = 0, phase = 0;
    };

    std::array<Channel, channel_count> channels_{};
    std::array<Timer, 3> timers_{};
    uint64_t active_ = 0; // One bit for each channel that plays.
    uint64_t elapsed_ = 0;
    uint16_t pending_ = 0, monitor_ = 0, master_ = 0;

    bool refuse(const char *reason) {
        error = reason;
        return false;
    }

    static Format format(const Channel &c) { return static_cast<Format>(c.reg[Control] >> 7 & 3); }
    static int octave(const Channel &c) { return ((c.reg[Pitch] >> 11 & 15) ^ 8) - 8; }

    // The filter lets everything pass when it is off, or with neutral settings.
    static bool filter_open(const Channel &c) {
        return (c.reg[Level] & FilterOff) ||
               ((c.reg[Level] & 31) == 4 &&
                std::all_of(c.reg.begin() + Filter, c.reg.begin() + FilterLast + 1,
                            [](uint16_t v) { return (v & 0x1fff) == 0x1fff; }));
    }

    bool supported(unsigned r, uint16_t v) {
        if (r == Control && (v & Noise)) return refuse("the AICA noise source is not modelled");
        if (r == Lfo && (v & 0xe7)) return refuse("the AICA LFO is not modelled");
        if (r == Effect && (v & 0xf0)) return refuse("the AICA effect DSP is not modelled");
        if (r == Level && (v & LevelOff)) return refuse("the AICA level bypass is not modelled");
        return true;
    }

    void update(Channel &c, unsigned r) {
        switch (r) {
        case Control:
        case Start:
            c.base = (c.reg[Control] & 0x7fu) << 16 | c.reg[Start];
            break;
        case Pitch:
            c.step = (1024u | (c.reg[Pitch] & 1023)) << (kPositionBits - 10 + octave(c));
            set_rates(c); // High notes can have faster envelopes.
            break;
        case Decay:
        case Release:
            set_rates(c);
            break;
        case Direct:
        case Level:
            set_level(c);
            break;
        default:
            break;
        }
    }

    // Rates run from 0 to 63 and double in every four steps.
    static unsigned rate(const Channel &c, unsigned setting) {
        const int scale = c.reg[Release] >> 10 & 15;
        int value = static_cast<int>(2 * setting);
        if (scale != 15) value += 2 * (scale + octave(c)) + (c.reg[Pitch] >> 9 & 1);
        return static_cast<unsigned>(std::clamp(value, 0, 63));
    }

    // What the envelope moves in one sample. Rates 0 and 1 stand still, rate 2
    // takes the given time for all 1,024 steps.
    static uint32_t pace(unsigned rate, uint64_t milliseconds) {
        if (rate < 2) return 0;
        const uint64_t samples = milliseconds * 441 / 10;
        return static_cast<uint32_t>((uint64_t{4 + rate % 4} << (rate / 4) << 32) / (6 * samples));
    }

    static void set_rates(Channel &c) {
        c.attack = pace(rate(c, c.reg[Decay] & 31), 8100);
        c.decay = pace(rate(c, c.reg[Decay] >> 6 & 31), 118200);
        c.sustain = pace(rate(c, c.reg[Decay] >> 11 & 31), 118200);
        c.release = pace(rate(c, c.reg[Release] & 31), 118200);
    }

    // Send, pan and master volume have steps of 3 dB, and one end is silence.
    void set_level(Channel &c) const {
        const unsigned master = master_ & 15, send = c.reg[Direct] >> 8 & 15;
        const unsigned pan = master_ & 0x8000 ? 0 : c.reg[Direct] & 31; // 0x8000 is mono.
        const unsigned side = pan % 16 == 15 ? kSilent : 32 * (pan % 16);
        const unsigned level = !master || !send ? kSilent :
            4 * (c.reg[Level] >> 8) + 32 * (15 - send) + 32 * (15 - master);
        c.left = level + (pan < 16 ? side : 0);
        c.right = level + (pan < 16 ? 0 : side);
    }

    bool read_common(uint32_t offset, bool high_byte, uint32_t &value) {
        auto &c = channels_[monitor_ >> 8 & 63];
        const bool active = active_ >> (monitor_ >> 8 & 63) & 1;
        switch (offset) {
        case 0x00: value = master_; return true;
        case 0x0c: value = monitor_; return true;
        case 0x10:
            value = (c.passed_end ? 0x8000u : 0) | uint32_t{c.phase} << 13 |
                    (active ? c.envelope >> kEnvelopeBits : 0x1fffu);
            if (high_byte) c.passed_end = false;
            return true;
        case 0x14: value = c.at; return true;
        case 0x90:
        case 0x94:
        case 0x98: {
            const auto &t = timers_[(offset - 0x90) / 4];
            value = uint32_t{t.prescale} << 8 | t.count;
            return true;
        }
        case 0xa0: value = pending_; return true;
        case 0x9c:
        case 0xb4: value = 0; return true;
        default: return false;
        }
    }

    bool write_common(uint32_t offset, uint32_t mask, uint32_t bits) {
        switch (offset) {
        case 0x00:
            if (bits & 0x7ff0) return refuse("only volume and mono are modelled in the AICA's main register");
            master_ = static_cast<uint16_t>((master_ & ~mask) | bits);
            for (auto &c : channels_) set_level(c);
            return true;
        case 0x0c:
            if (bits & 0xc0ff) return refuse("the AICA monitors only channel envelopes and has no MIDI port here");
            monitor_ = static_cast<uint16_t>((monitor_ & ~mask) | bits);
            return true;
        case 0x90:
        case 0x94:
        case 0x98: {
            auto &t = timers_[(offset - 0x90) / 4];
            if (bits & 0xf800) return refuse("AICA timers have no such bits");
            if (mask & 0xff) t.count = static_cast<uint8_t>(bits);
            if (mask & 0xff00) t.prescale = static_cast<uint8_t>(bits >> 8);
            t.phase = 0;
            return true;
        }
        case 0x9c:
        case 0xb4: return !bits || refuse("AICA interrupts are not modelled, read 0x28a0 instead");
        case 0xa4: pending_ &= static_cast<uint16_t>(~bits); return true;
        default: return refuse("the AICA has no writable register there");
        }
    }

    // One write starts and stops all channels, so that they stay in step.
    bool key_channels() {
        ++key_commands;
        for (unsigned i = 0; i < channel_count; ++i) {
            auto &c = channels_[i];
            const uint64_t bit = uint64_t{1} << i;
            if (!(c.reg[Control] & KeyOn)) {
                c.phase = Releasing;
            } else if (!(active_ & bit) || c.phase == Releasing) {
                if (!filter_open(c)) return refuse("the AICA filter is not modelled, set bit 5 of 0x28");
                if (format(c) == Pcm16 && c.base % 2) return refuse("16-bit AICA samples need an even address");
                ++key_ons;
                active_ |= bit;
                if (!start(c)) active_ &= ~bit;
            }
        }
        peak_channels = std::max(peak_channels, playing());
        return true;
    }

    bool start(Channel &c) {
        if (!c.reg[LoopEnd]) return false;
        const bool at_once = rate(c, c.reg[Decay] & 31) >= 62;
        c.phase = at_once ? Decaying : Attacking;
        c.envelope = at_once ? 0 : kAttackStart;
        c.at = c.part = 0;
        c.signal = c.loop_signal = 0;
        c.quant = c.loop_quant = 0x7f;
        c.now = fetch(c, 0, false);
        c.next = c.now;
        look_ahead(c);
        return true;
    }

    int32_t fetch(Channel &c, uint32_t index, bool looped) {
        const Format f = format(c);
        const uint32_t bytes = f == Pcm16 ? 2 : 1;
        const uint32_t at = (c.base + (f == Pcm16 ? 2 * index : f == Pcm8 ? index : index / 2)) &
                            static_cast<uint32_t>(ram->data.size() - bytes);
        const uint8_t *p = &ram->data[at];
        mark_bank_read(*ram, at, bytes);
        ++samples_read;
        if (f == Pcm16) return static_cast<int16_t>(p[0] | p[1] << 8);
        if (f == Pcm8) return static_cast<int8_t>(*p) * 256;
        if (index == c.reg[LoopStart]) {
            if (!looped) {
                c.loop_signal = c.signal;
                c.loop_quant = c.quant;
            } else if (f == Adpcm) {
                c.signal = c.loop_signal;
                c.quant = c.loop_quant;
            }
        }
        // Yamaha's four bits: a sign and an odd number of eighths of the step.
        static constexpr std::array<int32_t, 8> growth{230, 230, 230, 230, 307, 409, 512, 614};
        const int32_t code = index % 2 ? *p >> 4 : *p & 15;
        const int32_t change = c.quant * (2 * (code & 7) + 1) / 8;
        c.signal = std::clamp(c.signal + (code & 8 ? -change : change), -32768, 32767);
        c.quant = std::clamp(c.quant * growth[code & 7] / 256, 0x7f, 0x6000);
        return c.signal;
    }

    // The last sample of a sound without a loop holds until the sound ends.
    void look_ahead(Channel &c) {
        const uint32_t next = c.at + 1;
        if (next < c.reg[LoopEnd]) c.next = fetch(c, next, false);
        else if ((c.reg[Control] & Loop) && c.reg[LoopStart] < c.reg[LoopEnd])
            c.next = fetch(c, c.reg[LoopStart], true);
    }

    // False at the end of a sound. The loop end itself is not played.
    bool advance(Channel &c) {
        c.part += c.step;
        for (; c.part >> kPositionBits; c.part -= 1u << kPositionBits) {
            if (++c.at >= c.reg[LoopEnd]) {
                c.passed_end = true;
                if (!(c.reg[Control] & Loop) || c.reg[LoopStart] >= c.reg[LoopEnd]) return false;
                c.at = c.reg[LoopStart];
            }
            if (c.at >= c.reg[LoopStart] && c.phase == Attacking && (c.reg[Release] & LoopLink))
                c.phase = Decaying;
            c.now = c.next;
            look_ahead(c);
        }
        return true;
    }

    // False once the envelope has faded the channel out.
    static bool shape(Channel &c) {
        if (c.phase == Attacking) {
            c.envelope -= std::min(c.envelope, c.attack);
            if (!c.envelope && !(c.reg[Release] & LoopLink)) c.phase = Decaying;
            return true;
        }
        const uint32_t step = c.phase == Decaying ? c.decay : c.phase == Sustaining ? c.sustain : c.release;
        if (step > UINT32_MAX - c.envelope) return false;
        c.envelope += step;
        if (c.phase == Decaying && c.envelope >> kEnvelopeBits >= 32u * (c.reg[Release] >> 5 & 31))
            c.phase = Sustaining;
        return true;
    }

    // Amplitude in 1/65536 for the 64 steps of an octave, with 16 spare bits
    // below, so that quiet channels lose nothing before the sum.
    static int64_t scale(int64_t sample, unsigned attenuation) {
        static constexpr std::array<int32_t, 64> gain{
            65536, 64830, 64132, 63441, 62757, 62081, 61413, 60751,
            60097, 59449, 58809, 58176, 57549, 56929, 56316, 55709,
            55109, 54515, 53928, 53347, 52773, 52204, 51642, 51085,
            50535, 49991, 49452, 48920, 48393, 47871, 47356, 46846,
            46341, 45842, 45348, 44859, 44376, 43898, 43425, 42958,
            42495, 42037, 41584, 41136, 40693, 40255, 39821, 39392,
            38968, 38548, 38133, 37722, 37316, 36914, 36516, 36123,
            35734, 35349, 34968, 34591, 34219, 33850, 33486, 33125,
        };
        return attenuation >= kSilent ? 0 : sample * gain[attenuation % 64] * (65536 >> attenuation / 64);
    }

    int16_t output(int64_t sum) {
        const int64_t value = sum / (int64_t{1} << 32);
        const int64_t inside = std::clamp<int64_t>(value, -32768, 32767);
        clipped += value != inside;
        return muted ? int16_t{0} : static_cast<int16_t>(inside);
    }

    void sample_period() {
        pending_ |= 0x400;
        for (unsigned i = 0; i < timers_.size(); ++i) {
            auto &t = timers_[i];
            if (++t.phase < 1u << t.prescale) continue;
            t.phase = 0;
            if (!++t.count) pending_ |= static_cast<uint16_t>(0x40u << i);
        }
        int64_t left = 0, right = 0;
        for (uint64_t rest = active_; rest; rest &= rest - 1) {
            auto &c = channels_[static_cast<size_t>(std::countr_zero(rest))];
            const unsigned fade = c.envelope >> kEnvelopeBits;
            const int64_t between = int64_t{c.next - c.now} * c.part;
            const int64_t sample = c.now + between / (int64_t{1} << kPositionBits);
            left += scale(sample, c.left + fade);
            right += scale(sample, c.right + fade);
            if (shape(c) && advance(c)) continue;
            // A sound that has ended does not start again with the next key command.
            active_ &= ~(rest & -rest);
            c.phase = Releasing;
            c.reg[Control] &= static_cast<uint16_t>(~KeyOn);
        }
        if (!recording || stem_pcm.size() >= stem_limit) return;
        stem_pcm.push_back(output(left));
        stem_right.push_back(output(right));
    }
};

} // namespace boothush::board
