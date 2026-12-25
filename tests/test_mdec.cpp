// Standalone checks of the PlayStation's motion decoder, its DMA channels and
// the 24-bit picture. All pictures are made up. A second decoder, written word
// for word after the hardware description, gives the expected pixels.
#include "board_mdec.h"
#include "board_pvr2.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace boothush::board;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "MDEC check failed at line %d: %s\n", __LINE__, #x); return 1; } } while (0)

enum : uint32_t {
    Address = 0, Count = 4, Control = 8, Priority = 0x70, Interrupt = 0x74, // Channels lie 16 bytes apart.
    ToDevice = 0x01000201, FromDevice = 0x01000200,
    Reset = 0x80000000, BothRequests = 0x60000000,
    Gray4 = 0x20000000, Gray8 = 0x28000000, Color24 = 0x30000000, Color15 = 0x38000000,
    Signed = 1u << 26, Mask = 1u << 25,
};
constexpr unsigned end = 0xfe00, in = 0, out = 16, gpu = 32;
constexpr uint64_t second = 1000000000;

// The description's decoder, step by step.
struct Reference {
    std::vector<int> quant, scale;

    static int down(int a, int b) { return a >= 0 ? a / b : -((b - 1 - a) / b); }
    static int level(int n) { return (n & 1023) >= 512 ? (n & 1023) - 1024 : n & 1023; }
    static int limit(int v, int low, int high) { return v < low ? low : v > high ? high : v; }

    Reference() {
        // The usual transform is a cosine, with the first row at 1/sqrt(2).
        for (int z = 0; z < 8; ++z) {
            for (int x = 0; x < 8; ++x) {
                const double turn = std::cos((2*x + 1) * z * std::acos(-1.0) / 16);
                scale.push_back(limit(int(std::lround(32768 * (z ? turn : std::sqrt(0.5)))), -32768, 32767));
            }
        }
        for (int i = 0; i < 128; ++i) quant.push_back(i % 64 ? 8 + i % 64 / 2 : 2);
    }

    std::vector<int> block(const std::vector<uint16_t> &codes, size_t &at, int table) const {
        static constexpr int zigzag[64] = {
            0,1,5,6,14,15,27,28,2,4,7,13,16,26,29,42,3,8,12,17,25,30,41,43,9,11,18,24,31,40,44,53,
            10,19,23,32,39,45,52,54,20,22,33,38,46,51,55,60,21,34,37,47,50,56,59,61,35,36,48,49,57,58,62,63};
        std::vector<int> place(64), blk(64), half(64), result(64);
        for (int i = 0; i < 64; ++i) place[size_t(zigzag[i])] = i;
        while (codes.at(at) == end) ++at;
        int n = codes.at(at++), k = 0;
        const int step = n >> 10;
        int value = level(n) * quant[size_t(table)];
        while (k <= 63) {
            if (!step) value = level(n) * 2;
            blk[size_t(step ? place[size_t(k)] : k)] = limit(value, -0x400, 0x3ff);
            n = codes.at(at++);
            k += (n >> 10) + 1;
            if (k <= 63) value = down(level(n) * quant[size_t(table + k)] * step + 4, 8);
        }
        for (const auto &[from, to] : {std::pair{&blk, &half}, std::pair{&half, &result}}) {
            for (int x = 0; x < 8; ++x) {
                for (int y = 0; y < 8; ++y) {
                    int sum = 0;
                    for (int z = 0; z < 8; ++z) sum += (*from)[size_t(y + z*8)] * down(scale[size_t(x + z*8)], 8);
                    (*to)[size_t(x + y*8)] = down(sum + 0xfff, 0x2000);
                }
            }
        }
        return result;
    }

    // Red, green and blue of 256 pixels, or the brightness of 64.
    std::vector<int> square(const std::vector<uint16_t> &codes, size_t &at, bool color) const {
        std::vector<int> pixels;
        if (!color) {
            for (const int v : block(codes, at, 0)) pixels.push_back(limit((v & 511) >= 256 ? (v & 511) - 512 : v & 511, -128, 127));
            return pixels;
        }
        const auto cr = block(codes, at, 64), cb = block(codes, at, 64);
        std::vector<std::vector<int>> y;
        for (int i = 0; i < 4; ++i) y.push_back(block(codes, at, 0));
        for (int row = 0; row < 16; ++row) {
            for (int x = 0; x < 16; ++x) {
                const int r = cr[size_t(row/2*8 + x/2)], b = cb[size_t(row/2*8 + x/2)];
                const int light = y[size_t(row/8*2 + x/8)][size_t(row%8*8 + x%8)];
                for (const double tint : {1.402*r, -0.3437*b - 0.7143*r, 1.772*b})
                    pixels.push_back(limit(light + int(std::floor(tint + 0.5)), -128, 127));
            }
        }
        return pixels;
    }
};

struct Bench {
    Reference reference;
    MemoryBank ram, vram;
    Ps1Gpu video;
    Ps1Dma dma;
    uint64_t now = 0;

    Bench() {
        ram.data.resize(ps1_ram_bytes);
        vram.data.resize(Ps1Gpu::kVramBytes);
        video.reset(vram.data.data());
        video.wide_allowed = video.deep_allowed = true;
        dma.ram = &ram;
        dma.gpu = &video;
    }
    bool set(uint32_t offset, uint32_t value) { return dma.write(offset, value, now); }
    uint32_t get(uint32_t offset) {
        uint32_t value = 0;
        return dma.read(offset, value) ? value : 0xdeadbeef;
    }
    bool send(uint32_t value) { return dma.decoder_write(0, value, now); }
    bool control(uint32_t value) { return dma.decoder_write(4, value, now); }
    uint32_t status() {
        uint32_t value = 0;
        return dma.decoder_read(4, value) ? value : 0xdeadbeef;
    }
    // Everything that happens up to a moment.
    bool run(uint64_t until) {
        while (dma.due_ns <= until) {
            now = dma.due_ns;
            if (!dma.advance()) return false;
        }
        now = until;
        return true;
    }
    bool tables(bool color = true) {
        bool good = send(0x40000000u | color);
        for (size_t i = 0; i < (color ? 128 : 64); i += 4) {
            const auto *q = reference.quant.data() + i;
            good = good && send(uint32_t(q[0] | q[1] << 8 | q[2] << 16) | uint32_t(q[3]) << 24);
        }
        good = good && send(0x60000000u);
        for (size_t i = 0; i < 64; i += 2)
            good = good && send(uint32_t(reference.scale[i] & 0xffff) | uint32_t(reference.scale[i+1]) << 16);
        return good;
    }
    // Pads the codes to whole DMA blocks and stores them.
    uint32_t put(uint32_t at, std::vector<uint16_t> codes) {
        while (codes.size() % 64) codes.push_back(end);
        for (const uint16_t c : codes) {
            ram.data[at++] = uint8_t(c);
            ram.data[at++] = uint8_t(c >> 8);
        }
        return uint32_t(codes.size() / 2);
    }
    // Starts both channels. The output takes whole blocks of 32 words.
    bool decode(uint32_t command, const std::vector<uint16_t> &codes, uint32_t from, uint32_t to, unsigned words) {
        const uint32_t n = put(from, codes);
        return control(BothRequests) && set(Priority, 0x07654988) &&
               set(out + Address, to) && set(out + Count, words / 32 << 16 | 32) && set(out + Control, FromDevice) &&
               send(command | n) &&
               set(in + Address, from) && set(in + Count, n / 32 << 16 | 32) && set(in + Control, ToDevice);
    }
    uint32_t word(uint32_t at) const {
        return ram.data[at] | ram.data[at+1] << 8 | ram.data[at+2] << 16 | uint32_t(ram.data[at+3]) << 24;
    }
};

uint16_t code(int run, int level) { return uint16_t(run << 10 | (level & 1023)); }

// Blocks as different as a stream allows, with every kind of end.
void noise(std::vector<uint16_t> &codes, std::mt19937 &dice, int blocks) {
    const auto roll = [&dice](int n) { return int(dice() % unsigned(n)); };
    for (int b = 0; b < blocks; ++b) {
        for (int i = roll(3); i; --i) codes.push_back(end); // Padding before a block.
        const int step = roll(8) ? 1 + roll(62) : 0, reach = roll(4) ? 40 : 500, size = 1 + reach / 10;
        codes.push_back(code(step, roll(2*reach) - reach));
        for (int k = 0; roll(12);) {
            const int skip = roll(9);
            k += skip + 1;
            if (k > 63) break;
            codes.push_back(code(skip, roll(2*size) - size));
        }
        codes.push_back(roll(4) ? uint16_t(end) : code(63, roll(1024)));
    }
}

int main() {
    std::mt19937 dice(20261225);
    Bench b;
    // After a reset nothing waits, and the red difference is the next block.
    CHECK(b.control(Reset) && b.status() == 0x80040000);
    CHECK(b.control(BothRequests) && b.status() == 0x90040000);
    CHECK(b.control(0) && b.status() == 0x80040000);
    // Commands without a function leave their bits behind.
    CHECK(b.send(0x1e001234) && b.status() == 0x87841234);
    // A command counts its words down to minus one.
    CHECK(b.send(0x40000001) && b.status() == 0xa004001f);
    for (int i = 0; i < 32; ++i) CHECK(b.send(0x02020202));
    CHECK(b.status() == 0x8004ffff && b.dma.decoder.words_in == 34 && b.dma.decoder.commands == 2);

    // A picture needs its tables, and a reset takes them away.
    const auto refused = [](Bench &t, const char *part) { return t.dma.error.find(part) != std::string::npos; };
    CHECK(!b.send(Gray8 | 1) || !b.send(end << 16 | code(1, 8)));
    CHECK(refused(b, "needs its quantization"));
    {
        Bench t;
        CHECK(t.tables() && t.control(Reset) && t.send(Gray8 | 1) && !t.send(end << 16 | code(1, 8)));
        CHECK(refused(t, "needs its quantization"));
    }
    // Gray takes one table, color takes two.
    {
        Bench t;
        CHECK(t.tables(false) && t.send(Gray8 | 1) && t.send(end << 16 | code(1, 8)));
        Bench c;
        CHECK(c.tables(false) && c.send(Color24 | 1) && !c.send(end << 16 | code(1, 8)));
    }

    // Four gray squares of one brightness each, at the pace of the chip.
    {
        Bench t;
        std::vector<uint16_t> codes;
        for (const int dc : {0, 100, -100, 511}) {
            codes.push_back(code(1, dc));
            codes.push_back(end);
        }
        CHECK(t.tables() && t.decode(Gray8, codes, 0x10000, 0x20000, 64));
        CHECK(t.dma.due_ns == second / 54000 && (t.status() >> 24) == 0xa2);
        CHECK(t.run(second / 54000) && t.word(0x20000) == 0x80808080 && t.word(0x20040) == 0);
        CHECK(t.dma.due_ns == second * 2 / 54000 && t.get(out + Address) == 0x20040);
        CHECK(t.run(second) && t.dma.decoder.squares == 4 && t.dma.decoder.blocks == 4);
        // A quarter of a level for each step of the table: 100*2/8 is 25.
        CHECK(t.word(0x20040) == 0x99999999 && t.word(0x20080) == 0x67676767 && t.word(0x200c0) == 0xffffffff);
        CHECK(t.dma.due_ns == UINT64_MAX && t.get(out + Count) == (32 | 0 << 16) && t.get(out + Control) == 0x200);
        CHECK(t.get(in + Address) == 0x10080 && t.get(in + Count) == 32 && t.get(in + Control) == 0x201);
        CHECK(t.get(out + Address) == 0x20100 && t.dma.transfers[0] == 1 && t.dma.transfers[1] == 1);
        CHECK(t.dma.words[0] == 32 && t.dma.words[1] == 64 && (t.status() & 0xffff) == 0xffff);
    }

    // Random blocks in every format against the description's decoder.
    unsigned rounded = 0, compared = 0;
    for (const uint32_t format : {Gray8, Gray4, Color24, Color15}) {
        for (const uint32_t flags : {0u, uint32_t(Signed), uint32_t(Mask)}) {
            if (flags == Mask && format != Color15) continue;
            const bool color = format & 0x10000000;
            const unsigned squares = color ? 80 : 256;
            const unsigned words = squares * (format == Gray8 ? 16 : format == Gray4 ? 8 : format == Color24 ? 192 : 128);
            Bench t;
            std::vector<uint16_t> codes;
            noise(codes, dice, int(squares * (color ? 6 : 1)));
            CHECK(t.tables() && t.decode(format | flags, codes, 0x10000, 0x100000, words));
            CHECK(t.run(second) && t.dma.decoder.squares == squares && t.dma.words[1] == words);
            CHECK(!(t.get(in + Control) >> 24) && !(t.get(out + Control) >> 24));
            size_t at = 0;
            for (unsigned i = 0; i < squares; ++i) {
                const auto pixels = t.reference.square(codes, at, color);
                const uint32_t base = 0x100000 + i * words / squares * 4;
                for (unsigned p = 0; p < pixels.size(); ++p) {
                    const auto *ram = t.ram.data.data() + base;
                    const int wanted = (pixels[p] & 255) ^ (flags == Signed ? 0 : 128);
                    int found = 0, bits = 8;
                    if (format == Color15) {
                        const unsigned v = ram[p/3*2] | unsigned(ram[p/3*2 + 1]) << 8;
                        CHECK((v >> 15) == (flags == Mask));
                        found = int(v >> (5*(p % 3))) & 31;
                        bits = 5;
                    } else if (format == Gray4) {
                        found = ram[p/2] >> (4*(p % 2)) & 15;
                        bits = 4;
                    } else found = ram[p];
                    // The board rounds the factors of the colors to 1/65536.
                    const int off = std::abs(found - (wanted >> (8 - bits)));
                    CHECK(!off || (color && off == 1) || (color && flags == Signed && off == (1 << bits) - 1));
                    rounded += off != 0;
                    ++compared;
                }
            }
        }
    }
    std::printf("%u of %u values differ by one\n", rounded, compared);
    CHECK(compared == 372736 && rounded * 1000 < compared);

    // 300 squares of color last one picture of a film. Nothing adds up.
    {
        Bench t;
        std::vector<uint16_t> codes;
        for (int i = 0; i < 300*6; ++i) {
            codes.push_back(code(1, i % 6 < 2 ? 0 : i / 6 - 150));
            codes.push_back(end);
        }
        CHECK(t.tables() && t.decode(Color24, codes, 0x10000, 0x80000, 300*192));
        CHECK(t.run(second / 30 - 1) && t.dma.decoder.squares == 299);
        CHECK(t.run(second / 30) && t.dma.decoder.squares == 300 && t.dma.due_ns == UINT64_MAX);
        size_t at = 0;
        for (uint32_t i = 0; i < 300; ++i) {
            const int gray = 128 + t.reference.square(codes, at, true)[0];
            CHECK(std::abs(gray - 128 - (int(i) - 150) / 4) <= 1 && t.word(0x80000 + i * 768) == uint32_t(gray) * 0x01010101u);
        }
        CHECK(t.ram.activity.capacity == 0 && t.ram.max_offset_written == 0x80000 + 300*768);
    }

    // Without room for its pixels the chip waits, and goes on when it comes.
    {
        Bench t;
        std::vector<uint16_t> codes;
        for (int i = 0; i < 4*6; ++i) {
            codes.push_back(code(1, 0));
            codes.push_back(end);
        }
        CHECK(t.tables() && t.decode(Color24, codes, 0x10000, 0x80000, 2*192));
        CHECK(t.run(second) && t.dma.decoder.squares == 3 && t.dma.words[1] == 384 && t.dma.due_ns == UINT64_MAX);
        CHECK((t.status() >> 24) == 0x2c);
        CHECK(t.set(out + Address, 0x90000) && t.set(out + Count, 12 << 16 | 32) && t.set(out + Control, FromDevice));
        CHECK(t.dma.words[1] == 576 && t.dma.due_ns == second + second / 9000);
        CHECK(t.run(2 * second) && t.dma.decoder.squares == 4 && t.word(0x90000 + 383*4) == 0x80808080);
        CHECK(!(t.status() >> 29 & 1));
        // The same with input that comes in two parts, cut inside a block.
        t.put(0x10000, codes);
        CHECK(t.set(out + Address, 0x90000) && t.set(out + Count, 24 << 16 | 32) && t.set(out + Control, FromDevice));
        CHECK(t.send(Color24 | 24) && t.set(in + Address, 0x10000) && t.set(in + Count, 1 << 16 | 7) && t.set(in + Control, ToDevice));
        CHECK(t.run(3 * second) && t.dma.decoder.squares == 5 && (t.status() >> 16 & 7) == 5);
        CHECK(t.set(in + Count, 17 << 16 | 1) && t.set(in + Control, ToDevice) && t.run(4 * second) && t.dma.decoder.squares == 8);
    }

    // The channels' own rules.
    {
        Bench t;
        CHECK(t.get(Priority) == 0x07654321 && t.set(Interrupt, 0x00030000) && t.set(Priority, 0x07654988));
        std::vector<uint16_t> codes{code(1, 0), end};
        CHECK(t.tables() && t.decode(Gray8, codes, 0x10000, 0x20000, 32) && t.run(second));
        CHECK(t.get(in + Control) == 0x201 && t.get(Interrupt) == 0x01030000); // Half of the output is missing.
        CHECK(!t.set(out + Address, 0) && refused(t, "during its transfer"));
        CHECK(t.set(out + Control, 0) && t.set(Interrupt, 0x01030000) && t.get(Interrupt) == 0x00030000);
        CHECK(!t.set(Interrupt, 0x00800000) && refused(t, "interrupts"));
        CHECK(!t.set(out + Control, ToDevice) && refused(t, "one mode"));
        CHECK(t.set(in + Address, 0x1fffc0) && t.set(in + Count, 1 << 16 | 32));
        CHECK(!t.set(in + Control, ToDevice) && refused(t, "leaves the main memory"));
        CHECK(t.set(in + Count, 32) && !t.set(in + Control, ToDevice) && refused(t, "needs blocks"));
        CHECK(t.set(in + Count, 1 << 16 | 33) && !t.set(in + Control, ToDevice) && refused(t, "needs blocks"));
        CHECK(!t.set(0x30, 0) && refused(t, "no such") && t.get(0x30) == 0xdeadbeef && t.get(0x0c) == 0xdeadbeef);
        uint32_t value = 0;
        CHECK(!t.dma.decoder_read(0, value) && refused(t, "through DMA"));
    }
    // A channel that the control register leaves off waits for it.
    {
        Bench t;
        const uint32_t n = t.put(0x10000, {code(1, 0), end});
        CHECK(t.tables() && t.control(BothRequests) && t.send(Gray8 | n));
        CHECK(t.set(in + Address, 0x10000) && t.set(in + Count, 1 << 16 | n) && t.set(in + Control, ToDevice));
        CHECK(t.dma.due_ns == UINT64_MAX && t.get(in + Control) == ToDevice);
        CHECK(t.set(Priority, 8) && t.dma.due_ns == second / 54000 && t.dma.words[0] == 1);
        // The processor's own words wait beside a square in work, up to 32.
        for (int i = 0; i < 32; ++i) CHECK(t.send(0));
        CHECK((t.status() >> 30 & 1) && !t.send(0) && refused(t, "input is full"));
        // A reset forgets them, and what was in work.
        Bench r;
        CHECK(r.tables() && r.send(Gray8 | 1) && r.send(uint32_t(end) << 16 | code(1, 0)) && r.dma.due_ns != UINT64_MAX);
        CHECK(r.control(Reset) && r.dma.due_ns == UINT64_MAX && r.status() == 0x80040000);
    }
    // A stream that stops inside a square is broken.
    {
        Bench t;
        CHECK(t.tables() && t.send(Color24 | 1) && !t.send(uint32_t(end) << 16 | code(1, 0)) && refused(t, "ends inside"));
        Bench h;
        CHECK(h.tables() && h.send(Gray8 | 1) && !h.send(uint32_t(code(0, 1)) << 16 | code(1, 0)) && refused(h, "ends inside"));
    }

    // Only a board with the decoder has the 24-bit picture and the channel for it.
    {
        Bench t;
        t.video.deep_allowed = false;
        CHECK(!t.video.write(4, 0x08000011));
        t.video.error.clear();
        CHECK(!t.video.write(4, 0x04000002));
        t.video.error.clear();
        CHECK(t.video.write(4, 0x04000000) && t.video.write(4, 0x08000001) && t.video.status() == 0x14822000);
    }
    // A film picture: slices of 16 pixels go from memory to the display.
    {
        Bench t;
        auto &g = t.video;
        CHECK(g.status() == 0x14802000 && g.write(4, 0x08000011) && g.write(4, 0x05000000 | 100 << 10 | 700));
        CHECK(g.write(4, 0x03000000) && (g.status() & 0x00f60000) == 0x00220000);
        std::vector<uint8_t> picture(320*240*3);
        for (size_t i = 0; i < picture.size(); ++i) picture[i] = uint8_t(dice());
        CHECK(t.set(Priority, 0x800));
        const auto slice = [&](unsigned n) {
            for (unsigned y = 0; y < 240; ++y)
                std::copy_n(picture.begin() + (y*320 + n*16)*3, 48, t.ram.data.begin() + 0x40000 + y*48);
            const uint32_t x = (700 + n*24) & 1023;
            return g.write(0, 0xa0000000) && g.write(0, 100 << 16 | x) && g.write(0, 240 << 16 | 24) &&
                   t.set(gpu + Address, 0x40000) && t.set(gpu + Count, 180 << 16 | 16) && t.set(gpu + Control, ToDevice);
        };
        CHECK(!slice(0) && refused(t, "GP1(04h)"));
        CHECK(g.write(4, 0x01000000) && t.set(gpu + Control, 0) && g.write(4, 0x04000002) && (g.status() >> 29) == 2);
        // 17 clocks for 16 words.
        CHECK(slice(0) && t.dma.due_ns == (180*17 * second + 33868799) / 33868800);
        CHECK(t.run(t.dma.due_ns - 1) && !g.uploads && t.run(t.dma.due_ns) && g.uploads == 1);
        CHECK(t.get(gpu + Control) == 0x201 && t.get(gpu + Address) == 0x40000 + 180*64);
        for (unsigned n = 1; n < 20; ++n) CHECK(slice(n) && t.run(t.now + second / 1000));
        CHECK(g.uploads == 20 && !g.pending() && t.dma.words[2] == 20*2880);
        // Twice as large, with a soft step between two pixels. Nothing behind it shows.
        Pvr2Display display;
        std::vector<uint8_t> behind(8 << 20, 0xff), shown;
        CHECK(!display.present(behind, nullptr, g, shown));
        CHECK(display.write(0x5c, 1 << 20 | 479 << 10 | 319) && display.write(0x44, 5));
        CHECK(display.present(behind, nullptr, g, shown) && shown.size() == 640*480*3 && !display.pixels_read);
        const auto old = [&](int x, int y, int c) {
            return int(picture[size_t((Reference::limit(y, 0, 239)*320 + Reference::limit(x, 0, 319))*3 + c)]);
        };
        for (int y = 0; y < 480; ++y) {
            for (int x = 0; x < 640; ++x) {
                const int dx = x & 1 ? 1 : -1, dy = y & 1 ? 1 : -1;
                for (int c = 0; c < 3; ++c) {
                    const int mix = 9*old(x/2, y/2, c) + 3*old(x/2 + dx, y/2, c) + 3*old(x/2, y/2 + dy, c) + old(x/2 + dx, y/2 + dy, c);
                    CHECK(shown[size_t((y*640 + x)*3 + c)] == (mix + 8) / 16);
                }
            }
        }
        CHECK(g.display_reads == 480*240);
        // Turned off, the picture gives way to the others.
        CHECK(g.write(4, 0x03000001) && display.present(behind, nullptr, g, shown) && shown[0] == 255 && display.pixels_read == 640*480);
    }
    std::puts("Motion decoder, DMA and 24-bit picture pass");
    return 0;
}
