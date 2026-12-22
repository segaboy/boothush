#pragma once

#include "board_battery.h"
#include "board_json.h"
#include "board_media_catalog.h"
#include "board_memory.h"
#include "board_path.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace boothush::board {

// A read-only disc with bus-master DMA, and the commit line of the board's
// battery. Guest-visible timing comes only from the master clock. The host
// file is hashed when mounted, then read one sector at a time during play.
class MediaDrive {
public:
    enum Register : uint32_t {
        Id = 0x00, Status = 0x04, Error = 0x08, Sectors = 0x0c, Lba = 0x10,
        Count = 0x14, Target = 0x18, Offset = 0x1c, Command = 0x20, Completed = 0x24,
    };
    enum : uint32_t { Busy = 1, Done = 2, Failed = 4, DiscPresent = 8, SavePresent = 16 };
    enum : uint32_t { NoError, NoDisc, BadRange, BadTarget, ReadError, NoSave, SaveError, Cancelled };
    enum : uint32_t { Read = 1, CommitSave = 2, Cancel = 3 };
    static constexpr uint32_t signature = 0x31444d42; // "BMD1" in little-endian memory
    static constexpr uint64_t max_bytes = uint64_t{4} << 30;

    bool present = false;
    // Set when a command changes due_ns, so the run loop can refresh its horizon.
    bool rearm = false;
    uint64_t due_ns = UINT64_MAX;
    uint64_t reads = 0, sectors_read = 0, commits = 0, failures = 0;
    std::string digest;
    std::array<MemoryBank *, media_targets.size()> banks{};
    BoardBattery *battery = nullptr;

    bool mount(const std::filesystem::path &path, const std::string &expected, std::string &err) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || !std::filesystem::is_regular_file(path, ec)) {
            err = "cannot open media: " + board_path_text(path);
            return false;
        }
        if (!size || size % media_sector_bytes || size > max_bytes) {
            err = "media must hold 1 to 2097152 complete 2048-byte sectors";
            return false;
        }
        file_.open(path, std::ios::binary);
        Sha256 hash;
        std::vector<char> block(1 << 20);
        uint64_t left = size;
        while (left) {
            const auto n = static_cast<std::streamsize>(std::min<uint64_t>(left, block.size()));
            if (!file_.read(block.data(), n)) {
                err = "failed to read complete media";
                return false;
            }
            hash.update(reinterpret_cast<const uint8_t *>(block.data()), static_cast<size_t>(n));
            left -= static_cast<uint64_t>(n);
        }
        digest.clear();
        for (const uint8_t byte : hash.finish()) {
            digest += "0123456789abcdef"[byte >> 4];
            digest += "0123456789abcdef"[byte & 15];
        }
        if (digest != expected) {
            err = "media sha256 mismatch";
            return false;
        }
        sectors_ = static_cast<uint32_t>(size / media_sector_bytes);
        return true;
    }

    uint32_t sectors() const { return sectors_; }

    bool read(uint32_t reg, uint32_t &value) const {
        switch (reg) {
        case Id: value = signature; return true;
        case Status:
            value = state_;
            if (sectors_) value |= DiscPresent;
            if (battery && battery->mounted()) value |= SavePresent;
            return true;
        case Error: value = error_; return true;
        case Sectors: value = sectors_; return true;
        case Lba: value = lba_; return true;
        case Count: value = count_; return true;
        case Target: value = target_; return true;
        case Offset: value = offset_; return true;
        case Command: value = command_; return true;
        case Completed: value = completed_; return true;
        default: return false;
        }
    }

    // False means a guest programming error: a read-only register, an unknown
    // command, or a change while a transfer owns the registers.
    bool write(uint32_t reg, uint32_t value, uint64_t now_ns) {
        if (reg == Command && value == Cancel) {
            if (state_ & Busy) finish(Cancelled);
            return true;
        }
        if (state_ & Busy) return false;
        switch (reg) {
        case Lba: lba_ = value; return true;
        case Count: count_ = value; return true;
        case Target: target_ = value; return true;
        case Offset: offset_ = value; return true;
        case Command: break;
        default: return false;
        }
        if (value != Read && value != CommitSave) return false;
        command_ = value;
        completed_ = 0;
        error_ = NoError;
        if (value == CommitSave) {
            if (!battery || !battery->mounted()) finish(NoSave);
            else start(now_ns + media_save_ns);
            return true;
        }
        ++reads;
        if (!sectors_) finish(NoDisc);
        else if (!count_ || lba_ >= sectors_ || count_ > sectors_ - lba_) finish(BadRange);
        else if (target_ >= banks.size() || !banks[target_] ||
                 offset_ > banks[target_]->data.size() ||
                 uint64_t{count_} * media_sector_bytes > banks[target_]->data.size() - offset_) finish(BadTarget);
        else start(now_ns + (lba_ == head_ ? 0 : media_seek_ns) + media_sector_ns);
        return true;
    }

    // One sector, or one save commit, per deadline.
    void advance() {
        if (command_ == CommitSave) {
            std::string err;
            ++commits;
            finish(battery->save(err) ? NoError : SaveError);
            return;
        }
        std::array<char, media_sector_bytes> sector;
        const uint32_t lba = lba_ + completed_;
        file_.clear();
        if (!file_.seekg(static_cast<std::streamoff>(uint64_t{lba} * media_sector_bytes)) ||
            !file_.read(sector.data(), sector.size())) {
            finish(ReadError);
            return;
        }
        auto &bank = *banks[target_];
        const uint64_t at = uint64_t{offset_} + uint64_t{completed_} * media_sector_bytes;
        std::copy(sector.begin(), sector.end(), bank.data.begin() + static_cast<ptrdiff_t>(at));
        mark_bank_write(bank, at, media_sector_bytes);
        head_ = lba + 1;
        ++completed_;
        ++sectors_read;
        if (completed_ == count_) finish(NoError);
        else due_ns += media_sector_ns;
    }

private:
    std::ifstream file_;
    uint32_t sectors_ = 0, state_ = 0, error_ = 0, command_ = 0;
    uint32_t lba_ = 0, count_ = 0, target_ = 0, offset_ = 0, completed_ = 0;
    uint32_t head_ = 0;

    void start(uint64_t due) {
        state_ = Busy;
        due_ns = due;
        rearm = true;
    }

    void finish(uint32_t error) {
        state_ = error ? Failed : Done;
        error_ = error;
        due_ns = UINT64_MAX;
        failures += error && error != Cancelled;
    }
};

} // namespace boothush::board
