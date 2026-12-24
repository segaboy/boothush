// Standalone checks of the AICA sample player with made-up waveforms. Expected
// levels and times come from the register descriptions in Sega's AICA manual.
#include "board_aica.h"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace boothush::board;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "AICA check failed at line %d: %s\n", __LINE__, #x); return 1; } } while (0)

enum : uint32_t {
    KeyExecute = 0x8000, KeyOn = 0x4000, Loop = 0x200, // Channel word 0x00
    Pcm16 = 0, Pcm8 = 0x80, Adpcm = 0x100, AdpcmStream = 0x180,
    Volume = 0x2800, Monitor = 0x280c, State = 0x2810, Position = 0x2814,
    TimerA = 0x2890, TimerB = 0x2894, Pending = 0x28a0, Clear = 0x28a4,
};

struct Bench {
    MemoryBank ram;
    AicaSampler chip;

    Bench() {
        ram.data.resize(2 << 20);
        chip.ram = &ram;
        set(Volume, 15);
    }
    bool set(uint32_t offset, uint32_t value, uint8_t width = 4) { return chip.write(offset, width, value); }
    uint32_t get(uint32_t offset, uint8_t width = 4) {
        uint32_t value = 0xdeadbeef;
        return chip.read(offset, width, value) ? value : 0xdeadbeef;
    }
    void words(uint32_t at, const std::vector<int> &samples) {
        for (const int s : samples) {
            ram.data[at++] = static_cast<uint8_t>(s);
            ram.data[at++] = static_cast<uint8_t>(s >> 8);
        }
    }
    // Full level on both sides, no fade in, no filter, 44,100 samples a second.
    void prepare(unsigned channel, uint32_t control, uint32_t at, uint32_t loop, uint32_t end) {
        const uint32_t c = channel * 0x80;
        set(c + 0x04, at & 0xffff);
        set(c + 0x08, loop);
        set(c + 0x0c, end);
        set(c + 0x10, 0x1f);        // Attack rate 31, no decay.
        set(c + 0x14, 0x3c00 | 31); // Release rate 31, no key scaling.
        set(c + 0x18, 0);
        set(c + 0x24, 0xf00);
        set(c + 0x28, 0x20);
        set(c, control | KeyOn | at >> 16);
    }
    void play(unsigned channel, uint32_t control, uint32_t at, uint32_t loop, uint32_t end) {
        prepare(channel, control, at, loop, end);
        set(channel * 0x80, control | KeyOn | KeyExecute | at >> 16);
    }
    // Takes 1,024 ARM7 cycles for each sample, and gives the left side.
    std::vector<int> run(unsigned samples) {
        chip.stem_pcm.clear();
        chip.stem_right.clear();
        for (unsigned i = 0; i < 2 * samples; ++i) chip.tick(512, 45158400);
        return {chip.stem_pcm.begin(), chip.stem_pcm.end()};
    }
    int right(unsigned i) const { return chip.stem_right[i]; }
};

static int formats() {
    Bench b;
    const std::vector<int> wave{-32768, 32767, 5, -1, 300, -20000};
    b.words(0x1fe00, wave);
    b.play(0, Pcm16, 0x1fe00, 0, 6);
    auto heard = b.run(7);
    for (unsigned i = 0; i < 6; ++i) CHECK(heard[i] == wave[i] && b.right(i) == wave[i]);
    CHECK(heard[6] == 0 && b.chip.playing() == 0 && b.chip.key_ons == 1);

    for (unsigned i = 0; i < 4; ++i) b.ram.data[0x101 + i] = static_cast<uint8_t>(0x7e + i);
    b.play(63, Pcm8, 0x101, 0, 4);
    heard = b.run(4);
    CHECK(heard[0] == 0x7e00 && heard[1] == 0x7f00 && heard[2] == -0x8000 && heard[3] == -0x7f00);

    // Four-bit samples, the first one in the low half of a byte.
    constexpr unsigned loop = 5, end = 37;
    std::vector<int> once, again;
    int signal = 0, step = 127, kept_signal = 0, kept_step = 0;
    const auto code = [](unsigned i) { return (i * 7 + i / 3) % 16; };
    const auto decode = [&](unsigned i) {
        const int n = static_cast<int>(code(i)), change = step * (2 * (n & 7) + 1) / 8;
        signal = std::min(32767, std::max(-32768, n & 8 ? signal - change : signal + change));
        const int grow[]{230, 230, 230, 230, 307, 409, 512, 614};
        step = std::min(24576, std::max(127, step * grow[n & 7] / 256));
        return signal;
    };
    for (unsigned i = 0; i < end; ++i) {
        if (i == loop) { kept_signal = signal; kept_step = step; }
        once.push_back(decode(i));
        auto &byte = b.ram.data[0x4000 + i / 2];
        byte = static_cast<uint8_t>(i % 2 ? (byte & 15) | code(i) << 4 : code(i));
    }
    const int last_signal = signal, last_step = step;
    signal = kept_signal, step = kept_step;
    for (unsigned i = loop; i < end; ++i) again.push_back(decode(i));
    b.play(1, Adpcm | Loop, 0x4000, loop, end);
    heard = b.run(end + 2 * (end - loop));
    for (unsigned i = 0; i < heard.size(); ++i)
        CHECK(heard[i] == (i < end ? once[i] : again[(i - end) % (end - loop)]));

    // The streamed kind goes on with the decoder as it is.
    b.set(0x80, KeyExecute);
    b.run(400);
    CHECK(b.chip.playing() == 0);
    b.play(1, AdpcmStream | Loop, 0x4000, loop, end);
    heard = b.run(end + end - loop);
    signal = last_signal, step = last_step;
    for (unsigned i = 0; i < heard.size(); ++i)
        CHECK(heard[i] == (i < end ? once[i] : decode(i - end + loop)));
    CHECK(once[loop] == again[0] && heard[end] != once[loop]);
    return 0;
}

static int positions() {
    Bench b;
    b.words(0, {0, 1000, 2000, 3000, 4000, 5000, 6000, 7000});
    // A loop from 2 to 5 plays 0 1 2 3 4, 2 3 4, 2 3 4, and the end is not heard.
    b.play(3, Loop, 0, 2, 5);
    b.set(Monitor, 3 << 8);
    auto heard = b.run(11);
    const int order[]{0, 1, 2, 3, 4, 2, 3, 4, 2, 3, 4};
    for (unsigned i = 0; i < 11; ++i) CHECK(heard[i] == order[i] * 1000);
    CHECK(b.get(Position) == 2);
    CHECK(b.get(State) == (0x8000 | 2 << 13)); // Passed the end, second decay, no fade.
    CHECK(b.get(State) == 2 << 13);            // Reading it has cleared the mark.
    b.run(3);
    CHECK(b.get(State, 1) == 0 && b.get(State + 1, 1) == 0xc0 && b.get(State + 1, 1) == 0x40);

    // Half and one and a half times the pitch, with values between samples.
    b.set(3 * 0x80, KeyExecute);
    b.run(400);
    CHECK((b.get(State) & 0x7fff) == 0x7fff); // Released and silent.
    b.prepare(4, 0, 0, 0, 7);
    b.set(4 * 0x80 + 0x18, 15 << 11);
    b.set(4 * 0x80, KeyOn | KeyExecute);
    heard = b.run(16);
    for (unsigned i = 0; i < 16; ++i) CHECK(heard[i] == (i < 12 ? static_cast<int>(i) * 500 : i < 14 ? 6000 : 0));
    b.prepare(4, 0, 0, 0, 7);
    b.set(4 * 0x80 + 0x18, 512);
    b.set(4 * 0x80, KeyOn | KeyExecute);
    heard = b.run(6);
    for (unsigned i = 0; i < 6; ++i) CHECK(heard[i] == (i < 5 ? static_cast<int>(i) * 1500 : 0));

    // The highest octave jumps over 128 samples at a time, and stays in the loop.
    b.prepare(5, Loop, 0, 1, 8);
    b.set(5 * 0x80 + 0x18, 7 << 11);
    b.set(5 * 0x80, Loop | KeyOn | KeyExecute);
    heard = b.run(4);
    for (unsigned i = 0; i < 4; ++i) CHECK(heard[i] == (i ? static_cast<int>(1 + (128 * i - 1) % 7) * 1000 : 0));
    return 0;
}

static int levels() {
    Bench b;
    b.words(0, {20000, 20000});
    b.play(0, Loop, 0, 0, 2);
    const auto near = [](int heard, double decibel) {
        return std::abs(heard - 20000 * std::pow(2.0, -decibel / 6.02)) < 2;
    };
    // Each step of the sends and of the master volume is 3 dB, and zero is off.
    for (unsigned send = 0; send < 16; ++send) {
        b.set(0x24, send << 8);
        CHECK(send ? near(b.run(1)[0], 3.01 * (15 - send)) : b.run(1)[0] == 0);
    }
    b.set(0x24, 0xf00);
    for (unsigned volume = 0; volume < 16; ++volume) {
        b.set(Volume, volume);
        CHECK(volume ? near(b.run(1)[0], 3.01 * (15 - volume)) : b.run(1)[0] == 0);
    }
    // The upper byte of 0x28 has steps of 3/8 dB. Bytes can be written alone.
    for (unsigned level = 0; level < 256; level += 15) {
        b.set(0x29, level, 1);
        CHECK(near(b.run(1)[0], 0.37625 * level) && b.get(0x28) == (level << 8 | 0x20));
    }
    b.set(0x28, 0x20);
    // Pan 1 to 15 takes from the left side, 17 to 31 from the right side.
    for (unsigned pan = 0; pan < 32; ++pan) {
        b.set(0x24, 0xf00 | pan);
        const int left = b.run(1)[0], right = b.right(0);
        const int quiet = pan < 16 ? left : right, loud = pan < 16 ? right : left;
        CHECK(loud == 20000 && (pan % 16 == 15 ? quiet == 0 : near(quiet, 3.01 * (pan % 16))));
    }
    b.set(Volume, 0x800f); // Mono switches pan off.
    CHECK(b.run(1)[0] == 20000 && b.right(0) == 20000);

    // Channels add up, and the output stops at 16 bits.
    b.set(0x24, 0xf00);
    b.play(1, Loop, 0, 0, 2);
    CHECK(b.run(1)[0] == 32767 && b.chip.clipped == 2);
    b.chip.muted = true;
    CHECK(b.run(1)[0] == 0 && b.chip.playing() == 2 && b.chip.peak_channels == 2);
    b.chip.muted = false;
    b.chip.recording = false;
    CHECK(b.run(9).empty() && b.chip.playing() == 2);
    return 0;
}

static int envelopes() {
    Bench b;
    b.words(0, {30000, 30000});
    b.set(Monitor, 0);
    const auto phase = [](uint32_t state) { return state >> 13 & 3; };
    const auto until = [&](auto done) {
        for (unsigned samples = 0; samples < 200000; ++samples) {
            if (done(b.get(State))) return samples * 1000.0 / 44100;
            b.run(1);
        }
        return -1.0;
    };
    const auto near = [](double ms, double expected) { return std::abs(ms - expected) < expected * 0.02 + 0.05; };
    // Attack rate 20 is an effective rate of 40 and needs 11.9 ms for 96 dB. It starts at -60 dB.
    b.prepare(0, Loop, 0, 0, 2);
    b.set(0x10, 9 << 11 | 14 << 6 | 20);  // Second decay 9, first decay 14, attack 20.
    b.set(0x14, 15 << 10 | 4 << 5 | 16);  // Down to -12 dB with the first decay, release 16.
    b.set(0, Loop | KeyOn | KeyExecute);
    CHECK(b.get(State) == 640);
    CHECK(near(until([&](uint32_t s) { return phase(s) == 1; }), 8100.0 / 1024 * 6 / 4 * 640 / 1024));
    CHECK(b.run(1)[0] > 29900);
    CHECK(near(until([&](uint32_t s) { return phase(s) == 2; }), 118200.0 / 128 * 6 / 4 / 8));
    CHECK(std::abs(b.run(1)[0] - 7500) < 40);
    CHECK(near(until([](uint32_t s) { return (s & 0x1fff) >= 256; }), 118200.0 / 16 * 6 / 6 / 8));
    b.set(0, Loop | KeyExecute);
    CHECK(phase(b.get(State)) == 3 && b.chip.playing() == 1);
    CHECK(near(until([](uint32_t s) { return (s & 0x1fff) == 0x1fff; }), 118200.0 / 256 * 6 / 4 * 3 / 4));
    CHECK(b.chip.playing() == 0 && b.run(1)[0] == 0);

    // With key scaling the same settings run twice as fast two octaves up.
    b.set(0x14, 0 << 10 | 31 << 5 | 16);
    b.set(0x18, 2 << 11);
    b.set(0, Loop | KeyOn | KeyExecute);
    CHECK(near(until([&](uint32_t s) { return phase(s) == 1; }), 8100.0 / 2048 * 6 / 4 * 640 / 1024));
    // Rates 0 and 1 hold their level.
    b.set(0x10, 31);
    b.set(0x14, 15 << 10 | 31 << 5);
    const auto level = b.get(State) & 0x1fff;
    b.run(5000);
    CHECK((b.get(State) & 0x1fff) == level && b.chip.playing() == 1);

    // The loop link ends the attack where the loop starts.
    Bench c;
    c.words(0, std::vector<int>(64, 100));
    c.prepare(0, Loop, 0, 40, 64);
    c.set(0x10, 0);
    c.set(0x14, 0x4000 | 15 << 10);
    c.set(0, Loop | KeyOn | KeyExecute);
    c.run(39);
    CHECK(phase(c.get(State)) == 0);
    c.run(1);
    CHECK(phase(c.get(State)) == 1);
    return 0;
}

static int keys() {
    Bench b;
    b.words(0, {1000, 1000, 1000, 1000});
    b.words(64, {30, 30, 30, 30});
    // The key bits wait for one execute bit, on any channel.
    b.prepare(7, Loop, 0, 0, 4);
    b.prepare(60, 0, 64, 0, 4);
    CHECK(b.run(3)[2] == 0 && b.chip.playing() == 0);
    b.set(20 * 0x80, KeyExecute);
    CHECK(b.get(20 * 0x80) == 0 && b.chip.playing() == 2);
    auto heard = b.run(5);
    CHECK(heard[0] == 1030 && heard[3] == 1030 && heard[4] == 1000);
    // The sound that has ended stays off, and the loop is not disturbed.
    CHECK(!(b.get(60 * 0x80) & KeyOn) && (b.get(7 * 0x80) & KeyOn));
    b.set(20 * 0x80, KeyExecute);
    CHECK(b.chip.playing() == 1 && b.chip.key_ons == 2);
    // A channel in its release starts again from the beginning.
    b.words(0, {1000, 2000, 3000, 4000});
    b.set(7 * 0x80 + 0x14, 15 << 10 | 10);
    b.set(7 * 0x80, Loop | KeyExecute);
    b.run(2);
    b.set(7 * 0x80, Loop | KeyOn | KeyExecute);
    CHECK(b.run(1)[0] == 1000 && b.chip.key_ons == 3 && b.chip.playing() == 1);
    // Nothing plays without a length.
    b.play(8, 0, 0, 0, 0);
    CHECK(b.chip.playing() == 1);
    return 0;
}

static int timers() {
    Bench b;
    b.set(TimerA, 256 - 100);
    b.set(TimerB, 2 << 8 | (256 - 30)); // One count in four samples.
    b.set(Clear, 0x7ff);
    CHECK(b.get(Pending) == 0);
    b.run(99);
    CHECK((b.get(Pending) & 0x1c0) == 0 && b.get(TimerA) == 255 && b.get(TimerB) == (2 << 8 | (226 + 24)));
    b.run(1);
    CHECK((b.get(Pending) & 0x1c0) == 0x40 && b.get(TimerA) == 0);
    b.run(20);
    CHECK((b.get(Pending) & 0x1c0) == 0xc0);
    b.set(Clear, 0x40);
    CHECK((b.get(Pending) & 0x1c0) == 0x80);
    // The count goes on, so that a program can use it as its clock.
    b.run(235);
    CHECK(b.get(TimerA) == 255 && (b.get(Pending) & 0x40) == 0);
    b.run(1);
    CHECK(b.get(TimerA) == 0 && (b.get(Pending) & 0x40));
    return 0;
}

static int refusals() {
    Bench b;
    const auto refused = [&](uint32_t offset, uint32_t value) {
        const bool result = !b.set(offset, value) && b.chip.error;
        return result && b.set(0x04, 0) && !b.chip.error;
    };
    CHECK(refused(0x00, 0x400));   // Noise
    CHECK(refused(0x1c, 0x1f07));  // LFO depth on level
    CHECK(refused(0x1c, 0x1fe0));  // LFO depth on pitch
    CHECK(refused(0x20, 0x00f0));  // Effect send
    CHECK(refused(0x28, 0x0060));  // Level bypass
    CHECK(refused(0x48, 1));       // No such register
    CHECK(refused(0x2800, 0x010f) && refused(0x280c, 0x4000) && refused(0x289c, 0x40) && refused(0x28b4, 1));
    CHECK(refused(0x2890, 0x800) && refused(0x2880, 1) && refused(0x2ffc, 0));
    CHECK(b.set(0x1c, 0x1f18) && b.set(0x20, 0x0f) && b.set(0x48, 0) && b.set(0x289c, 0));
    CHECK(b.get(0x48) == 0 && b.get(0x2880) == 0xdeadbeef);
    // The filter must be off, or neutral.
    b.prepare(0, 0, 0, 0, 4);
    b.set(0x28, 4);
    CHECK(refused(0x00, KeyOn | KeyExecute));
    for (uint32_t r = 0x2c; r <= 0x3c; r += 4) b.set(r, 0x1fff);
    CHECK(b.set(0x00, KeyOn | KeyExecute));
    // 16-bit samples need an even address. The upper half of a word is ignored.
    b.prepare(1, 0, 1, 0, 4);
    CHECK(refused(0x80, KeyOn | KeyExecute));
    CHECK(b.set(0x86, 0xffff, 2) && b.set(0x84, 0xffff0002) && b.get(0x84) == 2 && b.get(0x86, 2) == 0);
    CHECK(b.set(0x80, KeyOn | KeyExecute));
    return 0;
}

int main() {
    return formats() || positions() || levels() || envelopes() || keys() || timers() || refusals();
}
