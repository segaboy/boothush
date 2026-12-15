#pragma once

#include <array>
#include <cstdint>

namespace boothush::board {

// DMG-A40-01 style MBC7. The board owns the ROM, LC56-compatible storage and
// synthetic X/Y input for the lifetime of this device. See docs/idea0002-mbc7.md
// for sources, pin protocol, timing limits and byte order.
class Mbc7 {
public:
    static constexpr uint32_t rom_bytes = 1024u * 1024;
    static constexpr uint32_t eeprom_bytes = 256;
    static constexpr uint32_t tilt_bytes = 4;
    uint64_t rom_reads = 0, control_writes = 0, blocked_reads = 0, blocked_writes = 0;
    uint64_t latches = 0, tilt_reads = 0, pin_reads = 0, pin_writes = 0;
    uint64_t eeprom_reads = 0, eeprom_writes = 0, protected_writes = 0, aborted = 0;
    uint32_t last_eeprom_offset = 0, last_eeprom_length = 0;
    uint8_t rom_bank = 1;

    void reset(const uint8_t *rom, uint8_t *eeprom, const uint8_t *tilt) {
        *this = Mbc7{};
        rom_ = rom;
        eeprom_ = eeprom;
        tilt_ = tilt;
    }

    uint8_t read(uint16_t address) {
        if (address < 0x8000) {
            ++rom_reads;
            const unsigned bank = address < 0x4000 ? 0 : rom_bank;
            return rom_[bank * 0x4000 + (address & 0x3fff)];
        }
        if (accessible(address)) {
            const unsigned reg = (address >> 4) & 15;
            if (reg >= 2 && reg <= 5) {
                ++tilt_reads;
                return sample_[reg - 2];
            }
            if (reg == 6) return 0;
            if (reg == 8) {
                ++pin_reads;
                return pins_ | data_out_;
            }
        }
        ++blocked_reads;
        return 0xff;
    }

    void write(uint16_t address, uint8_t value) {
        last_eeprom_length = 0;
        if (address < 0x6000) {
            ++control_writes;
            if (address < 0x2000) gate1_ = value == 0x0a;
            else if (address < 0x4000) rom_bank = value & 0x3f;
            else gate2_ = value == 0x40;
            // Disabling access cannot accidentally program the EEPROM.
            if ((!gate1_ || !gate2_) && (pins_ & cs)) {
                if (phase_ != Phase::Start && phase_ != Phase::Read) ++aborted;
                deselect();
            }
            return;
        }
        if (accessible(address)) {
            const unsigned reg = (address >> 4) & 15;
            if (reg == 0 && value == 0x55) {
                sample_ = {0, 0x80, 0, 0x80};
                armed_ = true;
                return;
            }
            if (reg == 1 && value == 0xaa && armed_) {
                for (unsigned i = 0; i < tilt_bytes; ++i) sample_[i] = tilt_[i];
                ++latches;
                armed_ = false;
                return;
            }
            if (reg == 8) {
                ++pin_writes;
                serial(value);
                return;
            }
        }
        ++blocked_writes;
    }

private:
    const uint8_t *rom_ = nullptr, *tilt_ = nullptr;
    uint8_t *eeprom_ = nullptr;
    std::array<uint8_t, tilt_bytes> sample_{0, 0x80, 0, 0x80};
    bool gate1_ = false, gate2_ = false, armed_ = false;

    static constexpr uint8_t cs = 0x80, clk = 0x40, di = 2;
    enum class Phase { Start, Command, Word, Read, Complete };
    Phase phase_ = Phase::Start;
    bool writable_ = false;
    uint8_t pins_ = 0, data_out_ = 1;
    unsigned bits_ = 0, command_ = 0, word_address_ = 0;
    uint16_t word_ = 0;

    bool accessible(uint16_t address) const {
        return gate1_ && gate2_ && (address >> 12) == 0xa;
    }

    void deselect() {
        pins_ = 0;
        data_out_ = 1; // Model an idle pull-up.
        phase_ = Phase::Start;
    }

    // Microchip DS20001794J table 1-3. Ignore leading zeroes, then
    // collect opcode and address MSB first after the separate start bit.
    void serial(uint8_t levels) {
        const uint8_t old = pins_;
        pins_ = levels & (cs | clk | di);
        if (!(pins_ & cs)) {
            if (old & cs) {
                if (phase_ == Phase::Complete) commit();
                if (phase_ == Phase::Command || phase_ == Phase::Word) ++aborted;
                deselect();
                pins_ = levels & (clk | di);
            }
            return;
        }
        if ((old & clk) || !(pins_ & clk)) return;
        const unsigned bit = (pins_ & di) ? 1u : 0u;
        switch (phase_) {
        case Phase::Start:
            if (bit) {
                command_ = bits_ = 0;
                phase_ = Phase::Command;
            }
            break;
        case Phase::Command:
            command_ = (command_ << 1) | bit;
            if (++bits_ == 10) {
                word_address_ = command_ & 0x7f;
                bits_ = word_ = 0;
                const unsigned opcode = command_ >> 8;
                if (opcode == 2) {
                    data_out_ = 0; // READ dummy zero on the final address edge.
                    phase_ = Phase::Read;
                } else if (opcode == 1 || (command_ >> 6) == 1) {
                    phase_ = Phase::Word; // WRITE or WRAL.
                } else phase_ = Phase::Complete;
            }
            break;
        case Phase::Word:
            word_ = static_cast<uint16_t>((unsigned(word_) << 1) | bit);
            if (++bits_ == 16) phase_ = Phase::Complete;
            break;
        case Phase::Read: {
            const unsigned index = word_address_ * 2 + bits_ / 8;
            data_out_ = (eeprom_[index] >> (7 - bits_ % 8)) & 1;
            if (++bits_ == 16) {
                ++eeprom_reads;
                bits_ = 0;
                word_address_ = (word_address_ + 1) & 0x7f;
            }
            break;
        }
        case Phase::Complete: break; // Only a falling CS can commit this transaction.
        }
    }

    void commit() {
        const unsigned opcode = command_ >> 8;
        const unsigned special = (command_ >> 6) & 3;
        if (!opcode && (special == 0 || special == 3)) {
            writable_ = special == 3; // EWDS or EWEN
            return;
        }
        if (!writable_) {
            ++protected_writes;
            return;
        }
        const bool erase = opcode == 3 || (!opcode && special == 2);
        const uint16_t data = erase ? 0xffff : word_;
        last_eeprom_offset = opcode ? word_address_ * 2 : 0;
        last_eeprom_length = opcode ? 2 : eeprom_bytes;
        for (unsigned i = 0; i < last_eeprom_length; i += 2) {
            eeprom_[last_eeprom_offset + i] = static_cast<uint8_t>(data >> 8);
            eeprom_[last_eeprom_offset + i + 1] = static_cast<uint8_t>(data);
        }
        ++eeprom_writes;
    }
};

} // namespace boothush::board
