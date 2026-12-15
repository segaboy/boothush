#pragma once

#include <array>
#include <cstdint>

namespace boothush::board {

// Nintendo Game Boy Programming Manual, ch. 8, pp. 216-219. This cartridge
// connects 8 ROM banks and 4 SRAM banks. The board owns both arrays and must
// provide their full usable sizes for the lifetime of the controller.
class Mbc3 {
public:
    static constexpr uint32_t rom_bytes = 128u * 1024;
    static constexpr uint32_t ram_bytes = 32u * 1024;
    uint64_t rom_reads = 0, ram_reads = 0, ram_writes = 0;
    uint64_t rtc_reads = 0, rtc_writes = 0, latches = 0, control_writes = 0;
    uint64_t blocked_reads = 0, blocked_writes = 0, invalid_writes = 0;
    uint32_t last_ram_offset = 0;
    uint8_t rom_bank = 1, selector = 0;
    bool enabled = false;

    void reset(uint8_t *rom, uint8_t *ram) {
        *this = Mbc3{};
        rom_ = rom;
        ram_ = ram;
    }

    uint8_t read(uint16_t address, uint64_t now_ns) {
        if (address < 0x8000 && rom_) {
            ++rom_reads;
            // Register zero aliases bank one. Unconnected ROM address lines
            // above A16 are ignored on this specific 128 KiB cartridge.
            uint32_t bank = address < 0x4000 ? 0 : (rom_bank & 7u);
            return rom_[bank * 0x4000 + (address & 0x3fff)];
        }
        if (enabled && address >= 0xa000 && address < 0xc000) {
            if (selector < 4 && ram_) {
                ++ram_reads;
                last_ram_offset = ram_offset(address);
                return ram_[last_ram_offset];
            }
            if (is_rtc()) {
                advance(now_ns);
                ++rtc_reads;
                return snapshot_[selector - 8];
            }
        }
        ++blocked_reads;
        return 0xff;
    }

    void write(uint16_t address, uint8_t value, uint64_t now_ns) {
        if (address < 0x8000) {
            ++control_writes;
            switch (address >> 13) {
            case 0: enabled = (value & 0x0f) == 0x0a; break;
            case 1:
                rom_bank = value & 0x7f;
                if (!rom_bank) rom_bank = 1;
                break;
            case 2: selector = value; break;
            case 3:
                if (last_latch_ == 0 && value == 1 && enabled) {
                    advance(now_ns);
                    snapshot_ = clock_;
                    ++latches;
                }
                last_latch_ = value;
                break;
            }
            return;
        }
        if (enabled && address >= 0xa000 && address < 0xc000) {
            if (selector < 4 && ram_) {
                ++ram_writes;
                last_ram_offset = ram_offset(address);
                ram_[last_ram_offset] = value;
                return;
            }
            if (is_rtc()) {
                advance(now_ns);
                const unsigned i = selector - 8;
                // No defined counter result for out-of-range time writes.
                // Keep the old value and expose a diagnostic instead.
                if ((i < 2 && value >= 60) || (i == 2 && value >= 24)) {
                    ++invalid_writes;
                    return;
                }
                ++rtc_writes;
                if (i == 0) fraction_ns_ = 0;
                clock_[i] = i == 4 ? value & 0xc1 : value;
                return;
            }
        }
        ++blocked_writes;
    }

private:
    const uint8_t *rom_ = nullptr;
    uint8_t *ram_ = nullptr;
    std::array<uint8_t, 5> clock_{}, snapshot_{};
    uint8_t last_latch_ = 0;
    uint64_t last_ns_ = 0, fraction_ns_ = 0;

    bool is_rtc() const { return selector >= 8 && selector <= 12; }
    uint32_t ram_offset(uint16_t address) const {
        return selector * 0x2000u + (address & 0x1fffu);
    }

    // Deterministic zero epoch. An access advances the oscillator from the
    // previous guest timestamp, without reading the host clock or a save file.
    void advance(uint64_t now_ns) {
        if (now_ns <= last_ns_) return;
        const uint64_t elapsed = now_ns - last_ns_;
        last_ns_ = now_ns;
        if (clock_[4] & 0x40) return;
        constexpr uint64_t second_ns = 1000000000;
        fraction_ns_ += elapsed % second_ns;
        uint64_t seconds = elapsed / second_ns + fraction_ns_ / second_ns;
        fraction_ns_ %= second_ns;
        if (!seconds) return;
        seconds += clock_[0] + 60u * clock_[1] + 3600u * clock_[2];
        uint64_t days = clock_[3] + ((clock_[4] & 1u) << 8) + seconds / 86400;
        clock_[0] = static_cast<uint8_t>(seconds % 60);
        clock_[1] = static_cast<uint8_t>((seconds / 60) % 60);
        clock_[2] = static_cast<uint8_t>((seconds / 3600) % 24);
        clock_[3] = static_cast<uint8_t>(days);
        clock_[4] = static_cast<uint8_t>((clock_[4] & 0x80u) | (days >= 512 ? 0x80u : 0u)
                                        | ((days >> 8) & 1u));
    }
};

} // namespace boothush::board
