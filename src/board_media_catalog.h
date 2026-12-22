#pragma once

#include <array>
#include <cstdint>

namespace boothush::board {

constexpr uint32_t media_base = 0x1a000000, media_size = 64;
constexpr uint32_t media_sector_bytes = 2048;
constexpr uint32_t media_seek_ns = 8000000, media_sector_ns = 250000, media_save_ns = 10000000;
constexpr const char *media_drive_id = "board.media_drive";

// The position is the guest's TARGET register value. Append only.
constexpr std::array<const char *, 16> media_targets{
    "3do.dram_2m", "3do.vram_1m", "dreamcast.main_ram_16m", "dreamcast.vram_8m",
    "dreamcast.audio_ram_2m", "ps1.main_ram_2m", "ps1.vram_1m", "ps1.spu_ram_512k",
    "saturn.work_ram_low_1m", "saturn.work_ram_high_1m", "saturn.vdp1_vram_512k",
    "saturn.vdp2_vram_512k", "saturn.addon_ram_cart_4m", "n64.rdram_4m",
    "n64.addon_expansion_rdram_4m", "jaguar.dram_2m",
};

} // namespace boothush::board
