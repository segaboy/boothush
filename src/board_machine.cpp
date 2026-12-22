// SPDX-License-Identifier: GPL-3.0-or-later
// A .bhm selects from a verified inventory. It cannot inject a backend, a
// host library or a guest image. The ordinary board validator is authoritative.
#include "board_model.h"
#include "board_raster_catalog.h"
#include "board_path.h"
#include "custom_board.h"

#include <filesystem>
#include <iostream>
#include <set>

namespace boothush::board {
namespace {
using J = JsonValue;
using Ids = std::set<std::string>;
using Pair = std::pair<std::string, std::string>;

[[noreturn]] void reject(std::string message, std::string id = {},
                         std::string code = "invalid_machine") {
    ResolveReport r;
    r.error_code = std::move(code);
    r.error_message = std::move(message);
    if (!id.empty()) r.dependency_chain.push_back(std::move(id));
    r.remedies = {"Check --board-catalog for available IDs and the boothush.machine.v1 schema for fields"};
    throw r;
}

void fields(const J &obj, const Ids &allowed, const std::string &where) {
    if (!obj.is_object()) reject(where + " must be an object");
    for (const auto &[key, value] : obj.as_object())
        if (!allowed.count(key)) reject("Unknown field " + where + "." + key);
}

const std::string &required(const J &doc, const char *key) {
    const auto &s = doc.at(key).as_string();
    if (s.empty() || s.find('\0') != std::string::npos) reject(std::string("Expected a nonempty string for ") + key);
    return s;
}

void validate_console(const J &console) {
    fields(console, {"id", "name"}, "console");
    const auto &id = required(console, "id");
    if (id.size() > 128 || id.find_first_of("._-") == 0 || id.back() == '.' ||
        id.find("..") != std::string::npos ||
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-") != std::string::npos)
        reject("Invalid console.id");

    // Count Unicode scalars rather than bytes. Avoid host locale differences
    // when checking the display name for controls and whitespace.
    const auto &name = required(console, "name");
    bool nonblank = false;
    size_t count = 0;
    for (size_t i = 0; i < name.size();) {
        const auto first = static_cast<unsigned char>(name[i++]);
        if (first >= 0x80 && (first < 0xc2 || first > 0xf4)) reject("Invalid UTF-8 in console.name");
        const int trailing = first < 0x80 ? 0 : first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        uint32_t cp = first & (0x7f >> trailing);
        for (int j = 0; j < trailing; ++j) {
            if (i == name.size() || (name[i] & 0xc0) != 0x80) reject("Invalid UTF-8 in console.name");
            cp = (cp << 6) | (name[i++] & 0x3f);
        }
        if ((trailing == 2 && cp < 0x800) || (trailing == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
            reject("Invalid UTF-8 in console.name");
        if (++count > 128 || cp < 0x20 || (cp >= 0x7f && cp <= 0x9f))
            reject("console.name must have 1-128 characters without control codes");
        if (cp != 0x20 && cp != 0xa0 && cp != 0x1680 && !(cp >= 0x2000 && cp <= 0x200a) &&
            cp != 0x2028 && cp != 0x2029 && cp != 0x202f && cp != 0x205f && cp != 0x3000)
            nonblank = true;
    }
    if (!nonblank) reject("console.name must not be blank");
}

uint64_t number(const J &doc, const std::string &key, uint64_t min = 0, uint64_t max = UINT32_MAX) {
    const auto &v = doc.at(key);
    if (!v.is_int() || v.as_int() < 0 || v.as_u64() < min || v.as_u64() > max)
        reject("Missing or out-of-range integer " + key);
    return v.as_u64();
}

const J::Array &items(const J &doc, const char *key) {
    const auto &list = doc.at(key);
    if (doc.has(key) && (!list.is_array() || list.as_array().size() > 1024))
        reject(std::string(key) + " must be an array of at most 1024 entries");
    return list.as_array();
}

Ids unique_ids(const J &doc, const char *key) {
    Ids result;
    for (const auto &id : items(doc, key)) {
        if (id.as_string().empty() || !result.insert(id.as_string()).second)
            reject(std::string("Invalid or duplicate ID in ") + key, id.as_string());
    }
    return result;
}

bool processor(const J &device) {
    const auto &role = device.at("role").as_string();
    return role == "cpu" || role == "audio_cpu" || role == "sub_cpu";
}

uint64_t usable(const J &mem) {
    return mem.at("usable_bytes").as_u64(mem.at("capacity_bytes").as_u64());
}

J window(const std::string &cpu, const std::string &target, uint64_t address, uint64_t size,
         const std::string &access, J widths = J::Array{1}) {
    return J::Object{{"master_id", cpu}, {"target_id", target}, {"base", address}, {"size", size},
                     {"target_offset", 0}, {"wait_states", 0}, {"allowed_widths", std::move(widths)},
                     {"read", access.find('r') != std::string::npos},
                     {"write", access.find('w') != std::string::npos},
                     {"exec", access.find('x') != std::string::npos}};
}

struct Assembly {
    const J &spec;
    const J &base;
    const bool all, automatic;
    std::map<std::string, J> chips;
    Ids selected, requested, resized;
    std::set<Pair> replacements;
    std::string boot;
    J::Array maps, routes;

    Assembly(const J &doc, const J &inventory)
        : spec(doc), base(inventory), all(doc.at("hardware").as_string() == "all"),
          automatic(!doc.has("wiring") || doc.at("wiring").as_string() == "auto") {
        if (!automatic && required(doc, "wiring") != "explicit") reject("Expected wiring auto or explicit");
        for (const auto &inst : base.at("instances").as_array())
            chips.emplace(inst.at("instance_id").as_string(), inst);
    }

    const J &installed(const std::string &id) const {
        if (!selected.count(id)) reject("Component is not installed: " + id, id, "missing_dependency");
        return chips.at(id);
    }

    void include(const std::string &id) {
        auto it = chips.find(id);
        if (it == chips.end() || it->second.at("disabled").as_bool())
            reject("Unknown or disabled component: " + id, id, "unavailable_component");
        if (selected.insert(id).second)
            for (const auto &dep : it->second.at("requires").as_array()) include(dep.as_string());
    }

    void select() {
        if (!spec.has("hardware")) reject("Missing hardware");
        const auto donors = unique_ids(spec, "donors");
        if (all && !donors.empty()) reject("Specify donors only with a list of hardware");
        if (!all) requested = unique_ids(spec, "hardware");
        Ids found;
        for (const auto &[id, device] : chips) {
            const auto &donor = device.at("donor_id").as_string();
            if (all || donors.count(donor)) {
                requested.insert(id);
                found.insert(donor);
            }
        }
        for (const auto &donor : donors)
            if (!found.count(donor)) reject("Unknown donor: " + donor, donor);
        // A whole inventory may use legacy alternate interfaces and disabled
        // slots. Preserve its dependency decisions exactly.
        if (all) selected = requested;
        else for (const auto &id : requested) include(id);

        if (spec.has("boot_cpu")) boot = required(spec, "boot_cpu");
        else if (all) boot = base.at("boot_cpu").as_string();
        else for (const auto &id : requested) {
            if (!processor(chips.at(id))) continue;
            if (!boot.empty()) reject("Select boot_cpu when more than one processor is installed");
            boot = id;
        }
        if (boot.empty() || !processor(installed(boot)))
            reject("Select a programmable boot CPU", boot, "invalid_boot_cpu");

        for (const auto &w : items(spec, "windows")) {
            fields(w, {"cpu","target","base","size","access","offset","widths","wait","selector"}, "windows");
            replacements.emplace(required(w, "cpu"), required(w, "target"));
        }
    }

    void helper(const std::string &id, const std::string &kind, const std::string &cpu) {
        if (chips.count(id)) reject("Reserved helper ID already in use", id);
        chips[id] = J::Object{{"instance_id", id}, {"role", "helper"}, {"backend_kind", kind},
                              {"bus_width_bits", kind == "helper_bank_selector" ? 16 : 8},
                              {"endianness", chips.at(cpu).at("endianness")}, {"requires", J::Array{}},
                              {"timing_model", "bus_clocked"}, {"clock_hz", chips.at(cpu).at("clock_hz")}};
        selected.insert(id);
    }

    void bank(J &w, uint64_t addr) {
        const auto &cpu = w.at("master_id").as_string();
        const auto &target = w.at("target_id").as_string();
        const auto bytes = usable(installed(target)), offset = w.at("target_offset").as_u64();
        const auto size = w.at("size").as_u64();
        if (addr > UINT32_MAX - 1 || offset >= bytes || (bytes - offset) % size ||
            (bytes - offset) / size > 65536)
            reject("Banked memory must fit 1..65536 whole pages after offset", target);
        const auto id = "board.page." + cpu + "." + std::to_string(addr);
        helper(id, "helper_bank_selector", cpu);
        J reg = window(cpu, id, addr, 2, "rw", J::Array{1, 2});
        reg["register_layout"] = "master-endian-v1";
        maps.push_back(std::move(reg));
        w["via_id"] = id;
        w["bank_register"] = addr;
        w["bank_size"] = size;
        w["bank_count"] = (bytes - offset) / size;
    }

    void resize() {
        for (const auto &entry : items(spec, "memory")) {
            fields(entry, {"id","bytes"}, "memory");
            const auto &id = required(entry, "id");
            const auto &backend = installed(id).at("backend_kind").as_string();
            if ((backend != "memory_bank" && backend != "memory_rom") || !resized.insert(id).second)
                reject("Expected one size per installed ROM or RAM bank", id);
            const auto bytes = number(entry, "bytes", 1, 128ULL << 20);
            auto &device = chips.at(id);
            const uint64_t cap = device.at("capacity_bytes").as_u64();
            device["memory_mode"] = bytes > cap ? "expansion" : bytes < cap ? "cap" : "stock";
            if (bytes > cap) {
                device["capacity_bytes"] = bytes;
                device["physical_layout_resolved"] = false;
            }
            device["usable_bytes"] = bytes;
        }
        uint64_t total = 0;
        for (const auto &id : selected) {
            const auto &device = chips.at(id);
            if (device.at("disabled").as_bool()) continue;
            const auto bytes = usable(device);
            if (bytes > (256ULL << 20) || (total += bytes) > (512ULL << 20))
                reject("Board exceeds runtime memory budget", id, "memory_limit");
        }
    }

    void custom_windows() {
        for (const auto &entry : items(spec, "windows")) {
            const auto &cpu = required(entry, "cpu"), &target = required(entry, "target");
            const auto &device = installed(target);
            const auto &backend = device.at("backend_kind").as_string();
            if (!processor(installed(cpu))) reject("A window master must be a CPU", cpu);
            const auto addr = number(entry, "base"), size = number(entry, "size", 1);
            const auto &core = installed(cpu).at("backend_kind").as_string();
            const uint64_t last = core == "cpu_6507" ? 0x1fff :
                (core == "cpu_6502" || core == "cpu_z80" || core == "cpu_lr35902" ||
                 core == "cpu_tlcs900h" || core == "cpu_v30mz" || core == "snes_spc700") ? 0xffff :
                core == "m68000_moira" ? 0xffffff : core == "cpu_cp1610" ? 0x1ffff : UINT32_MAX;
            if (addr + size - 1 > last || (entry.has("selector") && number(entry, "selector") >= last))
                reject("Window or selector exceeds CPU address space", cpu);
            const auto access = entry.has("access") ? required(entry, "access") : "rw";
            static const Ids modes{"r","w","rw","rx","rwx"};
            if (!modes.count(access)) reject("Invalid window access", target);
            if (backend == "memory_rom" && access.find('w') != std::string::npos)
                reject("A ROM window cannot be writable", target);
            if (backend != "memory_bank" && backend != "memory_rom" &&
                (access.find('x') != std::string::npos || entry.has("selector") || entry.at("offset").as_u64()))
                reject("Only memory supports offsets, execution or paging", target);
            J map = window(cpu, target, addr, size, access);
            if (entry.has("widths")) {
                std::set<int64_t> widths;
                for (const auto &n : items(entry, "widths")) {
                    if (!n.is_int() || (n.as_int() != 1 && n.as_int() != 2 && n.as_int() != 4) ||
                        !widths.insert(n.as_int()).second) reject("Expected distinct widths 1, 2 or 4", target);
                }
                if (widths.empty()) reject("Empty widths", target);
                map["allowed_widths"] = J::Array(widths.begin(), widths.end());
            }
            if (entry.has("offset")) map["target_offset"] = number(entry, "offset");
            if (entry.has("wait")) map["wait_states"] = number(entry, "wait", 0, UINT16_MAX);
            if (entry.has("selector")) bank(map, number(entry, "selector"));
            maps.push_back(std::move(map));
        }
    }

    // The v10-v20 display and local processors share one fixed ABI. Select
    // their complete socket group when requested, keeping ordinary memory
    // and CPU boards independent of the game's display stack.
    bool display_group() {
        const int version = static_cast<int>(base.at("guest_abi").at("version").as_int());
        if (!automatic || version < 10 || version > 20) return false;
        static const Ids sockets{"ps1_gpu", "pvr2_display", "pvr2_ta", "ps1_gte", "n64_rsp_scalar",
                                 "jaguar_gpu", "sega32x_vdp_direct", "saturn_vdp1", "saturn_vdp2"};
        const bool needed = std::any_of(selected.begin(), selected.end(), [&](const auto &id) {
            const auto &kind = chips.at(id).at("backend_kind").as_string();
            return sockets.count(kind) || raster_slot(kind) != raster_count || id == "board.play_controls";
        });
        if (!needed) return false;
        for (const auto &[id, device] : chips)
            if (sockets.count(device.at("backend_kind").as_string())) include(id);
        include("board.play_controls");
        include("3do.cpu_arm60");
        include("snes.addon_st018");
        if (version >= 12)
            for (auto cpu : {"saturn.cpu_sh2_master", "saturn.cpu_sh2_slave",
                             "sega32x.cpu_sh2_master", "sega32x.cpu_sh2_slave"}) include(cpu);
        if (version >= 13) {
            include("n64.cpu_vr4300");
            include("jaguar.cpu_m68000");
        }
        if (version >= 15) include("saturn.work_ram_low_1m");
        return true;
    }

    // Add boot stores by reference map, rather than maintaining a list of
    // boot addresses per processor. An explicit executable mapping wins.
    std::string boot_ram() {
        if (!automatic || all) return {};
        const auto &kind = chips.at(boot).at("backend_kind").as_string();
        std::string foreign;
        if (kind == "cpu_6502") {
            for (const auto &id : requested) {
                const auto &chip = chips.at(id);
                if (chip.at("backend_kind").as_string() != "memory_bank") continue;
                if (!foreign.empty() || chip.at("donor_id").as_string() == chips.at(boot).at("donor_id").as_string() ||
                    replacements.count({boot, id})) {
                    foreign.clear();
                    break;
                }
                foreign = id;
            }
        }
        Ids supplied;
        for (const auto &w : items(spec, "windows")) {
            if (w.at("access").as_string().find('x') != std::string::npos) supplied.insert(required(w, "cpu"));
        }
        if (supplied.count(boot)) foreign.clear();
        for (const auto &w : base.at("address_maps").as_array()) {
            const auto &cpu = w.at("master_id").as_string(), &target = w.at("target_id").as_string();
            if (!selected.count(cpu) || !w.at("exec").as_bool() || supplied.count(cpu)) continue;
            if (boot == cpu && !foreign.empty() && chips.at(target).at("backend_kind").as_string() == "memory_bank") {
                replacements.emplace(cpu, target);
                continue;
            }
            include(target);
        }
        if (selected.count("nes.cpu_2a03") && (boot != "nes.cpu_2a03" || foreign.empty()) &&
            !supplied.count("nes.cpu_2a03")) include("nes.ram_2k");
        return foreign;
    }

    void inherit() {
        if (!automatic) return;
        for (const auto &rt : base.at("routes").as_array()) {
            const auto &from = rt.at("from_id").as_string(), &to = rt.at("to_id").as_string();
            if (!selected.count(from) || !selected.count(to) || replacements.count({from, to})) continue;
            if (!all && rt.has("via_id") && !rt.at("via_id").as_string().empty()) include(rt.at("via_id").as_string());
            routes.push_back(rt);
        }
        const auto &stock = base.at("address_maps").as_array();
        auto keep = [&](const J &w) {
            const auto &cpu = w.at("master_id").as_string(), &target = w.at("target_id").as_string();
            return selected.count(cpu) && selected.count(target) && !replacements.count({cpu, target});
        };
        if (!all) {
            // A selector can precede the window it controls in the inventory.
            for (const auto &w : stock)
                if (keep(w) && !w.at("via_id").as_string().empty()) include(w.at("via_id").as_string());
        }
        for (const auto &w : stock) {
            if (!keep(w)) continue;
            const auto &target = w.at("target_id").as_string();
            if (!all && !w.at("via_id").as_string().empty()) include(w.at("via_id").as_string());
            J copy = w;
            if (resized.count(target) && !w.has("alias_mask") && !w.has("bank_count") &&
                !w.at("target_offset").as_u64() && w.at("size").as_u64() > usable(chips.at(target)))
                copy["size"] = usable(chips.at(target));
            maps.push_back(std::move(copy));
        }
    }

    void adapters(const std::string &foreign) {
        if (!automatic || all) return;
        if (!foreign.empty()) {
            const auto bytes = usable(chips.at(foreign));
            const uint64_t page = 0x4000;
            const bool nes = boot == "nes.cpu_2a03";
            maps.push_back(window(boot, foreign, 0, std::min(bytes, page), nes ? "rw" : "rwx"));
            if (bytes > page) {
                // NES already has a PRG ROM at $8000. Its page ends below
                // the selector and the two optional Genesis sound ports.
                auto w = window(boot, foreign, nes ? 0x6000 : 0x8000, nes ? 0x1000 : page, "rw");
                if (nes && std::any_of(maps.begin(), maps.end(), [&](const J &other) {
                        const auto addr = other.at("base").as_u64();
                        return other.at("master_id").as_string() == boot &&
                               addr < 0x7000 && addr + other.at("size").as_u64() > 0x6000;
                    })) {
                    w["base"] = 0x7000;
                    w["size"] = 0x800;
                }
                bank(w, 0x7ff0);
                maps.push_back(std::move(w));
            }
        }
        if (chips.at(boot).at("backend_kind").as_string() == "cpu_6502") {
            for (const std::string id : {"genesis.psg_sn76489", "genesis.fm_ym2612"}) {
                if (!selected.count(id) || replacements.count({boot, id})) continue;
                const bool psg = id == "genesis.psg_sn76489";
                maps.push_back(window(boot, id, psg ? 0x7f11 : 0x7f00, psg ? 1 : 4, "w"));
            }
        }
    }

    ResolveReport finish(const std::string &base_hash) {
        select();
        const bool display = all || display_group();
        const auto foreign = boot_ram();
        resize();
        inherit();
        adapters(foreign);
        custom_windows();
        J lock = base;
        if (spec.has("board_id")) {
            const auto &id = required(spec, "board_id");
            if (id.size() > 96 || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")
                != std::string::npos) reject("Invalid board_id", id);
            lock["board_id"] = id;
        } else if (!all) lock["board_id"] = "custom";
        lock["boot_cpu"] = boot;
        if (!all) {
            lock["primary_cpu"] = boot;
            lock["description"] = "Custom BootHush machine";
            lock["selection_policy"] = J::Object{{"base_sha256", base_hash}, {"wiring", automatic ? "auto" : "explicit"}};
            lock["excluded_instances"] = J::Array{};
            if (!display) {
                lock["guest_abi"] = J::Object{};
                lock["output_contracts"] = J::Object{};
            }
            J::Array modes;
            for (const auto &mode : base.at("display_modes").as_array()) {
                const auto &memory = mode.at("memory_id").as_string();
                if (selected.count(mode.at("device_id").as_string()) && (memory.empty() || selected.count(memory)))
                    modes.push_back(mode);
            }
            lock["display_modes"] = std::move(modes);
        }
        if (spec.has("player")) {
            const auto &p = spec.at("player");
            fields(p, {"cpu","memory","port","offset","video"}, "player");
            const auto &cpu = required(p, "cpu");
            installed(cpu);
            installed(required(p, "memory"));
            number(p, "offset");
            helper("board.player_io", "helper_bridge", cpu);
            maps.push_back(window(cpu, "board.player_io", number(p, "port", 0, UINT32_MAX - 3), 4, "rw"));
            lock["guest_abi"]["player_io"] = p;
        }
        lock["address_maps"] = std::move(maps);
        lock["routes"] = std::move(routes);
        J::Array devices, added, donors;
        Ids source;
        for (const auto &id : selected) {
            devices.push_back(chips.at(id));
            source.insert(chips.at(id).at("donor_id").as_string());
            if (!requested.count(id)) added.emplace_back(id);
        }
        for (const auto &donor : base.at("donors").as_array())
            if (all || source.count(donor.at("donor_id").as_string())) donors.push_back(donor);
        lock["instances"] = std::move(devices);
        lock["donors"] = std::move(donors);
        auto report = validate_board_lock(lock, false);
        if (report.ok) {
            auto &s = report.validation_summary;
            s["auto_added"] = std::move(added);
            s["base_sha256"] = base_hash;
            s["address_maps"] = lock.at("address_maps");
            s["player_io"] = lock.at("guest_abi").at("player_io");
        }
        return report;
    }
};
} // namespace

ResolveReport resolve_machine_document(const JsonValue &doc, const std::string &path) {
    try {
        fields(doc, {"schema_version","base","base_sha256","board_id","boot_cpu","hardware",
                     "donors","memory","windows","wiring","player","console"}, "machine");
        if (doc.has("console")) validate_console(doc.at("console"));
        const auto &relative = required(doc, "base");
        // Resolve relative paths before opening them. On Windows a deeply
        // nested temp folder plus ../ segments can exceed the path limit
        // even when both the machine and the inventory have short paths.
        const auto base_path = (board_path_utf8(path).parent_path() / board_path_utf8(relative)).lexically_normal();
        auto inventory = validate_board_lock_file(board_path_text(base_path));
        if (!inventory.ok) return inventory;
        if (doc.has("base_sha256") && required(doc, "base_sha256") != inventory.lock_sha256)
            reject("Machine requires a different inventory hash", relative, "base_hash_mismatch");
        if (doc.at("hardware").as_string() == "all" &&
            !doc.has("board_id") && !doc.has("boot_cpu") && !doc.has("donors") && !doc.has("memory") &&
            !doc.has("windows") && !doc.has("wiring") && !doc.has("player")) {
            inventory.validation_summary["base_sha256"] = inventory.lock_sha256;
            inventory.validation_summary["auto_added"] = J::Array{};
            inventory.validation_summary["address_maps"] = inventory.lock_doc.at("address_maps");
            inventory.validation_summary["player_io"] = inventory.lock_doc.at("guest_abi").at("player_io");
        } else {
            inventory = Assembly(doc, inventory.lock_doc).finish(inventory.lock_sha256);
        }
        // Console branding never participates in the hardware lock or its hash.
        if (inventory.ok && doc.has("console")) inventory.validation_summary["console"] = doc.at("console");
        return inventory;
    } catch (const ResolveReport &failure) {
        return failure;
    } catch (const std::exception &e) {
        ResolveReport failure;
        failure.error_code = "invalid_machine";
        failure.error_message = e.what();
        return failure;
    }
}
} // namespace boothush::board

extern "C" int boothush_board_catalog_cli(int argc, const char *const *argv) {
    using namespace boothush::board;
    ResolveReport inventory;
    if (argc == 3) inventory = validate_board_lock_file(argv[2]);
    else {
        inventory.error_code = "usage";
        inventory.error_message = "Expected --board-catalog LOCK.json";
    }
    JsonValue out;
    if (!inventory.ok) {
        out["error_code"] = inventory.error_code;
        out["error"] = inventory.error_message;
        std::cerr << json_canonical(out) << "\n";
        return 2;
    }
    const auto &lock = inventory.lock_doc;
    out["schema_version"] = "boothush.catalog_view.v1";
    out["lock_sha256"] = inventory.lock_sha256;
    for (auto key : {"board_id","donors","instances","address_maps","boot_cpu","routes","display_modes"})
        out[key] = lock.at(key);
    for (auto &chip : out["instances"].as_array_mut()) {
        chip["implemented"] = backend_is_implemented(chip.at("backend_kind").as_string());
        chip["programmable"] = processor(chip) && !chip.at("toolchain_contract").as_string().empty();
    }
    std::cout << json_canonical(out) << "\n";
    return 0;
}
