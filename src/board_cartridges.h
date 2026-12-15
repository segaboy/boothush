#pragma once

#include "board_dsp2.h"
#include "board_json.h"
#include "board_mbc3.h"
#include "board_mbc7.h"
#include "board_memory.h"
#include "board_mmc3.h"
#include "board_obc1.h"
#include "board_srtc.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>

namespace boothush::board {

// The locked board supplies one socket for each of these devices. Resolve
// backing banks after allocation, before loading images and applying overlays.
// No cartridge keeps a private copy of the board's ROM or RAM.
class CartridgeBus {
public:
    enum class Kind { None, Obc1, Dsp2, Srtc, Mbc3, Mbc7, Mmc3 };

    bool init(const JsonValue &lock, std::map<std::string, MemoryBank> &banks, std::string &error) {
        *this = CartridgeBus{};
        for (const auto &instance : lock.at("instances").as_array()) {
            if (instance.at("disabled").as_bool()) continue;
            const auto &id = instance.at("instance_id").as_string();
            const auto &backend = instance.at("backend_kind").as_string();
            for (const auto &socket : sockets_) {
                if (id != socket.id && backend != socket.backend) continue;
                if (id != socket.id || backend != socket.backend || !installed_.emplace(id, socket.kind).second) {
                    error = "invalid cartridge socket or backend: " + id;
                    return false;
                }
                for (const auto &spec : stores) {
                    if (id != spec.device) continue;
                    const auto entry = banks.find(spec.id);
                    if (entry == banks.end() || entry->second.read_only != spec.rom ||
                        entry->second.usable_bytes != spec.bytes || entry->second.data.size() != spec.bytes ||
                        entry->second.capacity_bytes < spec.bytes) {
                        error = std::string("missing or incompatible cartridge bank: ") + spec.id;
                        return false;
                    }
                    this->*spec.slot = &entry->second;
                }
                switch (socket.kind) {
                case Kind::Obc1:
                    obc1_.reset(obc_ram_->data.data());
                    break;
                case Kind::Dsp2: dsp2_.reset(); break;
                case Kind::Srtc: srtc_.reset(); break;
                case Kind::Mbc3:
                    mbc3_.reset(mbc3_rom_->data.data(), mbc3_ram_->data.data());
                    break;
                case Kind::Mbc7:
                    std::fill(eeprom_->data.begin(), eeprom_->data.end(), 0xff);
                    for (unsigned i = 0; i < Mbc7::tilt_bytes; ++i) tilt_->data[i] = (i & 1) ? 0x81 : 0xd0;
                    mbc7_.reset(mbc7_rom_->data.data(), eeprom_->data.data(), tilt_->data.data());
                    break;
                case Kind::Mmc3:
                    mmc3_.reset(prg_->data.data(), chr_->data.data(), prg_ram_->data.data(), ciram_->data.data());
                    break;
                case Kind::None: break;
                }
            }
        }
        return true;
    }

    // Resolve once per route, validating the full local range before any
    // narrowing to the device's register address type.
    bool route(const std::string &id, uint64_t offset, uint64_t size, uint8_t widths, Kind &kind) const {
        kind = Kind::None;
        for (const auto &socket : sockets_) {
            if (id != socket.id) continue;
            if (!installed_.count(id) || widths != 1 || offset >= socket.span ||
                !size || size > socket.span - offset) return false;
            kind = socket.kind;
        }
        return true;
    }

    // Fixed ROM fetches on a running Game Boy would exhaust the trace before
    // an RTC tick. Account for them in the ROM and device counters instead.
    static bool trace_read(Kind kind, uint16_t addr) {
        return kind != Kind::Mbc3 || addr >= 0x4000;
    }

    bool read(Kind kind, uint16_t addr, uint64_t now_ns, uint8_t &value) {
        switch (kind) {
        case Kind::Obc1:
            value = obc1_.read(addr);
            mark_bank_read(*obc_ram_);
            return true;
        case Kind::Dsp2:
            value = dsp2_.read(addr);
            return true;
        case Kind::Srtc:
            if (addr != 0) return false;
            value = srtc_.read(now_ns);
            return true;
        case Kind::Mbc3: {
            const auto before = mbc3_.ram_reads;
            value = mbc3_.read(addr, now_ns);
            if (addr < 0x8000) mark_bank_read(*mbc3_rom_);
            if (mbc3_.ram_reads != before) mark_bank_read(*mbc3_ram_);
            return true;
        }
        case Kind::Mbc7:
            value = mbc7_.read(addr);
            if (addr < 0x8000) mark_bank_read(*mbc7_rom_);
            return true;
        case Kind::Mmc3: {
            const auto access = mmc3_.read(addr, now_ns);
            value = access.value;
            return account_mmc3(access, false);
        }
        case Kind::None: return false;
        }
        return false;
    }

    bool write(Kind kind, uint16_t addr, uint8_t value, uint64_t now_ns) {
        switch (kind) {
        case Kind::Obc1:
            obc1_.write(addr, value);
            mark_bank_write(*obc_ram_, obc1_.ram_offset(addr), 1);
            return true;
        case Kind::Dsp2:
            dsp2_.write(addr, value);
            return true;
        case Kind::Srtc:
            if (addr != 1) return false;
            srtc_.write(value, now_ns);
            return true;
        case Kind::Mbc3: {
            const auto before = mbc3_.ram_writes;
            mbc3_.write(addr, value, now_ns);
            if (mbc3_.ram_writes != before) mark_bank_write(*mbc3_ram_, mbc3_.last_ram_offset, 1);
            return true;
        }
        case Kind::Mbc7: {
            // A pin write can fetch a serial word or commit an entire EEPROM.
            const auto reads = mbc7_.eeprom_reads;
            const auto latches = mbc7_.latches;
            mbc7_.write(addr, value);
            if (mbc7_.latches != latches) mark_bank_read(*tilt_);
            if (mbc7_.eeprom_reads != reads) mark_bank_read(*eeprom_);
            if (mbc7_.last_eeprom_length)
                mark_bank_write(*eeprom_, mbc7_.last_eeprom_offset, mbc7_.last_eeprom_length);
            return true;
        }
        case Kind::Mmc3: return account_mmc3(mmc3_.write(addr, value, now_ns), true);
        case Kind::None: return false;
        }
        return false;
    }

    void report(JsonValue &devices) const {
        for (const auto &[id, kind] : installed_) {
            auto &d = devices[id];
            switch (kind) {
            case Kind::Obc1:
                d["reads"] = obc1_.reads;
                d["writes"] = obc1_.writes;
                d["indexed_writes"] = obc1_.indexed_writes;
                d["packed_writes"] = obc1_.packed_writes;
                break;
            case Kind::Dsp2:
                d["data_reads"] = dsp2_.data_reads;
                d["data_writes"] = dsp2_.data_writes;
                d["status_reads"] = dsp2_.status_reads;
                d["commands"] = dsp2_.commands;
                d["rejected"] = dsp2_.rejected;
                break;
            case Kind::Srtc:
                d["reads"] = srtc_.reads;
                d["writes"] = srtc_.writes;
                d["commits"] = srtc_.commits;
                d["clears"] = srtc_.clears;
                d["invalid_writes"] = srtc_.invalid_writes;
                break;
            case Kind::Mbc3:
                d["rom_reads"] = mbc3_.rom_reads;
                d["ram_reads"] = mbc3_.ram_reads;
                d["ram_writes"] = mbc3_.ram_writes;
                d["rtc_reads"] = mbc3_.rtc_reads;
                d["rtc_writes"] = mbc3_.rtc_writes;
                d["latches"] = mbc3_.latches;
                d["control_writes"] = mbc3_.control_writes;
                d["blocked_reads"] = mbc3_.blocked_reads;
                d["blocked_writes"] = mbc3_.blocked_writes;
                d["invalid_writes"] = mbc3_.invalid_writes;
                d["last_ram_offset"] = static_cast<int64_t>(mbc3_.last_ram_offset);
                d["rom_bank"] = mbc3_.rom_bank;
                d["selector"] = mbc3_.selector;
                d["enabled"] = mbc3_.enabled;
                break;
            case Kind::Mbc7:
                d["rom_reads"] = mbc7_.rom_reads;
                d["control_writes"] = mbc7_.control_writes;
                d["blocked_reads"] = mbc7_.blocked_reads;
                d["blocked_writes"] = mbc7_.blocked_writes;
                d["latches"] = mbc7_.latches;
                d["tilt_reads"] = mbc7_.tilt_reads;
                d["pin_reads"] = mbc7_.pin_reads;
                d["pin_writes"] = mbc7_.pin_writes;
                d["eeprom_reads"] = mbc7_.eeprom_reads;
                d["eeprom_writes"] = mbc7_.eeprom_writes;
                d["protected_writes"] = mbc7_.protected_writes;
                d["aborted"] = mbc7_.aborted;
                d["rom_bank"] = mbc7_.rom_bank;
                d["last_eeprom_offset"] = static_cast<int64_t>(mbc7_.last_eeprom_offset);
                d["last_eeprom_length"] = static_cast<int64_t>(mbc7_.last_eeprom_length);
                break;
            case Kind::Mmc3:
                d["control_writes"] = mmc3_.control_writes;
                d["bank_writes"] = mmc3_.bank_writes;
                d["blocked_reads"] = mmc3_.blocked_reads;
                d["blocked_writes"] = mmc3_.blocked_writes;
                d["a12_clocks"] = mmc3_.a12_clocks;
                d["a12_rejected"] = mmc3_.a12_rejected;
                d["irq_assertions"] = mmc3_.irq_assertions;
                d["irq_acks"] = mmc3_.irq_acks;
                d["irq_pending"] = mmc3_.irq_pending;
                d["irq_counter"] = mmc3_.irq_counter;
                break;
            case Kind::None: break;
            }
        }
    }

    struct Socket {
        const char *id;
        const char *backend;
        Kind kind;
        uint32_t span;
    };
    static constexpr Socket sockets_[] = {
        {"snes.addon_obc1", "addon_obc1", Kind::Obc1, 0x2000},
        {"snes.addon_dsp2", "addon_dsp2", Kind::Dsp2, 2},
        {"snes.addon_srtc", "addon_srtc", Kind::Srtc, 2},
        {"gameboy.addon_mbc3", "addon_mbc3", Kind::Mbc3, 0x10000},
        {"gameboy.addon_mbc7", "addon_mbc7", Kind::Mbc7, 0x10000},
        {"nes.addon_mmc3", "addon_mmc3", Kind::Mmc3, 0x10000},
    };
private:
    std::map<std::string, Kind> installed_;
    Obc1 obc1_;
    Dsp2 dsp2_;
    Srtc srtc_;
    Mbc3 mbc3_;
    Mbc7 mbc7_;
    Mmc3 mmc3_;
    MemoryBank *obc_ram_ = nullptr, *mbc3_rom_ = nullptr, *mbc3_ram_ = nullptr;
    MemoryBank *mbc7_rom_ = nullptr, *eeprom_ = nullptr, *tilt_ = nullptr;
    MemoryBank *prg_ = nullptr, *chr_ = nullptr, *prg_ram_ = nullptr, *ciram_ = nullptr;

    bool account_mmc3(const Mmc3::Access &access, bool writing) {
        MemoryBank *bank = nullptr;
        switch (access.region) {
        case Mmc3::Region::Prg: bank = prg_; break;
        case Mmc3::Region::Chr: bank = chr_; break;
        case Mmc3::Region::Ram: bank = prg_ram_; break;
        case Mmc3::Region::Ciram: bank = ciram_; break;
        case Mmc3::Region::Register: return true;
        case Mmc3::Region::Invalid: return false;
        }
        if (writing) mark_bank_write(*bank, access.offset, 1);
        else mark_bank_read(*bank);
        return true;
    }

public:
    // One storage contract for lock validation and physical bank binding.
    struct Backing {
        const char *device, *id;
        uint32_t bytes;
        bool rom;
        MemoryBank *CartridgeBus::*slot;
    };
    static constexpr Backing stores[] = {
        {"snes.addon_obc1", "snes.obc1_ram_8k", 8192, false, &CartridgeBus::obc_ram_},
        {"gameboy.addon_mbc3", "gameboy.mbc3_rom_128k", Mbc3::rom_bytes, true, &CartridgeBus::mbc3_rom_},
        {"gameboy.addon_mbc3", "gameboy.mbc3_ram_32k", Mbc3::ram_bytes, false, &CartridgeBus::mbc3_ram_},
        {"gameboy.addon_mbc7", "gameboy.mbc7_rom_1m", Mbc7::rom_bytes, true, &CartridgeBus::mbc7_rom_},
        {"gameboy.addon_mbc7", "gameboy.mbc7_eeprom_256b", Mbc7::eeprom_bytes, false, &CartridgeBus::eeprom_},
        {"gameboy.addon_mbc7", "board.mbc7_tilt_input", Mbc7::tilt_bytes, true, &CartridgeBus::tilt_},
        {"nes.addon_mmc3", "nes.mmc3_prg_rom_256k", Mmc3::prg_bytes, true, &CartridgeBus::prg_},
        {"nes.addon_mmc3", "nes.mmc3_chr_rom_128k", Mmc3::chr_bytes, true, &CartridgeBus::chr_},
        {"nes.addon_mmc3", "nes.mmc3_prg_ram_8k", Mmc3::ram_bytes, false, &CartridgeBus::prg_ram_},
        {"nes.addon_mmc3", "nes.vram_2k", Mmc3::ciram_bytes, false, &CartridgeBus::ciram_},
    };
};

} // namespace boothush::board
