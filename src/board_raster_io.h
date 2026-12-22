#pragma once
#include "board_memory.h"
#include <array>
#include <cstdint>

namespace boothush::board {
// Caller validates the entire span before the first read or write. Byte
// granularity keeps local device byte order independent of either ARM.
struct RasterIO {
    std::array<uint32_t, 8> a{}, out{};
    MemoryBank *bank = nullptr, *second = nullptr;
    bool span(uint32_t off, uint32_t bytes) const {
        return bank && uint64_t(off) + bytes <= bank->data.size();
    }
    uint8_t get(uint32_t off) {
        mark_bank_read(*bank, off, 1);
        return bank->data[off];
    }
    void put(uint32_t off, uint8_t value) {
        bank->data[off] = value;
        mark_bank_write(*bank, off, 1);
    }
};
} // namespace boothush::board
