#pragma once

#include "board_memory.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>

namespace boothush::board {

// Bind to plain memory only after the master map and banks are
// finalized. The bank storage remains shared with other masters and overlays.
// A miss has no side effects. The normal bus must handle it, including faults.
struct FlatMemory {
    // With the transaction counter of the 68000's address decoder, windows
    // behind that decoder and windows into the middle of a bank are bound as
    // well. Idle warping has to see those accesses on the bus and passes none.
    template<class Windows, class Banks>
    void init(const Windows &windows, Banks &banks, uint64_t *writes = nullptr, uint64_t *decoder = nullptr) {
        writes_ = writes;
        ranges_.clear();
        first_.fill(none);
        page_shift_ = 24;
        if constexpr (std::endian::native != std::endian::little) return;

        // Check the entire decoder, including devices that are never cached.
        // A fast path must not change which window wins a bus transaction.
        constexpr uint64_t space = uint64_t{1} << 32;
        for (const auto &w : windows) {
            if (w.base >= space || !w.size || w.size > space - w.base) return;
        }
        for (const auto &w : windows) {
            const bool decoded = w.via_id == "board.addr_decoder_m68k";
            if (!w.allow_read || w.wait_states || !w.byte_lane.empty() ||
                (decoded ? !decoder : !w.via_id.empty()) || (w.target_offset && !decoder) ||
                w.bank_register || w.bank_size || w.bank_count || w.master_endian_registers ||
                w.cartridge != decltype(w.cartridge)::None) continue;
            auto it = banks.find(w.target_id);
            if (it == banks.end()) continue;
            MemoryBank &bank = it->second;
            // Byte-only mirrors can wrap in one masked lookup. A wider bus
            // may straddle the mirror and still needs per-lane decoding.
            if (w.alias_mask && (w.width_mask != 1 || w.alias_mask >= space)) continue;
            const uint64_t span = w.alias_mask ? w.alias_mask + 1 : w.size;
            const uint64_t usable = std::min<uint64_t>(bank.usable_bytes, bank.data.size());
            if (w.target_offset > usable || span > usable - w.target_offset) continue;
            for (const auto &other : windows) {
                if (&other != &w && w.base < other.base + other.size && other.base < w.base + w.size) {
                    ranges_.clear();
                    return;
                }
            }
            ranges_.push_back({static_cast<uint32_t>(w.base),
                               w.alias_mask ? static_cast<uint32_t>(w.alias_mask) : UINT32_MAX,
                               w.base + w.size, w.target_offset, bank.data.data(), &bank,
                               decoded ? decoder : nullptr, w.width_mask, w.allow_write && !bank.read_only});
        }
        if (ranges_.empty() || ranges_.size() >= none) return;
        // Look up the first range that touches a page and start there. Several
        // ranges may share a page, input order is unrestricted, and every
        // access is still checked against the bounds of its range.
        uint64_t top = 0;
        for (const auto &range : ranges_) top = std::max(top, range.end - 1);
        page_shift_ = std::max(8, static_cast<int>(std::bit_width(top)) - 8);
        for (size_t i = 0; i < ranges_.size(); ++i)
            for (uint64_t page = ranges_[i].base >> page_shift_; page <= (ranges_[i].end - 1) >> page_shift_; ++page)
                if (first_[page] == none) first_[page] = static_cast<uint8_t>(i);
    }

    bool read(uint32_t addr, uint8_t width, uint32_t &val, bool big_endian = false) const {
        const auto *range = find(addr, width);
        if (!range) return false;
        const auto offset = range->offset + ((addr - range->base) & range->mask);
        const auto *src = range->data + offset;
        // Fixed-size copies also implement the bus's unaligned byte ordering.
        if (width == 4) {
            std::memcpy(&val, src, 4);
            if (big_endian)
                val = val >> 24 | (val >> 8 & 0xff00u) | (val << 8 & 0xff0000u) | val << 24;
        }
        else if (width == 1) val = *src;
        else {
            uint16_t half;
            std::memcpy(&half, src, 2);
            val = big_endian ? static_cast<uint16_t>((half >> 8) | (half << 8)) : half;
        }
        if (range->decoder) ++*range->decoder;
        mark_bank_read(*range->bank, offset, width);
        return true;
    }

    bool write(uint32_t addr, uint8_t width, uint32_t val) const {
        const auto *range = find(addr, width);
        if (!range || !range->writable) return false;
        const auto offset = range->offset + ((addr - range->base) & range->mask);
        auto *dst = range->data + offset;
        if (width == 4) std::memcpy(dst, &val, 4);
        else if (width == 1) *dst = static_cast<uint8_t>(val);
        else std::memcpy(dst, &val, 2);
        if (writes_) ++*writes_;
        if (range->decoder) ++*range->decoder;
        mark_bank_write(*range->bank, offset, width);
        return true;
    }

    void set_writes(uint64_t *w) { writes_ = w; }

    // The bound window around an address, if it takes every kind of access.
    struct Window {
        MemoryBank *bank = nullptr;
        uint32_t base = 0;
        uint64_t size = 0, offset = 0;
    };
    Window window(uint32_t addr) const {
        const auto *range = find(addr, 1);
        if (!range || !range->writable || range->widths != 7 || range->mask != UINT32_MAX) return {};
        return {range->bank, range->base, range->end - range->base, range->offset};
    }

private:
    struct Range {
        uint32_t base, mask;
        uint64_t end;    // Of the window.
        uint64_t offset; // Of the window's first byte in the bank.
        uint8_t *data;
        MemoryBank *bank;
        uint64_t *decoder;
        uint8_t widths;
        bool writable;
    };
    static constexpr uint8_t none = 255;
    std::vector<Range> ranges_;
    std::array<uint8_t, 256> first_{};
    int page_shift_ = 24;
    uint64_t *writes_ = nullptr;

    const Range *find(uint32_t addr, uint8_t width) const {
        const auto page = addr >> page_shift_;
        if (page > 255) return nullptr;
        for (size_t i = first_[page]; i < ranges_.size(); ++i) {
            const auto &range = ranges_[i];
            if (addr >= range.base && uint64_t{addr} + width <= range.end &&
                (range.widths & width)) return &range;
        }
        return nullptr;
    }
};

} // namespace boothush::board
