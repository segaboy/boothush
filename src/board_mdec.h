#pragma once

#include "board_memory.h"
#include "board_ps1_gpu.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

namespace boothush::board {

constexpr const char *mdec_id = "ps1.mdec", *ps1_dma_id = "ps1.dma";
constexpr const char *ps1_cpu_id = "ps1.cpu_r3000a", *ps1_ram_id = "ps1.main_ram_2m";
// Where the R3000A finds the decoder, the DMA controller and its own GPU port,
// as in the console. The ARM60's window to the same memory is the board's.
constexpr uint32_t mdec_base = 0x1f801820, mdec_bytes = 8;
constexpr uint32_t ps1_dma_base = 0x1f801080, ps1_dma_common = 0x70;
constexpr uint32_t ps1_gpu_port_base = 0x1f801810;
constexpr uint32_t ps1_ram_bytes = 2 << 20, ps1_ram_arm60_base = 0x1c000000;
constexpr uint32_t mdec_macroblocks_per_second = 9000;

// The PlayStation's motion decoder. Run lengths and levels go in, squares of
// 16x16 pixels in RGB or of 8x8 in gray come out. See docs/mdec.md.
class MotionDecoder {
public:
    static constexpr unsigned kFifoWords = 32, kMostWords = 192;

    std::string error;
    uint64_t commands = 0, words_in = 0, words_out = 0, blocks = 0, squares = 0;

    // One word of a command or of its parameters, from the processor or DMA.
    // Only the processor can find the input full.
    bool write(uint32_t value) {
        if (waiting_ == kFifoWords) return fail("The motion decoder's input is full");
        fifo_[waiting_++] = value;
        return true;
    }

    void control(uint32_t value) {
        if (value & 0x80000000u) {
            command_ = left_ = field_ = 0;
            waiting_ = block_ = size_ = at_ = 0;
            position_ = -1;
            held_ = ready_ = tables_ = 0;
            fetches = sends = false;
        }
        fetches = value & 0x40000000u;
        sends = value & 0x20000000u;
    }

    uint32_t status() const {
        const bool output = pending(), busy = left_ || ready_ || output || waiting_;
        return field_ | (block_ < 2 ? 4u + block_ : block_ - 2u) << 16 |
               ((command_ >> 25) & 15u) << 23 | (sends && output ? 1u << 27 : 0u) |
               (fetches && !waiting_ && !ready_ && !output ? 1u << 28 : 0u) | (busy ? 1u << 29 : 0u) |
               (waiting_ == kFifoWords ? 1u << 30 : 0u) | (output ? 0u : 1u << 31);
    }

    bool fetches = false; // Asks DMA channel 0 for input.
    bool sends = false;   // Offers output to DMA channel 1.

    // Read until a whole square waits for its decoding time. `next` gives one
    // word from DMA, or returns false. Returns the number of blocks, 0 if
    // there is nothing to do or the input is wrong.
    template<class Next>
    unsigned collect(Next next) {
        while (!ready_) {
            uint32_t word = 0;
            if (held_) {
                held_ = 0;
                if (!take(half_)) return 0;
                continue;
            }
            if (waiting_) {
                word = fifo_[0];
                std::copy(fifo_.begin() + 1, fifo_.begin() + waiting_, fifo_.begin());
                --waiting_;
            } else if (!next(word)) return 0;
            ++words_in;
            if (!left_) {
                begin(word);
                continue;
            }
            --left_;
            field_ = (left_ - 1) & 0xffff;
            if (command_ >> 29 != 1) {
                table(word);
                continue;
            }
            half_ = uint16_t(word >> 16);
            held_ = 1;
            if (!take(uint16_t(word))) return 0;
        }
        return ready_;
    }

    // The decoding time is over.
    void finish() {
        std::array<int, 64> y[4], cb, cr;
        if (ready_ == 1) {
            transform(coefficients_[0], y[0]);
            gray(y[0]);
        } else {
            transform(coefficients_[0], cr);
            transform(coefficients_[1], cb);
            for (unsigned i = 0; i < 4; ++i) transform(coefficients_[2+i], y[i]);
            color(y, cb, cr);
        }
        ready_ = 0;
        ++squares;
    }

    bool pending() const { return at_ < size_; }
    unsigned output(unsigned limit, const uint32_t *&words) {
        const unsigned n = (std::min)(limit, size_ - at_);
        words = pixels_.data() + at_;
        at_ += n;
        words_out += n;
        return n;
    }

private:
    std::array<uint32_t, kFifoWords> fifo_{};
    std::array<uint32_t, kMostWords> pixels_{};
    std::array<uint8_t, 128> quant_{};
    std::array<int, 64> scale_{};
    std::array<std::array<int, 64>, 6> coefficients_{};
    uint32_t command_ = 0, left_ = 0, field_ = 0;
    unsigned waiting_ = 0, block_ = 0, size_ = 0, at_ = 0;
    unsigned ready_ = 0, held_ = 0, tables_ = 0, quant_step_ = 0;
    uint16_t half_ = 0;
    int position_ = -1; // In the current block. Negative before its first halfword.

    bool fail(const char *reason) {
        error = reason;
        return false;
    }

    void begin(uint32_t word) {
        ++commands;
        command_ = word;
        switch (word >> 29) {
        case 1: left_ = word & 0xffff; break;
        case 2: left_ = word & 1 ? 32 : 16; break;
        case 3: left_ = 32; break;
        default: field_ = word & 0xffff; return; // No function.
        }
        field_ = (left_ - 1) & 0xffff;
    }

    // Commands 2 and 3 replace the quantization tables and the transform.
    void table(uint32_t word) {
        const bool scale = command_ >> 29 == 3;
        const unsigned at = (scale || (command_ & 1) ? 32 : 16) - left_ - 1;
        for (unsigned i = 0; i < 4; ++i) {
            if (!scale) quant_[4*at + i] = uint8_t(word >> (8*i));
            else if (i < 2) scale_[2*at + i] = int16_t(word >> (16*i)) >> 3;
        }
        if (!left_) tables_ |= scale ? 4 : command_ & 1 ? 3 : 1;
    }

    // One halfword of a picture. Six blocks make a square: red and blue
    // difference, then brightness from left to right and top to bottom.
    bool take(uint16_t n) {
        const bool colored = (command_ >> 28) & 1;
        const int level = int((n & 1023) ^ 512) - 512;
        if (position_ < 0) {
            if (n != 0xfe00) {
                if (tables_ != 7 && !(tables_ == 5 && !colored))
                    return fail("The motion decoder needs its quantization and transform tables first");
                coefficients_[block_].fill(0);
                quant_step_ = n >> 10;
                position_ = 0;
                store(level, quant_step_ ? level * quant_[colored && block_ < 2 ? 64 : 0] : 0);
            }
        } else {
            position_ += (n >> 10) + 1;
            if (position_ < 64) {
                const unsigned k = unsigned(position_) + (colored && block_ < 2 ? 64 : 0);
                store(level, (level * quant_[k] * int(quant_step_) + 4) >> 3);
            } else {
                position_ = -1;
                ++blocks;
                if (++block_ == (colored ? 6u : 1u)) {
                    ready_ = block_;
                    block_ = 0;
                }
            }
        }
        if (!left_ && !held_ && !ready_ && (block_ || position_ >= 0))
            return fail("A motion decoder command ends inside a square");
        return true;
    }

    // Step 0 leaves out the table and the diagonal order.
    void store(int level, int value) {
        static constexpr std::array<uint8_t, 64> diagonal{
            0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
            35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63};
        const auto k = size_t(position_);
        coefficients_[block_][quant_step_ ? diagonal[k] : k] =
            std::clamp(quant_step_ ? value : 2 * level, -1024, 1023);
    }

    // Two passes over the columns, each with the rows and columns exchanged.
    void transform(const std::array<int, 64> &in, std::array<int, 64> &out) const {
        std::array<int, 64> half{};
        const auto pass = [this](const std::array<int, 64> &src, std::array<int, 64> &dst) {
            for (unsigned y = 0; y < 8; ++y) {
                std::array<int, 8> sum;
                sum.fill(0x0fff);
                for (unsigned z = 0; z < 8; ++z) {
                    const int v = src[y + 8*z];
                    if (v) for (unsigned x = 0; x < 8; ++x) sum[x] += v * scale_[x + 8*z];
                }
                for (unsigned x = 0; x < 8; ++x) dst[x + 8*y] = sum[x] >> 13;
            }
        };
        pass(in, half);
        pass(half, out);
    }

    unsigned level(int v) const {
        return unsigned(std::clamp(v, -128, 127) ^ (command_ & (1u << 26) ? 0 : 128)) & 255;
    }

    void gray(const std::array<int, 64> &y) {
        const bool deep = (command_ >> 27) & 1;
        size_ = deep ? 16 : 8;
        at_ = 0;
        std::fill_n(pixels_.begin(), size_, 0);
        for (unsigned i = 0; i < 64; ++i) {
            const unsigned v = level(((y[i] & 511) ^ 256) - 256); // Nine bits leave the transform.
            if (deep) pixels_[i/4] |= v << (8*(i % 4));
            else pixels_[i/8] |= (v >> 4) << (4*(i % 8));
        }
    }

    void color(const std::array<int, 64> (&y)[4], const std::array<int, 64> &cb, const std::array<int, 64> &cr) {
        const bool deep = !((command_ >> 27) & 1);
        size_ = deep ? 192 : 128;
        at_ = 0;
        std::fill_n(pixels_.begin(), size_, 0);
        for (unsigned row = 0; row < 16; ++row) {
            for (unsigned x = 0; x < 16; ++x) {
                const int b = cb[8*(row/2) + x/2], r = cr[8*(row/2) + x/2];
                const int light = y[2*(row/8) + x/8][8*(row % 8) + x % 8];
                const unsigned rgb = level(light + ((91881*r + 32768) >> 16)) |
                                     level(light + ((-22525*b - 46812*r + 32768) >> 16)) << 8 |
                                     level(light + ((116130*b + 32768) >> 16)) << 16;
                const unsigned i = 16*row + x;
                if (deep) {
                    const unsigned bit = 24*i;
                    pixels_[bit/32] |= rgb << (bit % 32);
                    if (bit % 32 > 8) pixels_[bit/32 + 1] |= rgb >> (32 - bit % 32);
                } else {
                    const unsigned packed = ((rgb >> 3) & 31) | ((rgb >> 6) & 0x3e0) | ((rgb >> 9) & 0x7c00) |
                                            (command_ >> 25 & 1) << 15;
                    pixels_[i/2] |= packed << (16*(i % 2));
                }
            }
        }
    }
};

// Channels 0 to 2 of the PlayStation's DMA controller, in the only mode that
// these three devices use: blocks at the pace of the device, forward through
// memory. Channel 0 feeds the decoder, 1 empties it, 2 fills the GPU.
class Ps1Dma {
public:
    enum : unsigned { DecoderIn, DecoderOut, Gpu, kChannels };
    static constexpr uint64_t kClock = 33868800;

    MotionDecoder decoder;
    MemoryBank *ram = nullptr;
    Ps1Gpu *gpu = nullptr;
    // The next moment at which something changes on its own.
    uint64_t due_ns = UINT64_MAX;
    // Set when a register write moves due_ns, for the run loop's horizon.
    bool rearm = false;
    std::string error;
    std::array<uint64_t, kChannels> transfers{}, words{};
    uint64_t reg_writes = 0;

    // Has a square been decoded within the last quarter of a second?
    bool working(uint64_t now_ns) const { return last_ns_ != UINT64_MAX && now_ns < last_ns_ + 250000000; }

    bool read(uint32_t offset, uint32_t &value) const {
        if (offset == ps1_dma_common) value = priority_;
        else if (offset == ps1_dma_common + 4) value = interrupt_;
        else if (offset < 16*kChannels && offset % 16 < 12) {
            const auto &c = channels_[offset / 16];
            value = offset % 16 == 0 ? c.address : offset % 16 == 4 ? c.count : c.control;
        } else return false;
        return true;
    }

    bool write(uint32_t offset, uint32_t value, uint64_t now_ns) {
        ++reg_writes;
        if (offset == ps1_dma_common) {
            priority_ = value;
            return pump(now_ns);
        }
        if (offset == ps1_dma_common + 4) {
            // The flags of finished channels work. No processor of this
            // board takes interrupts, so nothing may ask for one.
            if (value & 0x00808000u) return fail("DMA interrupts do not reach this board's R3000A");
            interrupt_ = (value & 0x007f003fu) | (interrupt_ & ~value & 0x7f000000u);
            return true;
        }
        if (offset >= 16*kChannels || offset % 16 >= 12) return fail("There is no such DMA register");
        const unsigned n = offset / 16;
        auto &c = channels_[n];
        if (offset % 16 != 8) {
            if (c.control & kRunning) return fail("A DMA channel's registers cannot change during its transfer");
            (offset % 16 ? c.count : c.address) = offset % 16 ? value : value & 0xffffffu;
            return true;
        }
        if (!(value & kRunning)) {
            // Stopping keeps what has been transferred.
            c.control = value;
            c.left = 0;
            if (n == Gpu) gpu_ns_ = UINT64_MAX;
            schedule();
            return true;
        }
        if (value != (n == DecoderOut ? 0x01000200u : 0x01000201u))
            return fail("This DMA channel has one mode, by device request and forward");
        if (c.control & kRunning) return fail("The DMA channel is already running");
        const uint32_t block = c.count & 0xffff, blocks = c.count >> 16;
        c.at = c.address & ~3u;
        if (!block || !blocks || block > (n == Gpu ? 16u : 32u))
            return fail("A DMA transfer needs blocks, of 1 to 32 words for the decoder and 1 to 16 for the GPU");
        if (uint64_t{c.at} + uint64_t{block} * blocks * 4 > ram->data.size())
            return fail("The DMA transfer leaves the main memory");
        c.left = block * blocks;
        c.control = value;
        if (n == Gpu) {
            if (gpu->dma_direction != 2) return fail("The GPU takes DMA after GP1(04h) with 2");
            if (!enabled(n)) return fail("The GPU's channel is off in the DMA control register");
            // 17 clocks for 16 words, one of them for the memory's next page.
            const uint64_t clocks = (uint64_t{c.left} * 17 + 15) / 16;
            gpu_ns_ = now_ns + (clocks * 1000000000 + kClock - 1) / kClock;
            schedule();
            return true;
        }
        return pump(now_ns);
    }

    bool decoder_read(uint32_t offset, uint32_t &value) {
        if (offset != 4) return fail("Pictures leave the motion decoder through DMA channel 1");
        value = decoder.status();
        return true;
    }

    bool decoder_write(uint32_t offset, uint32_t value, uint64_t now_ns) {
        ++reg_writes;
        if (offset == 4) {
            decoder.control(value);
            if (value & 0x80000000u) decoder_ns_ = UINT64_MAX;
        } else if (!decoder.write(value)) return fail(decoder.error);
        return pump(now_ns);
    }

    // Everything that is due at due_ns.
    bool advance() {
        const uint64_t now = due_ns;
        if (gpu_ns_ == now) {
            auto &c = channels_[Gpu];
            gpu_ns_ = UINT64_MAX;
            const uint32_t n = c.left;
            mark_bank_read(*ram, c.at, 4*n);
            for (uint32_t i = 0; i < n; ++i)
                if (!gpu->write(0, load(c.at + 4*i))) return fail(gpu->error);
            move(Gpu, n);
        }
        if (decoder_ns_ == now) {
            decoder_ns_ = UINT64_MAX;
            decoder.finish();
        }
        return pump(now);
    }

private:
    static constexpr uint32_t kRunning = 1u << 24;
    struct Channel {
        uint32_t address = 0, count = 0, control = 0; // As the program sees them.
        uint32_t at = 0, left = 0;
    };
    std::array<Channel, kChannels> channels_{};
    uint32_t priority_ = 0x07654321, interrupt_ = 0;
    uint64_t decoder_ns_ = UINT64_MAX, gpu_ns_ = UINT64_MAX;
    // The decoder's own time: this many blocks since it last had to wait.
    uint64_t origin_ns_ = 0, since_ = 0, last_ns_ = UINT64_MAX;

    bool fail(const std::string &reason) {
        error = reason;
        return false;
    }

    bool enabled(unsigned n) const { return priority_ >> (4*n + 3) & 1; }
    bool running(unsigned n) const { return (channels_[n].control & kRunning) && enabled(n); }

    uint32_t load(uint32_t at) const {
        const auto *p = ram->data.data() + at;
        return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t{p[3]} << 24);
    }

    void move(unsigned n, uint32_t count) {
        auto &c = channels_[n];
        c.at += 4*count;
        c.left -= count;
        words[n] += count;
        c.address = c.at;
        const uint32_t block = c.count & 0xffff;
        c.count = block | ((c.left + block - 1) / block) << 16;
        if (c.left) return;
        ++transfers[n];
        c.control &= ~kRunning;
        if (interrupt_ >> (16 + n) & 1) interrupt_ |= 1u << (24 + n);
    }

    void schedule() {
        const uint64_t due = (std::min)(decoder_ns_, gpu_ns_);
        rearm |= due != due_ns;
        due_ns = due;
    }

    // Move everything that can move now, up to the next wait for the decoder.
    bool pump(uint64_t now) {
        for (;;) {
            if (decoder.pending()) {
                auto &c = channels_[DecoderOut];
                if (!decoder.sends || !running(DecoderOut)) break;
                const uint32_t *source = nullptr;
                const uint32_t n = decoder.output(c.left, source);
                for (uint32_t i = 0; i < n; ++i)
                    for (unsigned b = 0; b < 4; ++b) ram->data[c.at + 4*i + b] = uint8_t(source[i] >> (8*b));
                mark_bank_write(*ram, c.at, 4*n);
                move(DecoderOut, n);
                continue;
            }
            if (decoder_ns_ != UINT64_MAX) break;
            const auto &c = channels_[DecoderIn];
            uint32_t n = 0;
            const bool fed = decoder.fetches && running(DecoderIn);
            const unsigned blocks = decoder.collect([&](uint32_t &word) {
                if (!fed || n == c.left) return false;
                word = load(c.at + 4*n++);
                return true;
            });
            if (n) {
                mark_bank_read(*ram, c.at, 4*n);
                move(DecoderIn, n);
            }
            if (!decoder.error.empty()) return fail(decoder.error);
            if (!blocks) break;
            if (last_ns_ != now) {
                origin_ns_ = now;
                since_ = 0;
            }
            since_ += blocks;
            decoder_ns_ = last_ns_ = origin_ns_ + since_ * 1000000000 / (6 * mdec_macroblocks_per_second);
        }
        schedule();
        return true;
    }
};

} // namespace boothush::board
