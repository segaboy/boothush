#ifndef BOOTHUSH_X64_EFI_GUEST_H
#define BOOTHUSH_X64_EFI_GUEST_H
#include "x64_efi_memory.h"
#include <array>

// Bounded experimental interpreter for original fixtures, not a machine profile.
// The four synthetic call addresses are test gates, not UEFI firmware tables.
class X64EfiGuest {
public:
    using u64 = std::uint64_t;
    static constexpr u64 allocate = 0xffff000000000100ULL, free = 0xffff000000000200ULL,
        memory_map = 0xffff000000000300ULL, exit = 0xffff000000000400ULL;
    struct Call { u64 target, result; };
    struct Result {
        const char *stop = "step_limit";
        u64 rip = 0, steps = 0, fault = 0;
        std::array<u64,16> registers{};
        std::array<Call,32> calls{};
        std::size_t call_count = 0, dropped_calls = 0;
    };
    X64EfiGuest(std::span<std::uint8_t> ram, X64EfiMemory &efi) : ram_(ram), efi_(efi) {}
    Result run(u64 entry, u64 stack, u64 limit);
private:
    std::span<std::uint8_t> ram_;
    X64EfiMemory &efi_;
    bool range(u64 p, u64 n) const;
    u64 read(u64 p, unsigned width) const;
    void write(u64 p, u64 v, unsigned width);
};
#endif
