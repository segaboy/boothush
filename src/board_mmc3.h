#pragma once

#include <array>
#include <cstdint>

namespace boothush::board {

// Nintendo TKROM with a Sharp-style MMC3. Hardware references:
// https://www.nesdev.org/wiki/TxROM, /wiki/MMC3, /wiki/Programming_MMC3,
// and /wiki/Submapper (004). The board supplies all four memory arrays.
// This byte bridge separates CPU space ($6000+) from PPU space ($0000-$2fff).
// Only guest PPU accesses drive A12. No synthesized scanline clock or CPU IRQ.
class Mmc3 {
public:
    static constexpr uint32_t prg_bytes = 256u * 1024;
    static constexpr uint32_t chr_bytes = 128u * 1024;
    static constexpr uint32_t ram_bytes = 8u * 1024;
    static constexpr uint32_t ciram_bytes = 2u * 1024;

    enum class Region { Invalid, Register, Prg, Chr, Ram, Ciram };
    struct Access {
        Region region;
        uint32_t offset;
        uint8_t value;
    };

    uint64_t control_writes = 0, bank_writes = 0;
    uint64_t blocked_reads = 0, blocked_writes = 0;
    uint64_t a12_clocks = 0, a12_rejected = 0;
    uint64_t irq_assertions = 0, irq_acks = 0;
    uint8_t irq_counter = 0;
    bool irq_pending = false;

    void reset(const uint8_t *prg, const uint8_t *chr, uint8_t *ram, uint8_t *ciram) {
        *this = Mmc3{};
        prg_ = prg;
        chr_ = chr;
        ram_ = ram;
        ciram_ = ciram;
    }

    Access read(uint16_t addr, uint64_t now_ns) {
        if (addr < 0x3000) {
            sample_a12(addr, now_ns);
            if (addr < 0x2000) {
                const auto off = chr_offset(addr);
                return {Region::Chr, off, chr_[off]};
            }
            const auto off = ciram_offset(addr);
            return {Region::Ciram, off, ciram_[off]};
        }
        // Board-only diagnostics. Hardware has no readable counter register.
        if (addr == 0x4000) return {Region::Register, addr, static_cast<uint8_t>(irq_pending)};
        if (addr == 0x4001) return {Region::Register, addr, irq_counter};
        if (addr < 0x6000) return {Region::Invalid, addr, 0};
        if (addr < 0x8000) {
            if (!(protect_ & 0x80)) {
                ++blocked_reads;
                return {Region::Register, addr, 0xff}; // deterministic open-bus substitute
            }
            const uint32_t off = addr & 0x1fff;
            return {Region::Ram, off, ram_[off]};
        }
        const auto off = prg_offset(addr);
        return {Region::Prg, off, prg_[off]};
    }

    Access write(uint16_t addr, uint8_t value, uint64_t now_ns) {
        if (addr < 0x3000) {
            sample_a12(addr, now_ns);
            if (addr < 0x2000) {
                ++blocked_writes; // ROM still sees the PPU address
                return {Region::Register, addr, value};
            }
            const auto off = ciram_offset(addr);
            ciram_[off] = value;
            return {Region::Ciram, off, value};
        }
        if (addr < 0x6000) return {Region::Invalid, addr, value};
        if (addr < 0x8000) {
            if ((protect_ & 0xc0) != 0x80) {
                ++blocked_writes;
                return {Region::Register, addr, value};
            }
            const uint32_t off = addr & 0x1fff;
            ram_[off] = value;
            return {Region::Ram, off, value};
        }

        ++control_writes;
        switch (addr & 0xe001) {
        case 0x8000: select_ = value; break;
        case 0x8001:
            ++bank_writes;
            banks_[select_ & 7] = value;
            break;
        case 0xa000: mirror_horizontal_ = (value & 1) != 0; break;
        case 0xa001: protect_ = value; break;
        case 0xc000: latch_ = value; break;
        case 0xc001: reload_ = true; break;
        case 0xe000:
            irq_enabled_ = false;
            if (irq_pending) ++irq_acks;
            irq_pending = false;
            break;
        case 0xe001: irq_enabled_ = true; break;
        }
        return {Region::Register, addr, value};
    }

private:
    const uint8_t *prg_ = nullptr, *chr_ = nullptr;
    uint8_t *ram_ = nullptr, *ciram_ = nullptr;
    // Choose reproducible zero values for unspecified power-on registers.
    std::array<uint8_t, 8> banks_{};
    uint8_t select_ = 0, protect_ = 0, latch_ = 0;
    bool mirror_horizontal_ = false, reload_ = false, irq_enabled_ = false;
    bool a12_high_ = false;
    uint64_t low_since_ = 0;

    uint32_t prg_offset(uint16_t addr) const {
        const unsigned slot = (addr >> 13) & 3;
        const unsigned last = prg_bytes / 8192 - 1;
        const unsigned movable = (select_ & 0x40) ? 2 : 0;
        const unsigned bank = slot == 3 ? last : slot == 1 ? banks_[7]
                            : slot == movable ? banks_[6] : last - 1;
        return (bank & last) * 8192 + (addr & 0x1fff);
    }

    uint32_t chr_offset(uint16_t addr) const {
        // Inversion swaps the 4 KiB halves. R0/R1 select pairs of 1 KiB pages.
        const unsigned slot = (addr >> 10) ^ ((select_ & 0x80) ? 4 : 0);
        const unsigned bank = slot < 4 ? ((banks_[slot / 2] & 0xfe) | (slot & 1))
                                        : banks_[slot - 2];
        return (bank & (chr_bytes / 1024 - 1)) * 1024 + (addr & 0x3ff);
    }

    uint32_t ciram_offset(uint16_t addr) const {
        // CIRAM A10 is PPU A10 for vertical mirroring and A11 for horizontal.
        const unsigned page = (addr >> (mirror_horizontal_ ? 11 : 10)) & 1;
        return page * 1024 + (addr & 0x3ff);
    }

    void sample_a12(uint16_t addr, uint64_t now_ns) {
        const bool high = (addr & 0x1000) != 0;
        if (high == a12_high_) return;
        a12_high_ = high;
        // Count M2 falls through the instruction timestamp. Use the board's
        // nominal 2A03 rate with a fixed phase and an initial low at reset.
        constexpr uint64_t hz = 1789773, second = 1000000000;
        const uint64_t falls = (now_ns / second) * hz + (now_ns % second) * hz / second;
        if (!high) {
            low_since_ = falls;
            return;
        }
        if (falls < low_since_ + 3) {
            ++a12_rejected;
            return;
        }
        ++a12_clocks;
        // Expose the last clocked counter while a reload is requested.
        if (reload_ || !irq_counter) irq_counter = latch_;
        else --irq_counter;
        reload_ = false;
        // Sharp-style IRQ also fires on reload of zero. A pending line stays
        // asserted until acknowledged, irrespective of later latch writes.
        if (!irq_counter && irq_enabled_ && !irq_pending) {
            ++irq_assertions;
            irq_pending = true;
        }
    }
};

} // namespace boothush::board
