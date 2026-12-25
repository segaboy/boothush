#include "board_model.h"
#include "board_aica.h"
#include "board_mdec.h"
#include "board_media_catalog.h"
#include "board_raster_catalog.h"
#include "board_path.h"
#include "board_cartridges.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace boothush::board {

bool backend_is_implemented(const std::string &backend_kind) {
    if (raster_slot(backend_kind) != raster_count) return true;
    for (const auto &socket : CartridgeBus::sockets_)
        if (backend_kind == socket.backend) return true;
    static const std::set<std::string> kImplemented = {
        "m68000_moira",
        "sh4_core",
        "sh2_core",
        "mips_r3000a",
        "mips_vr4300",
        "n64_rsp_scalar",
        "jaguar_gpu",
        "cpu_arm32",
        "cpu_z80",
        "cpu_lr35902",
        "cpu_v30mz",
        "cpu_8048",
        "cpu_cp1610",
        "cpu_tlcs900h",
        "cpu_superfx",
        "cpu_6507",
        "cpu_6502",
        "addon_svp",
        "addon_dsp1",
        "addon_cx4",
        "addon_sdd1",
        "addon_spc7110",
        "addon_vrc6",
        "addon_ym2413",
        "addon_dpc",
        "atari2600_riot",
        "atari2600_tia_audio",
        "atari2600_tia_video",
        "atari_pokey",
        "ay3_8914",
        "wavetable_psg",
        "lynx_mikey_audio",
        "odyssey2_audio",
        "console_dsp_audio",
        "aica_sampler",
        "genesis_vdp", "pce_vdc", "pce_vce",
        "genesis_psg_sn76489",
        "genesis_fm_ym2612",
        "gb_apu",
        "sega32x_pwm",
        "ps1_gpu",
        "ps1_gte",
        "ps1_mdec", "ps1_dma",
        "pvr2_display",
        "pvr2_ta",
        "sega32x_vdp_direct",
        "saturn_vdp1", "saturn_vdp2",
        "ps1_spu",
        "nes_apu",
        "snes_spc700",
        "snes_sdsp",
        "memory_bank",
        "memory_rom",
        "helper_decoder",
        "helper_bridge",
        "helper_latch",
        "helper_mailbox",
        "helper_reset_ctrl",
        "helper_bank_selector",
        "helper_arbiter",
        "helper_compositor",
        "helper_mixer",
        "media_drive",
    };
    return kImplemented.count(backend_kind) > 0;
}

bool read_text_file(const std::string &path, std::string &out, std::string &error) {
    std::ifstream in(board_path_utf8(path), std::ios::binary);
    if (!in) {
        error = "cannot open file: " + path;
        return false;
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    if (in.bad()) {
        error = "failed reading file: " + path;
        return false;
    }
    out = oss.str();
    return true;
}

bool write_text_file(const std::string &path, const std::string &content, bool allow_overwrite, std::string &error) {
    std::error_code ec;
    const auto p = board_path_utf8(path);
    if (!allow_overwrite && fs::exists(p, ec)) {
        error = "refusing to overwrite existing output file: " + path;
        return false;
    }
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot create file: " + path;
        return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
    if (!out.good()) {
        error = "failed writing file: " + path;
        return false;
    }
    return true;
}

std::string compute_lock_sha256(const JsonValue &lock_doc) {
    JsonValue copy = lock_doc;
    if (copy.is_object()) {
        copy.as_object_mut().erase("lock_sha256");
    }
    return Sha256::hex(json_canonical(copy));
}

namespace {

bool unsigned_field(const JsonValue &obj, const char *key, uint64_t maximum, bool required = false) {
    if (!obj.has(key)) return !required;
    const auto &v = obj.at(key);
    return v.is_int() && v.as_int() >= 0 && v.as_u64() <= maximum;
}

bool is_cpu_role(const std::string &role) {
    return role == "cpu" || role == "audio_cpu" || role == "sub_cpu";
}

bool is_memory_role(const std::string &role) {
    return role == "memory" || role == "rom" || role == "vram" || role == "sound_ram" || role == "scratchpad";
}

bool is_audio_role(const std::string &role) {
    return role == "audio" || role == "audio_dsp" || role == "audio_mixer";
}

bool is_display_role(const std::string &role) {
    return role == "gpu" || role == "video" || role == "display_compositor";
}

bool is_helper_role(const std::string &role) {
    return role == "helper" || role == "bridge" || role == "arbiter" || role == "decoder" ||
           role == "display_compositor" || role == "audio_mixer";
}

void make_error(ResolveReport &r, const std::string &code, const std::string &msg,
                std::vector<std::string> chain = {}, std::vector<std::string> remedies = {}) {
    r.ok = false;
    r.error_code = code;
    r.error_message = msg;
    r.dependency_chain = std::move(chain);
    r.remedies = std::move(remedies);
}

// Byte-oriented console port. The same checks apply to a generated machine
// and a hand-authored lock, before the runner allocates physical banks.
bool validate_player_io(ResolveReport &r, const JsonValue &lock,
                        const std::map<std::string, const JsonValue *> &instances) {
    constexpr auto id = "board.player_io";
    const auto &abi = lock.at("guest_abi");
    if (!abi.has("player_io") && !instances.count(id)) return true;
    const auto &player = abi.at("player_io");
    const auto &cpu = player.at("cpu").as_string();
    const auto &memory = player.at("memory").as_string();
    auto reject = [&](const char *msg) {
        make_error(r, "invalid_player_io", msg, {cpu, id, memory});
        return false;
    };
    auto enabled = [&](const std::string &key) {
        return instances.count(key) && !instances.at(key)->at("disabled").as_bool();
    };
    if (!enabled(id) || instances.at(id)->at("backend_kind").as_string() != "helper_bridge" ||
        !enabled(cpu) || !is_cpu_role(instances.at(cpu)->at("role").as_string()) ||
        !enabled(memory) || instances.at(memory)->at("backend_kind").as_string() != "memory_bank")
        return reject("player_io requires an enabled CPU, byte bridge and writable memory bank");
    if (player.has("video")) {
        if (player.at("video").as_string() != "pce_genesis")
            return reject("unknown player video mode");
        auto has = [&](const char *key, const char *kind, uint64_t minimum = 0) {
            if (!enabled(key)) return false;
            const auto &part = *instances.at(key);
            return part.at("backend_kind").as_string() == kind &&
                part.at("usable_bytes").as_u64(part.at("capacity_bytes").as_u64()) >= minimum;
        };
        if (!has("pce.vdc_huc6270","pce_vdc") || !has("pce.vce_huc6260","pce_vce") ||
            !has("pce.vram_64k","memory_bank",65536) || !has("genesis.vdp_315_5313","genesis_vdp") ||
            !has("genesis.vram_64k","memory_bank",65536) || !has("genesis.cram_128b","memory_bank",128))
            return reject("pce_genesis needs both video systems and complete video memory banks");
    }
    const auto &ram = *instances.at(memory);
    const auto bytes = ram.at("usable_bytes").as_u64(ram.at("capacity_bytes").as_u64());
    if (!unsigned_field(player, "offset", bytes) || bytes - player.at("offset").as_u64() < 320 * 240)
        return reject("player_io requires 76800 bytes of usable RAM starting at offset");

    // Only cores whose data paths expose byte loads and stores may drive
    // this bridge. The modeled 8048 reaches external data via MOVX only.
    const auto &bk = instances.at(cpu)->at("backend_kind").as_string();
    const uint64_t base = player.at("port").as_u64();
    uint64_t limit = UINT32_MAX;
    if (bk == "cpu_6507") limit = 0x1fff;
    else if (bk == "cpu_8048") {
        if (base < 0x100) return reject("8048 player_io must use the MOVX aperture");
        limit = 0x1ff;
    } else if (bk == "cpu_6502" || bk == "cpu_z80" || bk == "cpu_lr35902" ||
               bk == "cpu_v30mz" || bk == "cpu_tlcs900h") limit = UINT16_MAX;
    else if (bk == "m68000_moira") limit = 0xffffff;
    else if (bk != "sh4_core" && bk != "sh2_core" && bk != "cpu_arm32" &&
             bk != "mips_vr4300" && bk != "mips_r3000a")
        return reject("player_io needs a processor with modeled byte loads and stores");
    if (!unsigned_field(player, "port", limit - 3, true))
        return reject("player_io exceeds the processor's byte address range");
    unsigned mapped = 0;
    for (const auto &w : lock.at("address_maps").as_array()) {
        if (w.at("target_id").as_string() == "board.play_controls")
            return reject("player_io and the ARM play controller cannot share a display");
        if (w.at("target_id").as_string() != id) continue;
        const auto &widths = w.at("allowed_widths").as_array();
        if (w.at("master_id").as_string() != cpu || w.at("base").as_u64() != base ||
            w.at("size").as_u64() != 4 || w.at("target_offset").as_u64() ||
            !w.at("read").as_bool() || !w.at("write").as_bool() || w.at("exec").as_bool() ||
            w.has("byte_lane") || w.has("bank_count") || w.has("bank_size") || w.has("alias_mask") ||
            widths.size() != 1 || widths[0].as_int() != 1)
            return reject("player_io requires a four-byte read/write port with byte-only accesses");
        ++mapped;
    }
    return mapped == 1 || reject("player_io requires exactly one address window");
}

// GP0/GP1 always use PS1 VRAM. V11 adds a second physical bank and a keyed
// video path into PVR2 scanout. Validate both before binding backing pointers.
bool validate_play_video(ResolveReport &r, const JsonValue &lock,
                         const std::map<std::string, const JsonValue *> &instances) {
    constexpr auto gpu = "ps1.gpu", vram = "ps1.vram_1m", latch = "board.play_controls";
    constexpr auto pvr = "dreamcast.pvr2_clx2", dc = "dreamcast.vram_8m";
    constexpr auto arm = "3do.cpu_arm60", worker = "snes.addon_st018";
    constexpr int base = 0x07000000, pvr_base = 0x08000000, shared = 0x04000000;
    const auto &abi = lock.at("guest_abi");
    const auto &maps = lock.at("address_maps").as_array();
    const auto &display = lock.at("output_contracts").at("play_display");
    constexpr int vram32_base = 0x0d000000, fifo_base = 0x10000000;
    const bool ta = abi.at("version").as_int() >= 16;
    const auto &routes = lock.at("routes").as_array();
    const auto ta_routes = std::count_if(routes.begin(), routes.end(), [](const JsonValue &rt) {
        const auto &proto = rt.at("protocol").as_string();
        return proto == "pvr2_vram32" || proto == "pvr2_ta_fifo" ||
               proto == "pvr2_ta_render" || proto == "pvr2_ta_list_dma";
    });
    if (!ta && (ta_routes || abi.has("pvr2_vram_base") || abi.has("pvr2_fifo_base") ||
                display.has("pvr2_ta_overlay"))) {
        make_error(r, "invalid_pvr2_ta", "PVR2 rendering requires the v16 board", {pvr});
        return false;
    }
    bool enabled = false, pvr_enabled = false;
    for (const auto &[id, inst] : instances) {
        if (inst->at("disabled").as_bool()) continue;
        const auto &backend = inst->at("backend_kind").as_string();
        if (backend == "pvr2_display" || backend == "pvr2_ta") {
            if (id != pvr || inst->at("role").as_string() != "gpu" || ta != (backend == "pvr2_ta")) {
                make_error(r, "invalid_pvr2", "PVR2 backend does not match its socket or ABI", {id});
                return false;
            }
            pvr_enabled = true;
        }
        if (inst->at("backend_kind").as_string() != "ps1_gpu") continue;
        if (id != gpu || inst->at("role").as_string() != "gpu") {
            make_error(r, "invalid_ps1_gpu", "ps1_gpu requires the PS1 GPU instance", {id});
            return false;
        }
        enabled = true;
    }
    const bool layered = pvr_enabled || abi.has("pvr2_base") || abi.at("version").as_int() >= 11 ||
                         display.at("device_id").as_string() == pvr ||
                         std::any_of(maps.begin(), maps.end(), [&](const JsonValue &w) {
                             return w.at("target_id").as_string() == pvr;
                         });
    if (!layered && !enabled && !abi.has("ps1_gpu_base") && display.at("device_id").as_string() != gpu &&
        std::none_of(maps.begin(), maps.end(), [](const JsonValue &w) {
            return w.at("target_id").as_string() == "ps1.gpu";
        })) return true; // Older catalogs list an unimplemented GPU without connecting its ports.

    auto number = [](const JsonValue &obj, const char *key, int value) {
        return obj.at(key).is_int() && obj.at(key).as_int() == value;
    };
    if (layered) {
        if (!pvr_enabled || !abi.at("version").is_int() ||
            abi.at("version").as_int() < 11 || abi.at("version").as_int() > 22 ||
            !number(abi, "pvr2_base", pvr_base) ||
            !number(abi, "arm60_vram_base", shared) || !number(abi, "st018_vram_base", shared) ||
            !number(abi, "st018_vram_size", 8 << 20)) {
            make_error(r, "invalid_pvr2", "PVR2 scanout requires the v11 dual-ARM register and VRAM ABI", {pvr});
            return false;
        }
        if (ta && (!number(abi, "pvr2_vram_base", vram32_base) || !number(abi, "pvr2_fifo_base", fifo_base) ||
                   !number(*instances.at(pvr), "bus_width_bits", 64) ||
                   instances.at(pvr)->at("endianness").as_string() != "little")) {
            make_error(r, "invalid_pvr2_ta", "invalid TA or direct VRAM ABI", {pvr});
            return false;
        }
        const auto mem = instances.find(dc);
        if (mem == instances.end() || mem->second->at("disabled").as_bool() ||
            mem->second->at("backend_kind").as_string() != "memory_bank" ||
            mem->second->at("role").as_string() != "vram" ||
            !number(*mem->second, "capacity_bytes", 8 << 20) || !number(*mem->second, "usable_bytes", 8 << 20) ||
            (ta && (!number(*mem->second, "bus_width_bits", 64) ||
                    mem->second->at("endianness").as_string() != "little"))) {
            make_error(r, "invalid_pvr2_vram", "PVR2 requires 8 MiB Dreamcast VRAM", {pvr, dc});
            return false;
        }
    }
    if (!enabled || !abi.at("version").is_int() || abi.at("version").as_int() < 10 ||
        !number(abi, "ps1_gpu_base", base) || !number(abi, "arm60_frame_publish", 0x05000008)) {
        make_error(r, "invalid_ps1_gpu", "GP0/GP1 require the enabled PS1 GPU and v10 port ABI", {gpu});
        return false;
    }
    const auto bank = instances.find(vram);
    if (bank == instances.end() || bank->second->at("disabled").as_bool() ||
        bank->second->at("backend_kind").as_string() != "memory_bank" ||
        bank->second->at("role").as_string() != "vram" ||
        !number(*bank->second, "capacity_bytes", 1 << 20) || !number(*bank->second, "usable_bytes", 1 << 20)) {
        make_error(r, "invalid_ps1_vram", "GPU requires the full 1 MiB PS1 VRAM bank", {gpu, vram});
        return false;
    }
    std::set<std::string> ports{arm, worker}, pvr_ports{arm, worker}, shared_windows{arm, worker};
    std::set<std::string> fifo_ports{arm, worker}, vram32_windows{arm, worker};
    bool publish = false;
    for (const auto &w : maps) {
        const auto &master = w.at("master_id").as_string();
        const auto &target = w.at("target_id").as_string();
        // From v22 on the R3000A has the console's own port to its GPU.
        if (abi.at("version").as_int() >= 22 && target == gpu && master == ps1_cpu_id &&
            w.at("base").as_u64() == ps1_gpu_port_base) continue;
        const bool fifo = ta && target == pvr && number(w, "base", fifo_base);
        const bool direct = ta && target == dc && number(w, "base", vram32_base);
        const bool gp = target == gpu, mmio = target == pvr && !fifo;
        const bool memory = layered && target == dc && !direct && (master == arm || master == worker);
        const bool publication = target == latch && w.at("write").as_bool() &&
                                 !(abi.at("version").as_int() >= 22 && number(w, "target_offset", play_motors_offset));
        if (!gp && !mmio && !memory && !publication && !direct && !fifo) continue;
        const auto &widths = w.at("allowed_widths").as_array();
        const int start = gp ? base : mmio ? pvr_base : memory ? shared :
                          fifo ? fifo_base : direct ? vram32_base : 0x05000008;
        const int size = gp ? 8 : mmio ? 0x2000 : (memory || direct) ? (8 << 20) : fifo ? 32 : 4;
        const bool allowed = memory ? (widths.size() == 3 && widths[0].as_int() == 1 &&
                                       widths[1].as_int() == 2 && widths[2].as_int() == 4)
                                    : (widths.size() == 1 && widths[0].is_int() && widths[0].as_int() == 4);
        if ((gp && !ports.erase(master)) || (mmio && !pvr_ports.erase(master)) ||
            (memory && !shared_windows.erase(master)) || (publication && (master != arm || publish)) ||
            (direct && !vram32_windows.erase(master)) || (fifo && !fifo_ports.erase(master)) ||
            !number(w, "base", start) || !number(w, "size", size) ||
            !number(w, "target_offset", publication ? 8 : 0) || !number(w, "wait_states", 0) || !allowed ||
            !w.at("read").is_bool() || w.at("read").as_bool() == (publication || fifo) ||
            !w.at("write").as_bool() || w.at("exec").as_bool(true) || w.has("via_id") ||
            w.has("byte_lane") || w.has("alias_mask") || w.has("bank_count") ||
            w.has("bank_register") || w.has("bank_size")) {
            make_error(r, "invalid_address_map", "invalid video or display latch aperture", {master, target});
            return false;
        }
        if (publication) publish = true;
    }
    if (!ports.empty() || !publish || (layered && (!pvr_ports.empty() || !shared_windows.empty())) ||
        (ta && (!fifo_ports.empty() || !vram32_windows.empty()))) {
        make_error(r, "invalid_address_map", "missing video or display latch aperture", {arm, worker, gpu, latch});
        return false;
    }
    auto wired = [&](const char *from, const char *to, const char *kind, const char *protocol, int bits) {
        return std::count_if(routes.begin(), routes.end(), [&](const JsonValue &rt) {
            return rt.at("from_id").as_string() == from && rt.at("to_id").as_string() == to &&
                   rt.at("kind").as_string() == kind && rt.at("protocol").as_string() == protocol &&
                   !rt.has("via_id") && number(rt, "width_bits", bits) && number(rt, "wait_states", 0);
        }) == 1;
    };
    if (!wired(arm, gpu, "register_bus", "ps1_gp0_gp1", 32) ||
        !wired(worker, gpu, "register_bus", "ps1_gp0_gp1", 32) ||
        !wired(gpu, vram, "memory_bus", "bgr555_1024x512", 16) ||
        (!layered && !wired(gpu, latch, "video_scanout", "bgr555_320x240", 16)) ||
        !wired(arm, latch, "register_bus", "arm60_publish", 32)) {
        make_error(r, "invalid_route", "missing or invalid GP0/GP1, VRAM or scanout wiring", {gpu, vram, latch});
        return false;
    }
    const bool bypass = layered && std::any_of(routes.begin(), routes.end(), [&](const JsonValue &rt) {
        return rt.at("kind").as_string() == "video_scanout" && rt.at("to_id").as_string() == latch &&
               rt.at("from_id").as_string() != pvr;
    });
    if (layered && (bypass || !wired(arm, pvr, "register_bus", "pvr2_mmio", 32) ||
                    !wired(worker, pvr, "register_bus", "pvr2_mmio", 32) ||
                    !wired(arm, dc, "memory_bus", "arm60_shared_vram", 32) ||
                    !wired(worker, dc, "memory_bus", "st018_vram", 32) ||
                    !wired(pvr, dc, "memory_bus", "rgb565_640x480", 64) ||
                    !wired(gpu, pvr, "video_scanout", "bgr555_640x480_keyed", 16) ||
                    !wired(pvr, latch, "video_scanout", "rgb565_640x480", 16))) {
        make_error(r, "invalid_route", "invalid PVR2 ports, shared VRAM, overlay or latch wiring", {gpu, pvr, dc, latch});
        return false;
    }
    if (ta) {
        if (ta_routes != 6 || !wired(arm, pvr, "register_bus", "pvr2_ta_fifo", 32) ||
            !wired(worker, pvr, "register_bus", "pvr2_ta_fifo", 32) ||
            !wired(arm, dc, "memory_bus", "pvr2_vram32", 32) ||
            !wired(worker, dc, "memory_bus", "pvr2_vram32", 32) ||
            !wired(pvr, dc, "memory_bus", "pvr2_ta_render", 64) ||
            !wired(dc, pvr, "memory_bus", "pvr2_ta_list_dma", 64)) {
            make_error(r, "invalid_route", "invalid PVR2 TA FIFO, DMA or render path", {arm, worker, pvr, dc});
            return false;
        }
        const auto &layer = display.at("pvr2_ta_overlay");
        if (layer.at("device_id").as_string() != pvr || layer.at("memory_id").as_string() != dc ||
            layer.at("format").as_string() != "RGB565" || layer.at("mode").as_string() != "color_key" ||
            layer.at("after").as_string() != gpu || layer.at("before").as_string() != "saturn.vdp1" ||
            layer.at("list_source").as_string() != "mmio_vram_dma") {
            make_error(r, "invalid_display_mode", "invalid keyed PVR2 TA layer or list source", {pvr, dc});
            return false;
        }
    }
    const auto &modes = lock.at("display_modes").as_array();
    auto screen = [&](const JsonValue &contract, const char *device, const char *memory,
                      const char *format, const char *origin) {
        auto matches = [&](const JsonValue &d) {
            return d.at("device_id").as_string() == device && d.at("memory_id").as_string() == memory &&
                   number(d, "width", layered ? 640 : 320) && number(d, "height", layered ? 480 : 240);
        };
        return matches(contract) && contract.at("format").as_string() == format &&
               contract.at("origin").as_string() == origin &&
               std::any_of(modes.begin(), modes.end(), [&](const JsonValue &d) {
                   return matches(d) && number(d, "bpp", 16);
               });
    };
    const auto &ps1 = layered ? display.at("overlay") : display;
    if (!screen(ps1, gpu, vram, "BGR555", "gp1_display_start") ||
        display.at("latch_id").as_string() != latch || !number(display, "latch_offset", 8) ||
        (layered && (!screen(display, pvr, dc, "RGB565", "fb_r_sof1") ||
                     ps1.at("mode").as_string() != "color_key"))) {
        make_error(r, "invalid_display_mode", layered ? "PVR2 requires 640x480 RGB565 with a keyed PS1 overlay"
                                                      : "GPU requires 320x240 BGR555 display-start scanout", {gpu, latch});
        return false;
    }
    return true;
}

// The v20 drive has one ARM register window and one DMA route per memory it
// can fill. A subset board keeps only the routes to memories it installs.
bool validate_media_drive(ResolveReport &r, const JsonValue &lock,
                          const std::map<std::string, const JsonValue *> &instances) {
    const auto reject = [&](const char *message) {
        make_error(r, "invalid_media_drive", message, {media_drive_id});
        return false;
    };
    const auto &abi = lock.at("guest_abi");
    const auto found = instances.find(media_drive_id);
    for (const auto &[id, inst] : instances)
        if (inst->at("backend_kind").as_string() == "media_drive" && id != media_drive_id)
            return reject("the media drive backend requires its own socket");
    unsigned windows = 0;
    for (const auto &w : lock.at("address_maps").as_array()) {
        if (w.at("target_id").as_string() != media_drive_id) continue;
        const auto &widths = w.at("allowed_widths").as_array();
        if (w.at("master_id").as_string() != "3do.cpu_arm60" || w.at("base").as_u64() != media_base ||
            w.at("size").as_u64() != media_size || w.at("target_offset").as_u64() ||
            w.at("wait_states").as_u64() || !w.at("read").as_bool() || !w.at("write").as_bool() ||
            w.at("exec").as_bool() || w.has("via_id") || w.has("alias_mask") || w.has("byte_lane") ||
            w.has("bank_count") || w.has("bank_size") || widths.size() != 1 || widths[0].as_int() != 4)
            return reject("the media drive requires its 64-byte ARM60 register window");
        ++windows;
    }
    unsigned registers = 0;
    std::set<std::string> dma;
    for (const auto &rt : lock.at("routes").as_array()) {
        const auto &from = rt.at("from_id").as_string(), &to = rt.at("to_id").as_string();
        if (from != media_drive_id && to != media_drive_id) continue;
        const auto &kind = rt.at("kind").as_string(), &protocol = rt.at("protocol").as_string();
        if (to == media_drive_id && from == "3do.cpu_arm60" && kind == "register_bus" && protocol == "media20_mmio") {
            ++registers;
            continue;
        }
        const bool known = std::find(media_targets.begin(), media_targets.end(), to) != media_targets.end();
        if (from != media_drive_id || !known || kind != "memory_bus" || protocol != "media20_dma" ||
            !dma.insert(to).second) return reject("unexpected media drive route");
        const auto &bank = *instances.at(to);
        if (bank.at("disabled").as_bool() || bank.at("backend_kind").as_string() != "memory_bank")
            return reject("media drive DMA requires writable memory");
    }
    if (found == instances.end() || found->second->at("disabled").as_bool())
        return (!windows && !registers && dma.empty()) || reject("media drive wiring has no installed drive");
    if (abi.at("version").as_int() < 20 || found->second->at("backend_kind").as_string() != "media_drive" ||
        found->second->at("timing_model").as_string() != "bus_clocked" ||
        abi.at("media_base").as_u64() != media_base || abi.at("media_sector_bytes").as_u64() != media_sector_bytes ||
        abi.at("media_seek_ns").as_u64() != media_seek_ns || abi.at("media_sector_ns").as_u64() != media_sector_ns ||
        abi.at("media_save_ns").as_u64() != media_save_ns || windows != 1 || registers != 1)
        return reject("the media drive requires the complete v20 contract");
    const auto &order = abi.at("media_targets").as_array();
    if (!std::equal(order.begin(), order.end(), media_targets.begin(), media_targets.end(),
                    [](const JsonValue &v, const char *id) { return v.as_string() == id; }))
        return reject("media_targets must keep the v20 order");
    for (const char *id : media_targets)
        if (instances.count(id) && !instances.at(id)->at("disabled").as_bool() && !dma.count(id))
            return reject("an installed media target has no DMA route");
    return true;
}

// The analog controls are one more read-only word behind the ARM60's buttons.
// Behind them, v22 has a word that only takes writes, for a gamepad's motors.
bool validate_play_axes(ResolveReport &r, const JsonValue &lock) {
    const auto reject = [&](const char *message) {
        make_error(r, "invalid_play_axes", message, {"board.play_controls"});
        return false;
    };
    const auto &abi = lock.at("guest_abi");
    int axes = 0, motors = 0;
    for (const auto &w : lock.at("address_maps").as_array()) {
        if (w.at("target_id").as_string() != "board.play_controls" ||
            w.at("target_offset").as_u64() + w.at("size").as_u64() <= play_axes_offset) continue;
        const auto &widths = w.at("allowed_widths").as_array();
        const bool motor = w.at("target_offset").as_u64() == play_motors_offset;
        if (w.at("master_id").as_string() != "3do.cpu_arm60" ||
            w.at("base").as_u64() != (motor ? play_motors_base : play_axes_base) ||
            (!motor && w.at("target_offset").as_u64() != play_axes_offset) || w.at("size").as_u64() != 4 ||
            w.at("read").as_bool() == motor || w.at("write").as_bool() != motor || w.at("exec").as_bool() ||
            w.has("alias_mask") || w.has("byte_lane") || w.has("bank_count") || w.has("bank_size") ||
            widths.size() != 1 || widths[0].as_int() != 4)
            return reject("the analog controls need one read-only word at their v21 address, "
                          "and the motors one write-only word behind it");
        ++(motor ? motors : axes);
    }
    if (!abi.has("version")) return (axes <= 1 && motors <= 1) || reject("the analog controls have one window");
    const int version = static_cast<int>(abi.at("version").as_int());
    if (axes != (version >= 21) || (axes ? abi.at("arm60_play_axes").as_u64() != play_axes_base
                                         : abi.has("arm60_play_axes")))
        return reject("the analog controls belong to the v21 contract");
    if (motors != (version >= 22) || (motors ? abi.at("arm60_play_motors").as_u64() != play_motors_base ||
                                               abi.at("play_more_mask").as_u64() != play_more_buttons
                                             : abi.has("arm60_play_motors") || abi.has("play_more_mask")))
        return reject("the motors and four more buttons belong to the v22 contract");
    return true;
}

// The sample player keeps its channels in 64 blocks of 128 bytes and its
// common registers behind them. A board with a fixed guest ABI connects both,
// and the sound memory, to each processor that the ABI names.
bool validate_aica(ResolveReport &r, const JsonValue &lock,
                   const std::map<std::string, const JsonValue *> &instances) {
    const auto reject = [&](const char *message) {
        make_error(r, "invalid_aica", message, {aica_id});
        return false;
    };
    const auto &abi = lock.at("guest_abi");
    const auto version = abi.at("version").as_int();
    const auto channels = lock.at("output_contracts").at("audio").at("channels").as_int(1);
    if (channels != 1 && (channels != 2 || version < 21)) return reject("stereo output requires the v21 contract");
    for (const auto &[id, inst] : instances)
        if (inst->at("backend_kind").as_string() == "aica_sampler" && id != aica_id)
            return reject("the sample player backend requires the AICA socket");
    const auto chip = instances.find(aica_id), memory = instances.find(aica_memory_id);
    if (chip == instances.end() || chip->second->at("disabled").as_bool() ||
        chip->second->at("backend_kind").as_string() != "aica_sampler") return true;
    if (memory == instances.end() || memory->second->at("disabled").as_bool() ||
        memory->second->at("backend_kind").as_string() != "memory_bank" ||
        memory->second->at("usable_bytes").as_u64() != aica_memory_bytes)
        return reject("the sample player requires its complete 2 MiB sound memory");
    if (!abi.has("version")) return true;
    if (version < 21 || channels != 2 || abi.at("aica_channels").as_u64() != AicaSampler::channel_count ||
        abi.at("aica_common_offset").as_u64() != AicaSampler::common_base)
        return reject("the sample player requires the complete v21 contract");
    unsigned expected = 0, connected = 0;
    for (const auto &w : lock.at("address_maps").as_array())
        connected += w.at("target_id").as_string() == aica_id;
    for (const auto &port : aica_ports) {
        const auto &bases = abi.at("aica_bases").at(port.cpu);
        if (bases.at("registers").as_u64(1) != port.registers || bases.at("memory").as_u64(1) != port.memory)
            return reject("aica_bases must keep the v21 addresses");
        const auto cpu = instances.find(port.cpu);
        if (cpu == instances.end() || cpu->second->at("disabled").as_bool()) continue;
        const auto window = [&](const char *target, uint32_t base, uint32_t offset, uint32_t size) {
            const auto &windows = lock.at("address_maps").as_array();
            return 1 == std::count_if(windows.begin(), windows.end(), [&](const JsonValue &w) {
                return w.at("master_id").as_string() == port.cpu && w.at("target_id").as_string() == target &&
                       w.at("base").as_u64() == base && w.at("target_offset").as_u64() == offset &&
                       w.at("size").as_u64() == size && w.at("read").as_bool() && w.at("write").as_bool() &&
                       !w.has("alias_mask") && !w.has("byte_lane") && !w.has("via_id") &&
                       !w.has("bank_count") && !w.has("bank_size");
            });
        };
        if (!window(aica_id, port.registers, 0, AicaSampler::channel_bytes) ||
            !window(aica_id, port.registers + AicaSampler::common_base, AicaSampler::common_base,
                    AicaSampler::common_bytes) ||
            !window(aica_memory_id, port.memory, 0, aica_memory_bytes))
            return reject("each v21 port needs its channel, common and memory window");
        expected += 2;
    }
    return connected == expected || reject("unexpected AICA register window");
}

// The PS1's motion decoder and its DMA channels keep their places in the
// R3000A's address space, beside its own port to the GPU. The ARM60 reaches the
// same main memory, so one program can bring a film that the other decodes.
bool validate_ps1_mdec(ResolveReport &r, const JsonValue &lock,
                       const std::map<std::string, const JsonValue *> &instances) {
    const auto reject = [&](const char *message) {
        make_error(r, "invalid_ps1_mdec", message, {mdec_id, ps1_dma_id});
        return false;
    };
    const auto active = [&](const char *id, const char *backend) {
        const auto found = instances.find(id);
        return found != instances.end() && !found->second->at("disabled").as_bool() &&
               found->second->at("backend_kind").as_string() == backend;
    };
    for (const auto &[id, inst] : instances) {
        const auto &kind = inst->at("backend_kind").as_string();
        if ((kind == "ps1_mdec" && id != mdec_id) || (kind == "ps1_dma" && id != ps1_dma_id))
            return reject("the motion decoder and its DMA channels require their own sockets");
    }
    const bool decoder = active(mdec_id, "ps1_mdec");
    if (decoder != active(ps1_dma_id, "ps1_dma")) return reject("the motion decoder and its DMA channels need each other");
    if (!decoder) return true;

    const auto &abi = lock.at("guest_abi");
    const auto ram = instances.find(ps1_ram_id);
    if (abi.at("version").as_int() < 22 || abi.at("ps1_mdec_base").as_u64() != mdec_base ||
        abi.at("ps1_dma_base").as_u64() != ps1_dma_base || abi.at("ps1_gpu_local_base").as_u64() != ps1_gpu_port_base ||
        abi.at("arm60_ps1_ram_base").as_u64() != ps1_ram_arm60_base ||
        abi.at("mdec_macroblocks_per_second").as_u64() != mdec_macroblocks_per_second)
        return reject("the motion decoder requires the complete v22 contract");
    if (!active(ps1_cpu_id, "mips_r3000a") || !active("ps1.gpu", "ps1_gpu") || !active(ps1_ram_id, "memory_bank") ||
        ram->second->at("usable_bytes").as_u64() != ps1_ram_bytes)
        return reject("the motion decoder requires the R3000A, its GPU and its complete 2 MiB main memory");
    struct Window { const char *cpu, *target; uint32_t base, offset, size; std::vector<int64_t> widths; };
    const std::vector<Window> expected{
        {ps1_cpu_id, ps1_dma_id, ps1_dma_base, 0, 16 * Ps1Dma::kChannels, {4}},
        {ps1_cpu_id, ps1_dma_id, ps1_dma_base + ps1_dma_common, ps1_dma_common, 8, {4}},
        {ps1_cpu_id, mdec_id, mdec_base, 0, mdec_bytes, {4}},
        {ps1_cpu_id, "ps1.gpu", ps1_gpu_port_base, 0, 8, {4}},
        {"3do.cpu_arm60", ps1_ram_id, ps1_ram_arm60_base, 0, ps1_ram_bytes, {1, 2, 4}},
    };
    unsigned registers = 0;
    std::vector<unsigned> found(expected.size());
    for (const auto &w : lock.at("address_maps").as_array()) {
        const auto &cpu = w.at("master_id").as_string(), &target = w.at("target_id").as_string();
        registers += target == mdec_id || target == ps1_dma_id;
        const auto &widths = w.at("allowed_widths").as_array();
        for (size_t i = 0; i < expected.size(); ++i) {
            const auto &e = expected[i];
            found[i] += cpu == e.cpu && target == e.target && w.at("base").as_u64() == e.base &&
                        w.at("target_offset").as_u64() == e.offset && w.at("size").as_u64() == e.size &&
                        w.at("read").as_bool() && w.at("write").as_bool() && !w.at("exec").as_bool() &&
                        !w.at("wait_states").as_u64() && !w.has("alias_mask") && !w.has("byte_lane") &&
                        !w.has("via_id") && !w.has("bank_count") && !w.has("bank_size") &&
                        std::equal(widths.begin(), widths.end(), e.widths.begin(), e.widths.end(),
                                   [](const JsonValue &v, int64_t n) { return v.is_int() && v.as_int() == n; });
        }
    }
    if (registers != 3 || std::any_of(found.begin(), found.end(), [](unsigned n) { return n != 1; }))
        return reject("missing or unexpected window of the motion decoder");
    struct Route { const char *from, *to, *kind, *protocol; int width; };
    static constexpr Route wires[] = {
        {ps1_cpu_id, mdec_id, "register_bus", "ps1_mdec_mmio", 32},
        {ps1_cpu_id, ps1_dma_id, "register_bus", "ps1_dma_mmio", 32},
        {ps1_cpu_id, "ps1.gpu", "register_bus", "ps1_gp0_gp1", 32},
        {ps1_dma_id, ps1_ram_id, "memory_bus", "ps1_dma_blocks", 32},
        {ps1_dma_id, mdec_id, "register_bus", "ps1_dma_request", 32},
        {ps1_dma_id, "ps1.gpu", "register_bus", "ps1_dma_request", 32},
        {"3do.cpu_arm60", ps1_ram_id, "memory_bus", "arm60_ps1_ram", 32},
        {"ps1.gpu", "dreamcast.pvr2_clx2", "video_scanout", "rgb888_320x240_opaque", 16},
    };
    unsigned joined = 0;
    const auto &routes = lock.at("routes").as_array();
    for (const auto &rt : routes)
        for (const auto &end : {rt.at("from_id").as_string(), rt.at("to_id").as_string()})
            joined += end == mdec_id || end == ps1_dma_id;
    for (const auto &e : wires) {
        if (std::count_if(routes.begin(), routes.end(), [&](const JsonValue &rt) {
                return rt.at("from_id").as_string() == e.from && rt.at("to_id").as_string() == e.to &&
                       rt.at("kind").as_string() == e.kind && rt.at("protocol").as_string() == e.protocol &&
                       !rt.has("via_id") && rt.at("width_bits").as_int() == e.width && !rt.at("wait_states").as_int();
            }) != 1) return reject("missing or ambiguous route of the motion decoder");
    }
    if (joined != 6) return reject("unexpected route of the motion decoder");
    const auto &picture = lock.at("output_contracts").at("play_display").at("ps1_24bit");
    if (picture.at("device_id").as_string() != "ps1.gpu" || picture.at("memory_id").as_string() != "ps1.vram_1m" ||
        picture.at("format").as_string() != "RGB888" || picture.at("mode").as_string() != "opaque" ||
        picture.at("origin").as_string() != "gp1_display_start" || picture.at("before").as_string() != "dreamcast.pvr2_clx2" ||
        picture.at("width").as_int() != Ps1Gpu::kWidth || picture.at("height").as_int() != Ps1Gpu::kHeight ||
        picture.at("scale").as_int() != 2)
        return reject("the motion decoder requires the 24-bit picture of the PS1 GPU");
    return true;
}

// V12 uses two independent big-endian donor banks. A secondary sees the
// second 64 KiB page of its own primary, with the exchange at the end.
bool validate_auxiliary(ResolveReport &r, const JsonValue &lock,
                        const std::map<std::string, const JsonValue *> &instances) {
    const auto &abi = lock.at("guest_abi");
    const auto version = abi.at("version").as_int();
    const auto &windows = lock.at("address_maps").as_array();
    // validate_media_drive owns the drive's DMA routes. They reach memories
    // whose processor and scanout wiring is counted exactly below.
    JsonValue::Array routes = lock.at("routes").as_array();
    std::erase_if(routes, [](const JsonValue &rt) { return rt.at("from_id").as_string() == media_drive_id; });
    constexpr auto gte = "ps1.gte_cop2", mips = "ps1.cpu_r3000a";
    constexpr auto rsp = "n64.rsp", vr = "n64.cpu_vr4300", imem = "n64.rsp_imem_4k", dmem = "n64.rsp_dmem_4k";
    constexpr auto gpu = "jaguar.tom_gpu", host = "jaguar.cpu_m68000", local = "jaguar.tom_local_ram_4k";
    constexpr auto vdp = "sega32x.vdp_315_5781", fb0 = "sega32x.fb_dram_0_128k", fb1 = "sega32x.fb_dram_1_128k";
    constexpr auto vdp2 = "saturn.vdp2", bitmap = "saturn.vdp2_vram_512k";
    constexpr auto vdp1 = "saturn.vdp1", sprites = "saturn.vdp1_vram_512k", low = "saturn.work_ram_low_1m";
    const auto &screen = lock.at("output_contracts").at("play_display");
    // Two boards carry ABI 18. The published one adds PC Engine video and has
    // no raster bus. The other adds the raster bus that v19 inherits. Any
    // trace of that bus selects its full contract, so removing the base
    // address cannot turn a raster board into an unchecked one.
    const bool raster = version >= 19 || (version == 18 &&
        (abi.has("raster_base") || abi.has("raster_stride") ||
         std::any_of(instances.begin(), instances.end(), [](const auto &entry) {
             return entry.second->at("backend_kind").as_string().starts_with("raster_");
         })));
    for (const auto &[id, inst] : instances) {
        if (inst->at("backend_kind").as_string() == "ps1_gte" && (id != gte || version < 12)) {
            make_error(r, "invalid_gte", "COP2 requires the v12 PS1 GTE interface", {id});
            return false;
        }
        const auto &kind = inst->at("backend_kind").as_string();
        if (kind.starts_with("raster_")) {
            unsigned i = raster_slot(kind);
            if (version < 18 || i == raster_count || id != raster_sockets[i].id ||
                inst->at("role").as_string() != raster_sockets[i].role ||
                inst->at("timing_model").as_string() != "bus_clocked") {
                make_error(r, "invalid_raster_socket", "wrong v18 raster socket or ABI", {id});
                return false;
            }
        }
        if (kind == "saturn_vdp2" && (id != vdp2 || version < 17)) {
            make_error(r, "invalid_saturn_vdp2", "Saturn background requires its v17 socket", {id});
            return false;
        }
        if (kind == "saturn_vdp1" && (id != vdp1 || version < 15)) {
            make_error(r, "invalid_saturn_vdp1", "Saturn sprite scanout requires its v15 socket", {id});
            return false;
        }
        if (kind == "sega32x_vdp_direct" && (id != vdp || version < 14)) {
            make_error(r, "invalid_sega32x_vdp", "32X direct-color scanout requires its v14 socket", {id});
            return false;
        }
        if ((kind == "n64_rsp_scalar" && (id != rsp || version < 13)) ||
            (kind == "jaguar_gpu" && (id != gpu || version < 13))) {
            make_error(r, "invalid_local_processor", "local processor backend requires its v13 socket", {id});
            return false;
        }
    }
    const auto display_part = [&](const std::string &id) { return id == vdp || id == fb0 || id == fb1; };
    const auto display_windows = std::count_if(windows.begin(), windows.end(), [&](const JsonValue &w) {
        return display_part(w.at("master_id").as_string()) || display_part(w.at("target_id").as_string());
    });
    const auto display_routes = std::count_if(routes.begin(), routes.end(), [&](const JsonValue &rt) {
        return display_part(rt.at("from_id").as_string()) || display_part(rt.at("to_id").as_string());
    });
    if (version < 14 && (display_windows || display_routes || screen.has("sega32x_overlay") ||
        abi.has("sega32x_vdp_base") || abi.has("sega32x_fb0_base") || abi.has("sega32x_fb1_base") ||
        abi.has("sega32x_fb_size"))) {
        make_error(r, "invalid_sega32x_vdp", "32X video wiring requires the v14 display contract", {vdp});
        return false;
    }
    // Low work RAM is an independent bank. Older boards can lend it to
    // another CPU without installing a VDP1. Only the v15+ sprite ABI
    // reserves its exact pair of ARM apertures.
    const auto saturn_part = [&](const std::string &id) {
        return id == vdp1 || id == sprites || (version >= 15 && id == low);
    };
    const auto saturn_windows = std::count_if(windows.begin(), windows.end(), [&](const JsonValue &w) {
        return saturn_part(w.at("master_id").as_string()) || saturn_part(w.at("target_id").as_string());
    });
    const auto saturn_routes = std::count_if(routes.begin(), routes.end(), [&](const JsonValue &rt) {
        return saturn_part(rt.at("from_id").as_string()) || saturn_part(rt.at("to_id").as_string());
    });
    if (version < 15 && (saturn_windows || saturn_routes || screen.has("saturn_vdp1_overlay") ||
        abi.has("saturn_vdp1_base") || abi.has("saturn_vdp1_vram_base") || abi.has("saturn_low_base"))) {
        make_error(r, "invalid_saturn_vdp1", "Saturn sprite and low RAM wiring requires v15", {vdp1, low});
        return false;
    }
    const auto bg_part = [&](const std::string &id) { return id == vdp2 || id == bitmap; };
    const auto bg_windows = std::count_if(windows.begin(), windows.end(), [&](const JsonValue &w) {
        return bg_part(w.at("master_id").as_string()) || bg_part(w.at("target_id").as_string());
    });
    const auto bg_routes = std::count_if(routes.begin(), routes.end(), [&](const JsonValue &rt) {
        return bg_part(rt.at("from_id").as_string()) || bg_part(rt.at("to_id").as_string());
    });
    if (version < 17 && (bg_windows || bg_routes || screen.has("saturn_vdp2_background") ||
        abi.has("saturn_vdp2_base") || abi.has("saturn_vdp2_vram_base"))) {
        make_error(r, "invalid_saturn_vdp2", "Saturn background wiring requires v17", {vdp2, bitmap});
        return false;
    }
    if (version < 12 && !abi.has("sh2_secondary_base")) return true;
    const auto field = [](const JsonValue &obj, const char *key, int value) {
        return obj.at(key).is_int() && obj.at(key).as_int() == value;
    };
    const auto wire = [&](const std::string &from, const std::string &to, const char *kind,
                          const char *protocol, int bits) {
        const auto count = std::count_if(routes.begin(), routes.end(), [&](const JsonValue &item) {
            return item.at("from_id").as_string() == from && item.at("to_id").as_string() == to &&
                   item.at("kind").as_string() == kind && item.at("protocol").as_string() == protocol &&
                   !item.has("via_id") && field(item, "width_bits", bits) && field(item, "wait_states", 0);
        });
        if (count != 1) make_error(r, "invalid_route", "missing or ambiguous processor route", {from, to});
        return count == 1;
    };
    auto window = [&](const std::string &cpu, const std::string &target, int start, int offset,
                      int size, bool exec, bool write, std::initializer_list<int> widths) {
        const auto count = std::count_if(windows.begin(), windows.end(), [&](const JsonValue &w) {
            const auto &allowed = w.at("allowed_widths").as_array();
            return w.at("master_id").as_string() == cpu && w.at("target_id").as_string() == target &&
                   field(w, "base", start) && field(w, "target_offset", offset) && field(w, "size", size) &&
                   w.at("read").as_bool() && w.at("write").as_bool(!write) == write &&
                   w.at("exec").as_bool(!exec) == exec && field(w, "wait_states", 0) &&
                   !w.has("alias_mask") && !w.has("byte_lane") && !w.has("via_id") &&
                   !w.has("bank_count") && !w.has("bank_register") && !w.has("bank_size") &&
                   std::equal(allowed.begin(), allowed.end(), widths.begin(), widths.end(),
                              [](const JsonValue &v, int n) { return v.is_int() && v.as_int() == n; });
        });
        if (count != 1) make_error(r, "invalid_address_map", "invalid processor aperture", {cpu, target});
        return count == 1;
    };
    const auto active = [&](const std::string &id, const char *kind) {
        const auto found = instances.find(id);
        return found != instances.end() && !found->second->at("disabled").as_bool() &&
               found->second->at("backend_kind").as_string() == kind;
    };
    if (raster) {
        if (!field(abi, "raster_base", raster_base) || !field(abi, "raster_stride", raster_stride)) {
            make_error(r, "invalid_raster_layout", "expected the v18 raster bus");
            return false;
        }
        for (unsigned i = 0; i < raster_count; ++i) {
            const auto &device = raster_sockets[i];
            const std::string id = device.id;
            if (!instances.count(id)) continue; // Subsets include only requested sockets.
            auto maps = std::count_if(windows.begin(), windows.end(), [&](const auto &w) {
                return w.at("target_id").as_string() == id || w.at("master_id").as_string() == id;
            });
            auto paths = std::count_if(routes.begin(), routes.end(), [&](const auto &rt) {
                return rt.at("from_id").as_string() == id || rt.at("to_id").as_string() == id;
            });
            if (!active(id, device.kind) || maps != 2 || paths != (device.second ? 4 : 3)) {
                make_error(r, "invalid_raster_socket", "wrong device or route count", {id});
                return false;
            }
            for (auto cpu : {"3do.cpu_arm60", "snes.addon_st018"}) {
                if (!window(cpu, id, raster_base + i*raster_stride, 0, raster_stride, false, true, {4}) ||
                    !wire(cpu, id, "register_bus", "raster_le32", 32)) return false;
            }
            for (auto bank : {device.bank, device.second}) {
                if (!bank) continue;
                if (!active(bank, "memory_bank") || instances.at(bank)->at("read_only").as_bool()) {
                    make_error(r, "invalid_raster_memory", "expected writable local memory", {id, bank});
                    return false;
                }
                if (!wire(id, bank, "memory_bus", "raster_local", 32)) return false;
            }
        }
    }
    if (!active(gte, "ps1_gte") || !active(mips, "mips_r3000a") ||
        instances.at(gte)->at("parent_id").as_string() != mips ||
        instances.at(gte)->at("timing_model").as_string() != "command_driven" ||
        instances.at(gte)->at("role").as_string() != "sub_cpu" ||
        std::any_of(windows.begin(), windows.end(), [&](const JsonValue &w) {
            return w.at("master_id").as_string() == gte || w.at("target_id").as_string() == gte;
        })) {
        make_error(r, "invalid_gte", "GTE is an R3000A COP2 interface without a memory aperture", {mips, gte});
        return false;
    }
    if (!wire(mips, gte, "coprocessor", "mips_cop2", 32)) return false;
    constexpr int page = 0x10000, base = 0x06000000, exchange = 0x100;
    if (version < 12 || !field(abi, "sh2_secondary_base", base) || !field(abi, "sh2_secondary_offset", page) ||
        !field(abi, "sh2_secondary_size", page) || !field(abi, "sh2_exchange_size", exchange) ||
        !field(abi, "sh2_master_exchange", base + 2*page - exchange) ||
        !field(abi, "sh2_secondary_exchange", base + page - exchange)) {
        make_error(r, "invalid_sh2_pair", "invalid paired SH-2 exchange ABI");
        return false;
    }
    for (const std::string donor : {"sega32x", "saturn"}) {
        const auto primary = donor + ".cpu_sh2_master", secondary = donor + ".cpu_sh2_slave";
        const auto bank = donor == "saturn" ? "saturn.work_ram_high_1m" : "sega32x.sdram_256k";
        const int size = donor == "saturn" ? 1 << 20 : 256 << 10;
        if (!active(primary, "sh2_core") || !active(secondary, "sh2_core") || !active(bank, "memory_bank") ||
            instances.at(primary)->at("endianness").as_string() != "big" ||
            instances.at(secondary)->at("endianness").as_string() != "big" ||
            !field(*instances.at(secondary), "reset_vector_address", base)) {
            make_error(r, "invalid_sh2_pair", "missing SH-2 pair or shared donor bank", {primary, secondary, bank});
            return false;
        }
        if (!window(primary, bank, base, 0, size, true, true, {1, 2, 4}) ||
            !window(secondary, bank, base, page, page, true, true, {1, 2, 4}) ||
            !wire(primary, bank, "memory_bus", "sh2_shared_ram", 32) ||
            !wire(secondary, bank, "memory_bus", "sh2_shared_ram", 32)) return false;
    }
    if (version < 13 && !abi.has("rsp_imem_base") && !abi.has("jaguar_gpu_ram_base")) return true;
    if ((version < 13 || version > 22) || !field(abi, "rsp_imem_base", 0) || !field(abi, "rsp_dmem_base", 0x1000) ||
        !field(abi, "vr4300_sp_dmem", 0x04000000) || !field(abi, "vr4300_sp_status", 0x04040010) ||
        !field(abi, "jaguar_gpu_ram_base", 0xf03000) || !field(abi, "jaguar_gpu_regs", 0xf02100) ||
        !field(abi, "coprocessor_exchange_offset", 0xf00) ||
        !active(vr, "mips_vr4300") || !active(host, "m68000_moira") ||
        !active(rsp, "n64_rsp_scalar") || !active(gpu, "jaguar_gpu") ||
        !field(*instances.at(rsp), "reset_vector_address", 0) ||
        !field(*instances.at(gpu), "reset_vector_address", 0xf03000)) {
        make_error(r, "invalid_local_processor", "missing v13 auxiliary processor or address assignment", {rsp, gpu});
        return false;
    }
    for (auto id : {imem, dmem, local}) {
        if (!active(id, "memory_bank") || !field(*instances.at(id), "capacity_bytes", 4096) ||
            !field(*instances.at(id), "usable_bytes", 4096)) {
            make_error(r, "invalid_local_memory", "expected a complete 4 KiB local bank", {id});
            return false;
        }
    }
    for (auto id : {rsp, vr, gpu, host, imem, dmem, local}) {
        if (instances.at(id)->at("endianness").as_string() != "big") {
            make_error(r, "invalid_local_processor", "local processor links require big-endian devices", {id});
            return false;
        }
    }
    const auto local_windows = std::count_if(windows.begin(), windows.end(), [&](const JsonValue &w) {
        const auto &cpu = w.at("master_id").as_string();
        const auto &target = w.at("target_id").as_string();
        return cpu == gpu || cpu == rsp || target == gpu || target == rsp ||
               target == local || target == imem || target == dmem;
    });
    if (local_windows != 7) {
        make_error(r, "invalid_address_map", "unexpected local processor aperture count", {rsp, gpu});
        return false;
    }
    const bool local_valid = window(rsp, imem, 0, 0, 4096, true, false, {4}) &&
           window(rsp, dmem, 4096, 0, 4096, false, true, {1, 2, 4}) &&
           window(vr, dmem, 0x04000000, 0, 4096, false, true, {1, 2, 4}) &&
           window(vr, rsp, 0x04040010, 0, 4, false, true, {1, 4}) &&
           window(gpu, local, 0xf03000, 0, 4096, true, true, {1, 2, 4}) &&
           window(host, local, 0xf03000, 0, 4096, false, true, {1, 2, 4}) &&
           window(host, gpu, 0xf02100, 0, 32, false, true, {2, 4}) &&
           wire(rsp, imem, "memory_bus", "rsp_fetch", 32) &&
           wire(rsp, dmem, "memory_bus", "rsp_data", 32) &&
           wire(vr, dmem, "memory_bus", "vr4300_sp_dmem", 32) &&
           wire(vr, rsp, "register_bus", "vr4300_sp_status", 32) &&
           wire(gpu, local, "memory_bus", "tom_gpu_local", 32) &&
           wire(host, local, "memory_bus", "jaguar_m68k_gpu_ram", 16) &&
           wire(host, gpu, "register_bus", "jaguar_gpu_control", 16);
    if (!local_valid || version < 14) return local_valid;

    // V14 exposes two independent 128 KiB physical stores. The bridge accepts
    // individual or paired ARM words, and the VDP consumes 16-bit words.
    constexpr int fb_base = 0x09000000, bytes = 0x20000, regs = 0x09040000;
    if (!active(vdp, "sega32x_vdp_direct") || instances.at(vdp)->at("role").as_string() != "video" ||
        instances.at(vdp)->at("endianness").as_string() != "big" ||
        !field(*instances.at(vdp), "bus_width_bits", 16) ||
        !field(abi, "sega32x_fb0_base", fb_base) || !field(abi, "sega32x_fb1_base", fb_base + bytes) ||
        !field(abi, "sega32x_fb_size", bytes) || !field(abi, "sega32x_vdp_base", regs)) {
        make_error(r, "invalid_sega32x_vdp", "invalid 32X video aperture or device", {vdp});
        return false;
    }
    if (display_windows != 6) {
        make_error(r, "invalid_address_map", "32X requires two sets of three ARM windows", {vdp, fb0, fb1});
        return false;
    }
    if (display_routes != 9) {
        make_error(r, "invalid_route", "unexpected 32X display wiring", {vdp, fb0, fb1});
        return false;
    }
    for (auto cpu : {"3do.cpu_arm60", "snes.addon_st018"}) {
        if (!active(cpu, "cpu_arm32") || instances.at(cpu)->at("endianness").as_string() != "little") {
            make_error(r, "invalid_sega32x_vdp", "32X word bridge requires a little-endian ARM master", {cpu});
            return false;
        }
        if (!window(cpu, fb0, fb_base, 0, bytes, false, true, {2, 4}) ||
            !window(cpu, fb1, fb_base + bytes, 0, bytes, false, true, {2, 4}) ||
            !window(cpu, vdp, regs, 0, 0x20, false, true, {2}) ||
            !wire(cpu, fb0, "memory_bus", "sega32x_le_words", 32) ||
            !wire(cpu, fb1, "memory_bus", "sega32x_le_words", 32) ||
            !wire(cpu, vdp, "register_bus", "sega32x_vdp_mmio", 16)) return false;
    }
    const auto &modes = lock.at("display_modes").as_array();
    for (auto bank : {fb0, fb1}) {
        if (!active(bank, "memory_bank") || instances.at(bank)->at("role").as_string() != "vram" ||
            instances.at(bank)->at("endianness").as_string() != "big" ||
            !field(*instances.at(bank), "capacity_bytes", bytes) ||
            !field(*instances.at(bank), "usable_bytes", bytes) || !field(*instances.at(bank), "bus_width_bits", 16)) {
            make_error(r, "invalid_sega32x_vram", "32X scanout requires two 128 KiB VRAM banks", {bank});
            return false;
        }
        if (!wire(vdp, bank, "memory_bus", "sega32x_direct_words", 16)) return false;
        if (std::count_if(modes.begin(), modes.end(), [&](const JsonValue &m) {
                return m.at("device_id").as_string() == vdp && m.at("memory_id").as_string() == bank &&
                       field(m, "width", 128) && field(m, "height", 28) && field(m, "bpp", 16) &&
                       field(m, "overhead_bytes", 512);
            }) != 1) {
            make_error(r, "invalid_display_mode", "missing 32X window or line table", {vdp, bank});
            return false;
        }
    }
    const auto &layer = screen.at("sega32x_overlay");
    const auto &stores = layer.at("memory_ids").as_array();
    if (layer.at("device_id").as_string() != vdp || stores.size() != 2 ||
        stores[0].as_string() != fb0 || stores[1].as_string() != fb1 ||
        !field(layer, "width", 128) || !field(layer, "height", 28) || !field(layer, "scale", 2) ||
        layer.at("format").as_string() != "BGR555" || layer.at("origin").as_string() != "line_table" ||
        layer.at("mode").as_string() != "color_key_priority") {
        make_error(r, "invalid_display_mode", "invalid keyed 32X layer for PVR2", {vdp});
        return false;
    }
    if (!wire(vdp, "dreamcast.pvr2_clx2", "video_scanout", "sega32x_bgr555_overlay", 16)) return false;
    if (version < 15) return true;

    // V15 keeps the VDP1 command/texture bank independent of its two internal
    // framebuffers. Both ARM masters see the same little-endian word bridge.
    constexpr int command_base = 0x0a000000, vdp1_regs = 0x0a080000, low_base = 0x0b000000;
    if (!active(vdp1, "saturn_vdp1") || instances.at(vdp1)->at("role").as_string() != "gpu" ||
        instances.at(vdp1)->at("endianness").as_string() != "big" ||
        !field(*instances.at(vdp1), "bus_width_bits", 16) ||
        !field(abi, "saturn_vdp1_vram_base", command_base) || !field(abi, "saturn_vdp1_base", vdp1_regs) ||
        !field(abi, "saturn_low_base", low_base)) {
        make_error(r, "invalid_saturn_vdp1", "invalid VDP1 device or Saturn apertures", {vdp1, sprites, low});
        return false;
    }
    for (const std::string bank : {sprites, low}) {
        const int capacity = bank == sprites ? 512 << 10 : 1 << 20;
        if (!active(bank, "memory_bank") ||
            instances.at(bank)->at("role").as_string() != (bank == sprites ? "vram" : "memory") ||
            instances.at(bank)->at("endianness").as_string() != "big" ||
            !field(*instances.at(bank), "capacity_bytes", capacity) ||
            !field(*instances.at(bank), "usable_bytes", capacity) || !field(*instances.at(bank), "bus_width_bits", 16)) {
            make_error(r, "invalid_saturn_memory", "invalid VDP1 VRAM or low work RAM", {bank});
            return false;
        }
    }
    if (saturn_windows != 6) {
        make_error(r, "invalid_address_map", "VDP1 and low RAM require two sets of three windows", {vdp1, sprites, low});
        return false;
    }
    if (saturn_routes != (raster && instances.count("saturn.scu") ? 9 : 8)) {
        make_error(r, "invalid_route", "unexpected VDP1 or low RAM wiring", {vdp1, sprites, low});
        return false;
    }
    for (auto cpu : {"3do.cpu_arm60", "snes.addon_st018"}) {
        if (!window(cpu, sprites, command_base, 0, 512 << 10, false, true, {2, 4}) ||
            !window(cpu, vdp1, vdp1_regs, 0, 0x40, false, true, {2}) ||
            !window(cpu, low, low_base, 0, 1 << 20, false, true, {1, 2, 4}) ||
            !wire(cpu, sprites, "memory_bus", "saturn_vdp1_le_words", 32) ||
            !wire(cpu, vdp1, "register_bus", "saturn_vdp1_mmio", 16) ||
            !wire(cpu, low, "memory_bus", "saturn_low_le", 32)) return false;
    }
    const auto &saturn_layer = screen.at("saturn_vdp1_overlay");
    if (saturn_layer.at("device_id").as_string() != vdp1 ||
        saturn_layer.at("command_memory_id").as_string() != sprites ||
        !field(saturn_layer, "width", 512) || !field(saturn_layer, "height", 256) ||
        !field(saturn_layer, "scale", 1) || !field(saturn_layer, "internal_buffers", 2) ||
        saturn_layer.at("format").as_string() != "BGR555" ||
        saturn_layer.at("origin").as_string() != "board_registers" ||
        saturn_layer.at("mode").as_string() != "color_key_blend" ||
        std::any_of(modes.begin(), modes.end(), [&](const JsonValue &mode) {
            return mode.at("device_id").as_string() == vdp1 || saturn_part(mode.at("memory_id").as_string());
        })) {
        make_error(r, "invalid_display_mode", "invalid VDP1 internal layer for PVR2", {vdp1});
        return false;
    }
    if (!wire(vdp1, sprites, "memory_bus", "saturn_vdp1_words", 16) ||
        !wire(vdp1, "dreamcast.pvr2_clx2", "video_scanout", "saturn_vdp1_bgr555_overlay", 16)) return false;
    if (version < 17) return true;

    constexpr int bg_base = 0x11000000, bg_regs = 0x11080000;
    if (!active(vdp2, "saturn_vdp2") || instances.at(vdp2)->at("role").as_string() != "video" ||
        instances.at(vdp2)->at("endianness").as_string() != "big" ||
        !field(*instances.at(vdp2), "bus_width_bits", 16) ||
        !field(abi, "saturn_vdp2_vram_base", bg_base) || !field(abi, "saturn_vdp2_base", bg_regs)) {
        make_error(r, "invalid_saturn_vdp2", "invalid VDP2 device or background apertures", {vdp2, bitmap});
        return false;
    }
    if (!active(bitmap, "memory_bank") || instances.at(bitmap)->at("role").as_string() != "vram" ||
        instances.at(bitmap)->at("endianness").as_string() != "big" ||
        !field(*instances.at(bitmap), "bus_width_bits", 16) ||
        !field(*instances.at(bitmap), "capacity_bytes", 512 << 10) ||
        !field(*instances.at(bitmap), "usable_bytes", 512 << 10)) {
        make_error(r, "invalid_saturn_memory", "invalid VDP2 bitmap VRAM", {bitmap});
        return false;
    }
    if (bg_windows != 4 || bg_routes != 6) {
        make_error(r, bg_windows != 4 ? "invalid_address_map" : "invalid_route",
                   "unexpected VDP2 wiring", {vdp2, bitmap});
        return false;
    }
    for (auto cpu : {"3do.cpu_arm60", "snes.addon_st018"}) {
        if (!window(cpu, bitmap, bg_base, 0, 512 << 10, false, true, {2, 4}) ||
            !window(cpu, vdp2, bg_regs, 0, 8, false, true, {2}) ||
            !wire(cpu, bitmap, "memory_bus", "saturn_vdp2_le_words", 32) ||
            !wire(cpu, vdp2, "register_bus", "saturn_vdp2_mmio", 16)) return false;
    }
    const auto &bg = screen.at("saturn_vdp2_background");
    if (bg.at("device_id").as_string() != vdp2 || bg.at("memory_id").as_string() != bitmap ||
        bg.at("format").as_string() != "BGR555" || bg.at("mode").as_string() != "bit15_opaque" ||
        bg.at("origin").as_string() != "board_scroll" || bg.at("before").as_string() != "ps1.gpu" ||
        !field(bg, "width", 1024) || !field(bg, "height", 256) || !field(bg, "visible_width", 640) ||
        std::any_of(modes.begin(), modes.end(), [&](const JsonValue &mode) {
            return bg_part(mode.at("device_id").as_string()) || bg_part(mode.at("memory_id").as_string());
        })) {
        make_error(r, "invalid_display_mode", "invalid VDP2 background for PVR2", {vdp2});
        return false;
    }
    return wire(vdp2, bitmap, "memory_bus", "saturn_vdp2_words", 16) &&
           wire(vdp2, "dreamcast.pvr2_clx2", "video_scanout", "saturn_vdp2_bgr555_background", 16);
}

} // namespace

ResolveReport validate_board_lock(const JsonValue &lock_doc, bool verify_hash) {
    ResolveReport r;
    if (!lock_doc.is_object()) {
        make_error(r, "malformed_lock", "lock document must be a JSON object");
        return r;
    }
    if (lock_doc.at("schema_version").as_string() != "boothush.board_lock.v1") {
        make_error(r, "malformed_lock", "expected schema_version 'boothush.board_lock.v1'");
        return r;
    }
    const std::string computed_hash = compute_lock_sha256(lock_doc);
    if (verify_hash) {
        const std::string declared = lock_doc.at("lock_sha256").as_string();
        if (declared.empty() || declared != computed_hash) {
            make_error(r, "lock_hash_mismatch",
                       "lock_sha256 does not match canonical lock contents (expected " + computed_hash + ")",
                       {}, {"Re-run --board-resolve to regenerate canonical lock_sha256"});
            return r;
        }
    }

    // 1. Index all instances and check for duplicate IDs.
    std::map<std::string, const JsonValue *> instances;
    const auto &inst_arr = lock_doc.at("instances").as_array();
    if (inst_arr.empty()) {
        make_error(r, "empty_board", "board contains zero instances");
        return r;
    }
    for (const auto &inst : inst_arr) {
        const std::string id = inst.at("instance_id").as_string();
        if (id.empty()) {
            make_error(r, "malformed_instance", "instance missing non-empty instance_id");
            return r;
        }
        if (instances.count(id)) {
            make_error(r, "duplicate_instance_id", "duplicate hardware instance_id: " + id, {id},
                       {"Assign a distinct stable instance_id to every installed physical part"});
            return r;
        }
        const auto &role = inst.at("role").as_string();
        if (!inst.at("disabled").as_bool() && is_cpu_role(role) &&
            (!unsigned_field(inst, "clock_hz", UINT32_MAX, true) || inst.at("clock_hz").as_u64() == 0)) {
            make_error(r, "invalid_clock", "processor requires a positive 32-bit clock_hz", {id});
            return r;
        }
        if (is_memory_role(role) || inst.at("backend_kind").as_string() == "memory_bank" ||
            inst.at("backend_kind").as_string() == "memory_rom") {
            const uint64_t cap = inst.at("capacity_bytes").as_u64();
            if (!unsigned_field(inst, "capacity_bytes", INT64_MAX, true) ||
                !unsigned_field(inst, "usable_bytes", cap) ||
                (!inst.at("disabled").as_bool() && inst.at("usable_bytes").as_u64(cap) == 0)) {
                make_error(r, "invalid_memory_cap", "invalid installed or usable memory capacity", {id});
                return r;
            }
        }
        instances[id] = &inst;
    }

    // 2. Boot CPU and reset/toolchain validation.
    const std::string boot_cpu = lock_doc.at("boot_cpu").as_string();
    if (boot_cpu.empty() || !instances.count(boot_cpu)) {
        make_error(r, "invalid_boot_cpu", "boot_cpu '" + boot_cpu + "' is not installed on the board",
                   {boot_cpu}, {"Select an installed programmable CPU as boot_cpu"});
        return r;
    }
    const JsonValue *boot_inst = instances[boot_cpu];
    if (boot_inst->at("disabled").as_bool() || !is_cpu_role(boot_inst->at("role").as_string())) {
        make_error(r, "invalid_boot_cpu", "boot_cpu '" + boot_cpu + "' is not a programmable CPU (role=" +
                   boot_inst->at("role").as_string() + ")",
                   {boot_cpu}, {"Choose a programmable processor such as genesis.cpu_m68000"});
        return r;
    }
    if (boot_inst->at("toolchain_contract").as_string().empty()) {
        make_error(r, "invalid_boot_toolchain",
                   "boot_cpu '" + boot_cpu + "' has no valid reset code/toolchain contract",
                   {boot_cpu, "toolchain_contract"},
                   {"Provide a verified toolchain_contract or select a supported boot CPU"});
        return r;
    }

    // 3. Collect explicit exclusions and routes for dependency validation.
    std::set<std::string> excluded;
    for (const auto &ex : lock_doc.at("excluded_instances").as_array()) {
        excluded.insert(ex.as_string());
    }

    // Check required companion dependencies.
    std::set<std::string> active_alternate_interfaces;
    const auto &routes = lock_doc.at("routes").as_array();
    for (const auto &rt : routes) {
        const std::string alt = rt.at("alternate_interface").as_string();
        if (!alt.empty()) {
            active_alternate_interfaces.insert(rt.at("to_id").as_string() + ":" + alt);
        }
    }

    for (const auto &[id, inst] : instances) {
        if (inst->at("disabled").as_bool(false)) continue;
        for (const auto &req : inst->at("requires").as_array()) {
            const std::string req_id = req.as_string();
            bool satisfied = instances.count(req_id) && !instances[req_id]->at("disabled").as_bool(false);
            if (!satisfied) {
                // Check if an explicit alternate interface waives this companion (e.g. direct_rdp without RSP).
                bool waived = false;
                for (const auto &alt_rule : inst->at("alternate_interfaces").as_array()) {
                    if (alt_rule.at("waives").as_string() == req_id) {
                        std::string key = id + ":" + alt_rule.at("name").as_string();
                        if (active_alternate_interfaces.count(key)) {
                            waived = true;
                            r.diagnostics.push_back("Alternate interface '" + alt_rule.at("name").as_string() +
                                                    "' active on " + id + " (waives " + req_id + ")");
                            break;
                        }
                    }
                }
                if (!waived) {
                    std::string why = excluded.count(req_id) ? "explicitly excluded" : "not installed or disabled";
                    make_error(r, "missing_dependency",
                               "device '" + id + "' requires '" + req_id + "' which is " + why,
                               {id, "requires", req_id},
                               {"Include '" + req_id + "' in the board selection or declare an explicit supported alternate interface"});
                    return r;
                }
            }
        }
    }

    if (!validate_player_io(r, lock_doc, instances) || !validate_play_video(r, lock_doc, instances) ||
        !validate_auxiliary(r, lock_doc, instances) || !validate_media_drive(r, lock_doc, instances) ||
        !validate_play_axes(r, lock_doc) || !validate_aica(r, lock_doc, instances) ||
        !validate_ps1_mdec(r, lock_doc, instances)) return r;

    // A capped bank must never invalidate the backing pointers used by a cartridge.
    for (const auto &b : CartridgeBus::stores) {
        if (!instances.count(b.device) || instances.at(b.device)->at("disabled").as_bool()) continue;
        const auto it = instances.find(b.id);
        if (it == instances.end() || it->second->at("disabled").as_bool() ||
            it->second->at("backend_kind").as_string() != (b.rom ? "memory_rom" : "memory_bank") ||
            it->second->at("usable_bytes").as_u64() != b.bytes) {
            make_error(r, "invalid_cartridge_bank", "incompatible cartridge storage", {b.device, b.id});
            return r;
        }
    }
    // 4. Validate routes: endpoints exist, no wiring cycle in helper/bridge chains, check direct_rdp producer.
    std::map<std::string, std::vector<std::string>> helper_graph;
    for (const auto &rt : routes) {
        const std::string rid = rt.at("route_id").as_string();
        const std::string from = rt.at("from_id").as_string();
        const std::string to = rt.at("to_id").as_string();
        const std::string via = rt.at("via_id").as_string();
        if (!instances.count(from) || instances[from]->at("disabled").as_bool(false)) {
            make_error(r, "invalid_route", "route '" + rid + "' source '" + from + "' is missing or disabled",
                       {rid, from}, {"Restore source device or remove route"});
            return r;
        }
        if (!instances.count(to) || instances[to]->at("disabled").as_bool(false)) {
            make_error(r, "invalid_route", "route '" + rid + "' destination '" + to + "' is missing or disabled",
                       {rid, to}, {"Restore destination device or add a valid replacement route"});
            return r;
        }
        if (!via.empty() && (!instances.count(via) || instances[via]->at("disabled").as_bool(false))) {
            make_error(r, "missing_route_controller",
                       "route '" + rid + "' controller/bridge '" + via + "' is missing or disabled",
                       {from, via, to}, {"Install the required memory controller or bridge helper '" + via + "'"});
            return r;
        }
        // Check for explicit RSP command route when RSP is missing.
        if (rt.at("protocol").as_string() == "rsp_display_list" && !instances.count("n64.rsp")) {
            make_error(r, "missing_rsp_for_display_list",
                       "route '" + rid + "' uses protocol 'rsp_display_list' but 'n64.rsp' is excluded",
                       {from, rid, "n64.rsp", to},
                       {"Re-enable n64.rsp or select explicit alternate_interface 'direct_rdp' with low-level RDP commands"});
            return r;
        }
        if (is_helper_role(instances[from]->at("role").as_string()) &&
            is_helper_role(instances[to]->at("role").as_string())) {
            helper_graph[from].push_back(to);
        }
        if (!via.empty() && is_helper_role(instances[via]->at("role").as_string())) {
            if (is_helper_role(instances[from]->at("role").as_string())) helper_graph[from].push_back(via);
            if (is_helper_role(instances[to]->at("role").as_string())) helper_graph[via].push_back(to);
        }
    }

    // Cycle detection (DFS 3-color) on helper wiring graph.
    std::map<std::string, int> color; // 0=unvisited, 1=visiting, 2=done
    std::vector<std::string> stack;
    auto dfs = [&](auto &self, const std::string &u) -> bool {
        color[u] = 1;
        stack.push_back(u);
        for (const auto &v : helper_graph[u]) {
            if (color[v] == 1) {
                std::vector<std::string> cycle;
                auto it = std::find(stack.begin(), stack.end(), v);
                cycle.insert(cycle.end(), it, stack.end());
                cycle.push_back(v);
                make_error(r, "wiring_cycle", "detected combinational/bridge wiring cycle involving '" + v + "'",
                           cycle, {"Break the cyclic helper route into a DAG with explicit endpoints"});
                return false;
            }
            if (color[v] == 0 && !self(self, v)) return false;
        }
        stack.pop_back();
        color[u] = 2;
        return true;
    };
    for (const auto &[u, _] : helper_graph) {
        if (color[u] == 0 && !dfs(dfs, u)) return r;
    }

    // 5. Validate address maps per master: valid targets, cap bounds, no illegal overlaps, boot CPU reset coverage.
    struct Range {
        uint64_t base;
        uint64_t end;
        std::string target;
        bool exec;
        bool write;
    };
    std::map<std::string, std::vector<Range>> master_ranges;
    const auto &addr_maps = lock_doc.at("address_maps").as_array();
    for (const auto &entry : addr_maps) {
        const std::string master = entry.at("master_id").as_string();
        const std::string target = entry.at("target_id").as_string();
        const std::string via = entry.at("via_id").as_string();
        uint64_t base = entry.at("base").as_u64();
        uint64_t size = entry.at("size").as_u64();
        uint64_t target_offset = entry.at("target_offset").as_u64(0);
        if (!instances.count(master) || instances[master]->at("disabled").as_bool(false)) {
            make_error(r, "invalid_address_map", "address map references missing/disabled master '" + master + "'",
                       {master});
            return r;
        }
        if (!instances.count(target) || instances[target]->at("disabled").as_bool(false)) {
            make_error(r, "stranded_master",
                       "master '" + master + "' maps missing or disabled target '" + target + "'",
                       {master, target}, {"Restore target memory/device or route master to a valid replacement bank"});
            return r;
        }
        if (!via.empty() && (!instances.count(via) || instances[via]->at("disabled").as_bool(false))) {
            make_error(r, "missing_route_controller",
                       "master '" + master + "' window to '" + target + "' requires missing controller '" + via + "'",
                       {master, via, target}, {"Add controller '" + via + "' to the board helpers"});
            return r;
        }
        if (!unsigned_field(entry, "base", UINT32_MAX, true) ||
            !unsigned_field(entry, "size", (1ULL << 32) - base, true) || !size ||
            !unsigned_field(entry, "target_offset", UINT32_MAX) ||
            !unsigned_field(entry, "bank_count", UINT32_MAX) ||
            !unsigned_field(entry, "bank_size", UINT32_MAX) ||
            !unsigned_field(entry, "bank_register", UINT32_MAX) ||
            !unsigned_field(entry, "alias_mask", UINT32_MAX) ||
            !unsigned_field(entry, "wait_states", UINT16_MAX)) {
            make_error(r, "invalid_address_map", "invalid bus range or timing on master '" + master + "'", {master, target});
            return r;
        }
        const JsonValue *tinst = instances[target];
        for (const auto &s : CartridgeBus::sockets_) {
            const auto &widths = entry.at("allowed_widths").as_array();
            if (target != s.id && tinst->at("backend_kind").as_string() != s.backend) continue;
            if (target != s.id || tinst->at("backend_kind").as_string() != s.backend ||
                widths.size() != 1 || widths[0].as_int() != 1 ||
                target_offset + size > s.span || entry.has("alias_mask") || entry.has("bank_count") ||
                entry.has("bank_register") || entry.has("bank_size")) {
                make_error(r, "invalid_address_map", "invalid cartridge socket or byte aperture", {master, target});
                return r;
            }
        }
        if (entry.has("allowed_widths")) {
            const auto &widths = entry.at("allowed_widths").as_array();
            if (widths.empty() || std::any_of(widths.begin(), widths.end(), [](const JsonValue &v) {
                    return !v.is_int() || (v.as_int() != 1 && v.as_int() != 2 && v.as_int() != 4);
                })) {
                make_error(r, "invalid_address_map", "allowed_widths must contain byte widths 1, 2 or 4", {master, target});
                return r;
            }
        }
        if (entry.has("byte_lane") && entry.at("byte_lane").as_string() != "odd" &&
            entry.at("byte_lane").as_string() != "even") {
            make_error(r, "invalid_address_map", "invalid byte_lane", {master, target});
            return r;
        }
        if (entry.has("register_layout")) {
            static const std::set<std::string> layouts = {"console_dsp_audio", "helper_bank_selector",
                "addon_svp", "addon_dsp1", "addon_cx4", "addon_sdd1", "addon_spc7110"};
            if (entry.at("register_layout").as_string() != "master-endian-v1" ||
                !layouts.count(tinst->at("backend_kind").as_string())) {
                make_error(r, "invalid_address_map", "unsupported register_layout for mapped device", {master, target});
                return r;
            }
        }
        if (is_memory_role(tinst->at("role").as_string())) {
            uint64_t usable = tinst->at("usable_bytes").as_u64(tinst->at("capacity_bytes").as_u64(0));
            uint64_t bank_count = entry.at("bank_count").as_u64(0);
            uint64_t bank_size = entry.at("bank_size").as_u64(0);
            uint64_t alias_mask = entry.at("alias_mask").as_u64(0);
            if (entry.has("bank_count") || entry.has("bank_size")) {
                if (!bank_count || bank_size < size || alias_mask || via.empty() ||
                    instances[via]->at("backend_kind").as_string() != "helper_bank_selector") {
                    make_error(r, "invalid_address_map", "banked window needs a selector and non-overlapping pages", {master, target});
                    return r;
                }
                if (target_offset > usable || bank_count > (usable - target_offset) / bank_size) {
                    make_error(r, "memory_cap_exceeded",
                               "banked window on '" + master + "' exceeds usable bytes (" +
                                   std::to_string(usable) + ") of '" + target + "'",
                               {master, target}, {"Reduce bank_count or increase usable_bytes within physical capacity"});
                    return r;
                }
            } else {
                uint64_t effective_span = (alias_mask > 0 && alias_mask + 1 < size) ? (alias_mask + 1) : size;
                if (target_offset > usable || effective_span > usable - target_offset) {
                    make_error(r, "memory_cap_exceeded",
                               "window [" + std::to_string(base) + ",+" + std::to_string(size) + ") on '" +
                                   master + "' exceeds usable bytes (" + std::to_string(usable) + ") of '" + target + "'",
                               {master, target}, {"Adjust window size/offset or select a larger memory bank"});
                    return r;
                }
            }
        }
        Range cur{base, base + size, target, entry.at("exec").as_bool(false), entry.at("write").as_bool(false)};
        for (const auto &prev : master_ranges[master]) {
            if (cur.base < prev.end && prev.base < cur.end) {
                make_error(r, "address_overlap",
                           "address overlap on master '" + master + "' between '" + prev.target + "' and '" +
                               cur.target + "'",
                           {master, prev.target, cur.target},
                           {"Assign non-overlapping address ranges per master"});
                return r;
            }
        }
        master_ranges[master].push_back(cur);
    }

    // Check that every active master that declares requires_work_ram has at least one writable memory window.
    for (const auto &[id, inst] : instances) {
        if (inst->at("disabled").as_bool(false)) continue;
        if (inst->at("requires_writable_ram").as_bool(false)) {
            bool has_ram = false;
            for (const auto &rng : master_ranges[id]) {
                if (rng.write && is_memory_role(instances[rng.target]->at("role").as_string())) {
                    has_ram = true;
                    break;
                }
            }
            if (!has_ram) {
                make_error(r, "stranded_master",
                           "master '" + id + "' has no writable memory route (stock RAM disabled without valid transplant)",
                           {id}, {"Route '" + id + "' to a valid writable RAM bank"});
                return r;
            }
        }
    }

    // Check boot CPU has executable boot region covering its reset vector address.
    uint64_t reset_vec = boot_inst->at("reset_vector_address").as_u64(0);
    bool boot_covered = false;
    for (const auto &rng : master_ranges[boot_cpu]) {
        if (rng.exec && reset_vec >= rng.base && reset_vec < rng.end) {
            boot_covered = true;
            break;
        }
    }
    if (!boot_covered) {
        make_error(r, "unmapped_boot_vector",
                   "boot_cpu '" + boot_cpu + "' reset vector address " + std::to_string(reset_vec) +
                       " is not mapped to an executable region",
                   {boot_cpu}, {"Map an executable boot ROM covering the boot CPU reset vector"});
        return r;
    }

    // 6. Display buffer fit validation (e.g. N64 + 32X 128 KiB framebuffer check).
    for (const auto &dm : lock_doc.at("display_modes").as_array()) {
        const std::string dev = dm.at("device_id").as_string();
        const std::string mem = dm.at("memory_id").as_string();
        const std::string mode_name = dm.at("mode_name").as_string();
        const std::string tia_mode = dm.at("tia_mode").as_string();
        if (tia_mode == "cosmetic_filter") {
            make_error(r, "cosmetic_filter_not_hardware",
                       "display mode '" + mode_name + "' on '" + dev +
                           "' is a cosmetic filter, not real timed TIA hardware output",
                       {dev, mode_name},
                       {"Use timed_tia_writes with guest-controlled scanline sync for hardware TIA credit"});
            return r;
        }
        if (!mem.empty()) {
            if (!instances.count(mem) || instances[mem]->at("disabled").as_bool(false)) {
                make_error(r, "missing_display_memory",
                           "display mode '" + mode_name + "' references missing memory '" + mem + "'",
                           {dev, mem});
                return r;
            }
            uint64_t w = dm.at("width").as_u64(0);
            uint64_t h = dm.at("height").as_u64(0);
            uint64_t bpp = dm.at("bpp").as_u64(0);
            uint64_t overhead = dm.at("overhead_bytes").as_u64(0);
            if (!unsigned_field(dm, "width", UINT32_MAX, true) || !w ||
                !unsigned_field(dm, "height", UINT32_MAX, true) || !h ||
                !unsigned_field(dm, "bpp", UINT32_MAX, true) || !bpp ||
                !unsigned_field(dm, "overhead_bytes", INT64_MAX)) {
                make_error(r, "invalid_display_mode", "invalid framebuffer dimensions or overhead", {dev, mem});
                return r;
            }
            const __uint128_t required = (static_cast<__uint128_t>(w) * h * bpp + 7) / 8 + overhead;
            if (required > UINT64_MAX) {
                make_error(r, "framebuffer_exceeds_bank", "framebuffer byte count overflows", {dev, mem});
                return r;
            }
            const uint64_t needed = static_cast<uint64_t>(required);
            uint64_t usable = instances[mem]->at("usable_bytes").as_u64(
                instances[mem]->at("capacity_bytes").as_u64(0));
            if (needed > usable) {
                make_error(r, "framebuffer_exceeds_bank",
                           "display mode '" + mode_name + "' requires " + std::to_string(needed) +
                               " bytes (" + std::to_string(w) + "x" + std::to_string(h) + "x" +
                               std::to_string(bpp) + "bpp + " + std::to_string(overhead) +
                               "B overhead), exceeding bank '" + mem + "' usable capacity (" +
                               std::to_string(usable) + " bytes)",
                           {dev, mem},
                           {"Choose a feasible packed format (e.g. 320x224x8bpp + 512B line table = 72192B <= 131072B) or select a larger VRAM bank"});
                return r;
            }
        }
    }

    // 7. Compute resolved-vs-supported summary counts.
    int total_instances = 0, total_chips = 0, total_cpus = 0, total_audio = 0, total_memory = 0,
        total_display = 0, total_helpers = 0;
    int impl_instances = 0, impl_cpus = 0, impl_audio = 0, impl_memory = 0, impl_display = 0, impl_helpers = 0;
    int unresolved_physical_memory = 0;
    JsonValue::Array unsupported_ids;
    JsonValue::Array supported_ids;

    for (const auto &[id, inst] : instances) {
        if (inst->at("disabled").as_bool(false)) continue;
        ++total_instances;
        const std::string role = inst->at("role").as_string();
        const std::string bk = inst->at("backend_kind").as_string();
        const bool is_sub = inst->at("is_subfunction").as_bool(false);
        const bool impl = backend_is_implemented(bk);
        if (!is_sub && !is_helper_role(role) && !is_memory_role(role)) ++total_chips;
        if (is_cpu_role(role)) {
            ++total_cpus;
            if (impl) ++impl_cpus;
        }
        if (is_audio_role(role)) {
            ++total_audio;
            if (impl) ++impl_audio;
        }
        if (is_memory_role(role)) {
            ++total_memory;
            if (impl) ++impl_memory;
            if (!inst->at("physical_layout_resolved").as_bool(true)) ++unresolved_physical_memory;
        }
        if (is_display_role(role)) {
            ++total_display;
            if (impl) ++impl_display;
        }
        if (is_helper_role(role)) {
            ++total_helpers;
            if (impl) ++impl_helpers;
        }
        if (impl) {
            ++impl_instances;
            supported_ids.emplace_back(id);
        } else {
            unsupported_ids.emplace_back(id);
        }
    }

    JsonValue summary;
    summary["board_id"] = lock_doc.at("board_id");
    summary["lock_sha256"] = computed_hash;
    summary["boot_cpu"] = boot_cpu;
    summary["valid"] = true;
    summary["counts"]["total_instances"] = total_instances;
    summary["counts"]["implemented_instances"] = impl_instances;
    summary["counts"]["unimplemented_instances"] = total_instances - impl_instances;
    summary["counts"]["physical_ic_packages"] = total_chips;
    summary["counts"]["programmable_processors"] = total_cpus;
    summary["counts"]["implemented_processors"] = impl_cpus;
    summary["counts"]["audio_blocks"] = total_audio;
    summary["counts"]["implemented_audio_blocks"] = impl_audio;
    summary["counts"]["memory_devices"] = total_memory;
    summary["counts"]["implemented_memory_devices"] = impl_memory;
    summary["counts"]["unresolved_physical_memory_layouts"] = unresolved_physical_memory;
    summary["counts"]["display_functions"] = total_display;
    summary["counts"]["implemented_display_functions"] = impl_display;
    summary["counts"]["support_helpers"] = total_helpers;
    summary["counts"]["implemented_helpers"] = impl_helpers;
    summary["supported_instance_ids"] = std::move(supported_ids);
    summary["unsupported_instance_ids"] = std::move(unsupported_ids);
    summary["full_board_runnable"] = (total_instances == impl_instances);
    summary["prefix_runnable"] = backend_is_implemented(boot_inst->at("backend_kind").as_string());

    r.ok = true;
    r.lock_sha256 = computed_hash;
    r.lock_doc = lock_doc;
    r.lock_doc["lock_sha256"] = computed_hash;
    r.validation_summary = std::move(summary);
    return r;
}

ResolveReport resolve_board_from_file(const std::string &selection_path) {
    ResolveReport r;
    std::string sel_text, err;
    if (!read_text_file(selection_path, sel_text, err)) {
        make_error(r, "io_error", err);
        return r;
    }
    JsonValue sel;
    if (!parse_json(sel_text, sel, err)) {
        make_error(r, "malformed_selection", err);
        return r;
    }
    if (sel.at("schema_version").as_string() == "boothush.machine.v1")
        return resolve_machine_document(sel, selection_path);
    if (sel.at("schema_version").as_string() != "boothush.selection.v1") {
        make_error(r, "malformed_selection", "expected schema_version 'boothush.selection.v1'");
        return r;
    }

    const auto sel_p = board_path_utf8(selection_path);
    fs::path cat_p = sel_p.parent_path() / board_path_utf8(sel.at("catalog_path").as_string());
    std::string cat_text;
    if (!read_text_file(board_path_text(cat_p), cat_text, err)) {
        make_error(r, "missing_catalog", err);
        return r;
    }
    JsonValue cat;
    if (!parse_json(cat_text, cat, err)) {
        make_error(r, "malformed_catalog", err);
        return r;
    }

    // Build donor lookup from catalog.
    std::map<std::string, const JsonValue *> donors;
    for (const auto &d : cat.at("donors").as_array()) {
        donors[d.at("donor_id").as_string()] = &d;
    }

    std::vector<std::string> included_donors;
    bool include_all = false;
    for (const auto &d : sel.at("include_donors").as_array()) {
        if (d.as_string() == "*") include_all = true;
        else included_donors.push_back(d.as_string());
    }
    if (include_all) {
        included_donors.clear();
        for (const auto &[did, _] : donors) included_donors.push_back(did);
    } else {
        std::sort(included_donors.begin(), included_donors.end());
    }

    std::set<std::string> excluded;
    for (const auto &ex : sel.at("exclude_instances").as_array()) {
        excluded.insert(ex.as_string());
    }

    // Memory overrides map.
    std::map<std::string, const JsonValue *> mem_overrides;
    for (const auto &mo : sel.at("memory_overrides").as_array()) {
        const auto &id = mo.at("instance_id").as_string();
        const auto &mode = mo.at("mode").as_string();
        if (id.empty() || mem_overrides.count(id) ||
            (mode != "cap" && mode != "disabled" && mode != "expansion" && mode != "transplant") ||
            (mode != "disabled" && (!unsigned_field(mo, "usable_bytes", INT64_MAX, true) ||
                                    !mo.at("usable_bytes").as_u64()))) {
            make_error(r, "invalid_memory_override", "duplicate or invalid memory override", {id});
            return r;
        }
        mem_overrides[id] = &mo;
    }

    JsonValue lock;
    lock["schema_version"] = "boothush.board_lock.v1";
    lock["board_id"] = sel.at("board_id");
    lock["description"] = sel.at("description");
    lock["catalog_schema_version"] = cat.at("schema_version");
    lock["catalog_sha256"] = Sha256::hex(json_canonical(cat));
    lock["selection_policy"] = cat.at("selection_policy");
    lock["boot_cpu"] = sel.at("boot_cpu");
    if (sel.has("primary_cpu")) lock["primary_cpu"] = sel.at("primary_cpu");
    lock["timing_model"] = sel.has("timing_model") ? sel.at("timing_model") : JsonValue("rational_exact_u128");
    lock["guest_abi"] = sel.has("guest_abi") ? sel.at("guest_abi") : JsonValue(JsonValue::Object{});
    lock["output_contracts"] = sel.has("output_contracts") ? sel.at("output_contracts") : JsonValue(JsonValue::Object{});
    lock["excluded_instances"] = sel.has("exclude_instances") ? sel.at("exclude_instances") : JsonValue(JsonValue::Array{});
    lock["address_maps"] = sel.has("address_maps") ? sel.at("address_maps") : JsonValue(JsonValue::Array{});
    lock["routes"] = sel.has("routes") ? sel.at("routes") : JsonValue(JsonValue::Array{});
    lock["display_modes"] = sel.has("display_modes") ? sel.at("display_modes") : JsonValue(JsonValue::Array{});

    JsonValue::Array donor_manifests;
    JsonValue::Array resolved_instances;
    for (const auto &did : included_donors) {
        auto it = donors.find(did);
        if (it == donors.end()) {
            make_error(r, "unknown_donor", "selection references unknown donor_id '" + did + "'", {did});
            return r;
        }
        const JsonValue *d = it->second;
        JsonValue dm;
        dm["donor_id"] = d->at("donor_id");
        dm["name"] = d->at("name");
        dm["category"] = d->at("category");
        dm["reference_revision"] = d->at("reference_revision");
        dm["region"] = d->at("region");
        donor_manifests.push_back(std::move(dm));

        for (const auto &inst : d->at("instances").as_array()) {
            const std::string iid = inst.at("instance_id").as_string();
            if (excluded.count(iid)) continue;
            JsonValue copy = inst;
            copy["donor_id"] = did;
            copy["donor_revision"] = d->at("reference_revision");
            if (copy.has("capacity_bytes") && !copy.has("usable_bytes")) {
                copy["usable_bytes"] = copy["capacity_bytes"];
            }
            if (mem_overrides.count(iid)) {
                const JsonValue *ov = mem_overrides[iid];
                if (!is_memory_role(inst.at("role").as_string())) {
                    make_error(r, "invalid_memory_override", "override must identify a memory device", {iid});
                    return r;
                }
                mem_overrides.erase(iid);
                const std::string mode = ov->at("mode").as_string();
                copy["memory_mode"] = mode;
                if (ov->has("notes")) copy["memory_override_notes"] = ov->at("notes");
                if (mode == "disabled") {
                    copy["disabled"] = true;
                    copy["usable_bytes"] = static_cast<int64_t>(0);
                } else if (mode == "cap") {
                    uint64_t cap = ov->at("usable_bytes").as_u64();
                    uint64_t cap_max = copy.at("capacity_bytes").as_u64();
                    if (cap > cap_max) {
                        make_error(r, "invalid_memory_cap",
                                   "cap (" + std::to_string(cap) + ") exceeds installed capacity (" +
                                       std::to_string(cap_max) + ") on '" + iid + "'",
                                   {iid});
                        return r;
                    }
                    copy["usable_bytes"] = static_cast<int64_t>(cap);
                } else if (mode == "expansion" || mode == "transplant") {
                    uint64_t bytes = ov->at("usable_bytes").as_u64();
                    copy["capacity_bytes"] = static_cast<int64_t>(bytes);
                    copy["usable_bytes"] = static_cast<int64_t>(bytes);
                    if (ov->has("source_donor")) copy["transplanted_from"] = ov->at("source_donor");
                }
            } else if (is_memory_role(copy.at("role").as_string())) {
                copy["memory_mode"] = "stock";
            }
            resolved_instances.push_back(std::move(copy));
        }
    }

    if (!mem_overrides.empty()) {
        make_error(r, "invalid_memory_override", "override references an absent device", {mem_overrides.begin()->first});
        return r;
    }

    // Add explicit custom board instances & helpers from selection.
    for (const auto &extra : sel.at("extra_instances").as_array()) {
        resolved_instances.push_back(extra);
    }
    for (const auto &h : sel.at("helpers").as_array()) {
        resolved_instances.push_back(h);
    }

    // Deterministic sort by instance_id!
    std::sort(resolved_instances.begin(), resolved_instances.end(),
              [](const JsonValue &a, const JsonValue &b) {
                  return a.at("instance_id").as_string() < b.at("instance_id").as_string();
              });

    lock["donors"] = std::move(donor_manifests);
    lock["instances"] = std::move(resolved_instances);

    return validate_board_lock(lock, false);
}

static ResolveReport read_board(const std::string &lock_path, bool allow_machine) {
    ResolveReport r;
    std::string text, err;
    if (!read_text_file(lock_path, text, err)) {
        make_error(r, "io_error", err);
        return r;
    }
    JsonValue doc;
    if (!parse_json(text, doc, err)) {
        make_error(r, "malformed_lock", err);
        return r;
    }
    if (allow_machine && doc.at("schema_version").as_string() == "boothush.machine.v1")
        return resolve_machine_document(doc, lock_path);
    return validate_board_lock(doc, true);
}

ResolveReport validate_board_lock_file(const std::string &path) {
    return read_board(path, false);
}

ResolveReport resolve_machine_file(const std::string &path) {
    return read_board(path, true);
}

} // namespace boothush::board
