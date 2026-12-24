#pragma once

#include "board_arm.h"
#include "board_memory.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace boothush::board {

// Some processors have a memory that no other processor and no device can
// reach. As long as such a processor uses only its registers and this
// memory, nothing on the board can tell how far it is, and it cannot tell
// how far the others are. A stretch of these instructions may run in one go,
// ahead of bus order, and leaves the board in exactly the same state.
//
// The stretch stays open until the processor's next dispatch. A bus fault or
// a snapshot before that needs the processor where bus order has it. The
// board then calls undo() and repeats the instructions that were due.
class ArmLocalRun {
public:
    ArmLocalRun(CpuArm32 &cpu, const FlatMemory::Window &memory)
        : cpu_(cpu), bank_(*memory.bank), base_(memory.base), size_(static_cast<uint32_t>(memory.size)),
          offset_(memory.offset) {}

    uint64_t instructions() const { return count_; }
    uint64_t cycles() const { return cycles_; }
    // When the last instruction started, from the beginning of the stretch.
    uint64_t last_start() const { return last_; }

    // Open a stretch. Each of its instructions starts less than `cycles`
    // after this moment, and none lies in the declared idle range.
    void run(uint64_t cycles, uint64_t instructions, uint64_t idle_begin, uint64_t idle_end) {
        before_ = cpu_;
        count_ = cycles_ = last_ = reads_ = read_bytes_ = 0;
        top_ = 0;
        writes_ = 0;
        instructions = std::min(instructions, kInstructions);
        LocalBus bus{*this, bank_.data.data() + offset_, base_, size_};
        while (count_ < instructions && cycles_ < cycles && writes_ <= kWrites - kBlockWords) {
            const uint32_t pc = cpu_.r[15];
            if (pc >= idle_begin && pc < idle_end) break;
            const unsigned elapsed = cpu_.execute(bus);
            if (!elapsed) break;
            top_ = std::max(top_, pc - base_ + 4);
            last_ = cycles_;
            cycles_ += elapsed;
            ++count_;
        }
    }

    // Bus order has caught up. Now the accesses belong into the statistics.
    void commit(uint64_t *stores) {
        if (!count_) return;
        bank_.read_count += count_ + reads_; // One fetch for each instruction.
        bank_.any_read = true;
        if (bank_.activity.capacity) {
            bank_.activity.read_end = std::max(bank_.activity.read_end, offset_ + top_);
            bank_.activity.read_bytes += 4 * count_ + read_bytes_;
        }
        for (unsigned i = 0; i < writes_; ++i) mark_bank_write(bank_, offset_ + log_[i].at, log_[i].width);
        if (stores) *stores += writes_;
        count_ = 0;
    }

    void undo() {
        auto *memory = bank_.data.data() + offset_;
        while (writes_) {
            const auto &w = log_[--writes_];
            std::memcpy(memory + w.at, &w.old, w.width);
        }
        static_cast<ArmState &>(cpu_) = before_;
        count_ = 0;
    }

private:
    static constexpr uint64_t kInstructions = 4096;
    static constexpr unsigned kWrites = 512, kBlockWords = 16;

    struct Write {
        uint32_t at = 0, width = 0, old = 0;
    };

    struct LocalBus {
        static constexpr bool local = true;
        ArmLocalRun &run;
        uint8_t *memory;
        uint32_t base, size;

        bool reaches(uint32_t a, uint32_t length) const { return a - base <= size - length && length <= size; }
        uint32_t fetch(uint32_t a) const { return load<uint32_t>(a - base); }
        uint32_t read8(uint32_t a) { return read<uint8_t>(a); }
        uint32_t read16(uint32_t a) { return read<uint16_t>(a); }
        uint32_t read32(uint32_t a) { return read<uint32_t>(a); }
        void write8(uint32_t a, uint8_t v) { write(a, v); }
        void write16(uint32_t a, uint16_t v) { write(a, v); }
        void write32(uint32_t a, uint32_t v) { write(a, v); }

        template<class T>
        T load(uint32_t at) const {
            T v;
            std::memcpy(&v, memory + at, sizeof v);
            return v;
        }
        template<class T>
        T read(uint32_t a) {
            const uint32_t at = a - base;
            ++run.reads_;
            run.read_bytes_ += sizeof(T);
            run.top_ = std::max<uint32_t>(run.top_, at + sizeof(T));
            return load<T>(at);
        }
        template<class T>
        void write(uint32_t a, T v) {
            const uint32_t at = a - base;
            run.log_[run.writes_++] = {at, sizeof(T), load<T>(at)};
            std::memcpy(memory + at, &v, sizeof v);
        }
    };

    CpuArm32 &cpu_;
    MemoryBank &bank_;
    uint32_t base_, size_;
    uint64_t offset_;
    ArmState before_;
    uint64_t count_ = 0, cycles_ = 0, last_ = 0, reads_ = 0, read_bytes_ = 0;
    uint32_t top_ = 0;
    unsigned writes_ = 0;
    std::array<Write, kWrites> log_;
};

} // namespace boothush::board
