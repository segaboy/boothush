#pragma once

#include <array>
#include <cstdint>

namespace boothush::board {

// SHVC-LJ3R-01 cartridge clock, independent of the SPC7110 peripheral.
// Port sequences and timestamp format from Martin Korth, Fullsnes,
// "SNES Cart S-RTC (Realtime Clock)". See docs/idea0002-v6-sources.md
// for the distinctions between reported behavior and model choices.
class Srtc {
public:
    uint64_t reads = 0, writes = 0, commits = 0, clears = 0, invalid_writes = 0;

    void reset() { *this = Srtc{}; }

    // Read port $2800. Freeze all digits on the availability marker so
    // a long transfer spanning midnight cannot tear the date and time.
    uint8_t read(uint64_t now_ns) {
        ++reads;
        if (mode_ != Mode::reading) return 0;
        if (!cursor_) {
            const uint64_t elapsed = now_ns > anchor_ns_ ? now_ns - anchor_ns_ : 0;
            encode(anchor_seconds_ + elapsed / 1000000000ULL);
            cursor_ = 1;
            return 0x0f;
        }
        const uint8_t digit = digits_[cursor_ - 1];
        cursor_ = cursor_ == digits_.size() ? 0 : cursor_ + 1;
        return digit;
    }

    // Write port $2801. Stage a complete date before changing the clock.
    // Control nibbles can always terminate a partial transaction.
    void write(uint8_t value, uint64_t now_ns) {
        ++writes;
        const uint8_t digit = value & 15;
        if (digit == 0x0d || digit == 0x0e) {
            if (mode_ == Mode::setting || mode_ == Mode::command) ++invalid_writes;
            mode_ = digit == 0x0d ? Mode::reading : Mode::command;
            cursor_ = 0;
        } else if (mode_ == Mode::command) {
            mode_ = Mode::idle;
            if (digit == 0) {
                mode_ = Mode::setting;
            } else if (digit == 4) {
                // The function of command 4 is uncertain. Reinitialize
                // the deterministic epoch used for a cold boot.
                anchor_seconds_ = epoch_seconds;
                anchor_ns_ = now_ns;
                ++clears;
            } else {
                ++invalid_writes;
            }
        } else if (mode_ == Mode::setting) {
            digits_[cursor_++] = digit;
            if (cursor_ == 12) {
                mode_ = Mode::idle;
                if (commit(now_ns)) ++commits;
                else ++invalid_writes;
            }
        } else {
            ++invalid_writes;
        }
    }

private:
    enum class Mode { idle, command, setting, reading };
    Mode mode_ = Mode::idle;
    std::array<uint8_t, 13> digits_{};
    unsigned cursor_ = 0;

    // Gregorian dates from 1900 through 2099, reset to 2000-01-01.
    // Guest nanoseconds are referenced to the latest set or clear. This
    // avoids host clock, timezone, persistence and fractional tick drift.
    static constexpr uint64_t epoch_seconds = 36524ULL * 86400;
    static constexpr unsigned span_days = 365 * 200 + 49;
    uint64_t anchor_seconds_ = epoch_seconds, anchor_ns_ = 0;

    static unsigned year_days(unsigned year) {
        return 365 + (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
    }

    static unsigned month_days(unsigned year, unsigned month) {
        constexpr unsigned lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        return lengths[month - 1] + (month == 2 && year_days(year) == 366);
    }

    unsigned pair(unsigned i) const { return digits_[i] + 10u * digits_[i + 1]; }

    bool commit(uint64_t now_ns) {
        for (unsigned i = 0; i < 11; ++i)
            if (i != 8 && digits_[i] > 9) return false;
        if (digits_[11] != 9 && digits_[11] != 10) return false;
        const unsigned year = 1000 + 100 * digits_[11] + pair(9);
        const unsigned month = digits_[8], day = pair(6);
        if (!month || month > 12 || !day || day > month_days(year, month) ||
            pair(4) >= 24 || pair(2) >= 60 || pair(0) >= 60) return false;
        unsigned days = day - 1;
        for (unsigned y = 1900; y < year; ++y) days += year_days(y);
        for (unsigned m = 1; m < month; ++m) days += month_days(year, m);
        anchor_seconds_ = days * 86400ULL + pair(4) * 3600 + pair(2) * 60 + pair(0);
        anchor_ns_ = now_ns;
        return true;
    }

    void split(unsigned i, unsigned value) {
        digits_[i] = static_cast<uint8_t>(value % 10);
        digits_[i + 1] = static_cast<uint8_t>(value / 10);
    }

    void encode(uint64_t seconds) {
        split(0, static_cast<unsigned>(seconds % 60));
        split(2, static_cast<unsigned>((seconds / 60) % 60));
        split(4, static_cast<unsigned>((seconds / 3600) % 24));
        unsigned days = static_cast<unsigned>((seconds / 86400) % span_days);
        digits_[12] = static_cast<uint8_t>((days + 1) % 7); // Sunday = 0
        unsigned year = 1900, month = 1;
        while (days >= year_days(year)) {
            days -= year_days(year);
            ++year;
        }
        while (days >= month_days(year, month)) {
            days -= month_days(year, month);
            ++month;
        }
        split(6, days + 1);
        digits_[8] = static_cast<uint8_t>(month);
        split(9, year % 100);
        digits_[11] = static_cast<uint8_t>(year / 100 - 10);
    }
};

} // namespace boothush::board
