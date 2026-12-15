#pragma once
#include <cstdint>
#include <string_view>

namespace boothush::board {
struct RasterSocket {
    const char *id, *kind, *role, *bank;
    const char *second = nullptr;
};

inline constexpr uint32_t raster_base = 0x12000000, raster_stride = 256;
inline constexpr RasterSocket raster_sockets[] = {
    {"3do.madam", "raster_3do_madam", "gpu", "3do.vram_1m"},
    {"atari5200.antic", "raster_atari5200_antic", "video", "atari5200.ram_16k"},
    {"atari5200.gtia", "raster_atari5200_gtia", "video", "atari5200.ram_16k"},
    {"atari7800.maria", "raster_atari7800_maria", "video", "atari7800.sram_4k"},
    {"colecovision.vdp_tms9928a", "raster_colecovision_vdp_tms9928a", "video", "colecovision.vram_16k"},
    {"gameboy.ppu_dmg", "raster_gameboy_ppu_dmg", "video", "gameboy.vram_8k"},
    {"gamegear.vdp_lcd", "raster_gamegear_vdp_lcd", "video", "gamegear.vram_16k"},
    {"gbc.ppu_cgb", "raster_gbc_ppu_cgb", "video", "gbc.vram_16k"},
    {"intellivision.stic_8900", "raster_intellivision_stic_8900", "video", "intellivision.gram_512b"},
    {"jaguar.tom_asic", "raster_jaguar_tom_asic", "gpu", "jaguar.dram_2m"},
    {"lynx.suzy_blitter", "raster_lynx_suzy_blitter", "gpu", "lynx.dram_64k"},
    {"n64.rdp", "raster_n64_rdp", "gpu", "n64.rdram_4m"},
    {"n64.vi", "raster_n64_vi", "video", "n64.rdram_4m"},
    {"neogeo.lspc2_video", "raster_neogeo_lspc2_video", "video", "neogeo.vram_68k"},
    {"nes.ppu_2c02", "raster_nes_ppu_2c02", "video", "nes.vram_2k"},
    {"ngpc.k2ge_video", "raster_ngpc_k2ge_video", "video", "ngpc.vram_16k"},
    {"odyssey2.vdc_8244", "raster_odyssey2_vdc_8244", "video", "odyssey2.ram_ext_128b"},
    {"pce.vce_huc6260", "raster_pce_vce_huc6260", "video", "pce.vram_64k"},
    {"pce.vdc_huc6270", "raster_pce_vdc_huc6270", "video", "pce.vram_64k"},
    {"saturn.scu", "raster_saturn_scu", "helper", "saturn.work_ram_high_1m", "saturn.vdp1_vram_512k"},
    {"segacd.asic_315_5548", "raster_segacd_asic_315_5548", "gpu", "segacd.word_ram_256k"},
    {"sms.vdp_315_5124", "raster_sms_vdp_315_5124", "video", "sms.vram_16k"},
    {"snes.ppu1_5c77", "raster_snes_ppu1_5c77", "video", "snes.vram_64k"},
    {"snes.ppu2_5c78", "raster_snes_ppu2_5c78", "video", "snes.vram_64k"},
    {"wsc.sphinx_video", "raster_wsc_sphinx_video", "video", "wsc.sram_64k"},
};
inline constexpr unsigned raster_count = sizeof raster_sockets / sizeof *raster_sockets;
inline unsigned raster_slot(std::string_view kind) {
    if (kind.starts_with("raster_"))
        for (unsigned i = 0; i < raster_count; ++i)
            if (kind == raster_sockets[i].kind) return i;
    return raster_count;
}
} // namespace boothush::board
