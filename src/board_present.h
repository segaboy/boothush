#pragma once

#include "board_display.h"
#include "board_model.h"
#include "board_path.h"
#include <bit>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace boothush::board {

// Process only canonical BootHush evidence. Never follow filenames supplied
// in metadata, run a guest, or modify the evidence from this command.
inline int present_capture(int argc, const char *const *argv) {
    using std::runtime_error;
    const char *usage = "expected --board-present DIR --height 240..4320 (multiple of 3) "
                        "[--scanlines off|soft|strong] [--still]";
    int h = 0;
    Scanlines mode = Scanlines::off;
    bool still = false, filter_set = false, height_set = false;
    for (int i = 3; i < argc; ++i) {
        std::string_view key = argv[i];
        if (key == "--still" && !still) still = true;
        else if (key == "--height" && !height_set && i+1 < argc) {
            std::string_view value = argv[++i];
            const auto end = value.data() + value.size();
            const auto r = std::from_chars(value.data(), end, h);
            if (r.ec != std::errc{} || r.ptr != end) throw runtime_error(usage);
            height_set = true;
        } else if (key == "--scanlines" && !filter_set && i+1 < argc) {
            if (!parse_scanlines(argv[++i], mode)) throw runtime_error(usage);
            filter_set = true;
        } else throw runtime_error(usage);
    }
    if (argc < 3 || h < 240 || h > 4320 || h % 3) throw runtime_error(usage);
    const int w = h*4/3;
    const auto root = board_path_utf8(argv[2]);
    JsonValue doc;
    std::string text, err;
    if (!read_text_file(board_path_text(root/"run_manifest.json"), text, err) ||
        !parse_json(text, doc, err)) throw runtime_error(err);
    if (doc.at("schema_version").as_string() != "boothush.custom_run.v1")
        throw runtime_error("expected a custom board manifest");
    const auto &video = doc.at("video");
    const auto &samples = video.at("samples").as_array();
    const bool paired = video.at("source_format").as_string() == "PCE_VDC_GENESIS_VDP";
    const auto sw = video.at("width").as_int(), sh = video.at("height").as_int();
    if (!((sw == 320 && sh == 240) || (!paired && sw == 640 && sh == 480)))
        throw runtime_error("expected a 320x240 or 640x480 publication");
    if (!still && (samples.empty() || samples.size() > 14400 ||
        samples.size() != video.at("captured_frames").as_u64()))
        throw runtime_error("expected a complete frame series or --still");
    const std::string header = "P6\n" + std::to_string(sw) + " " + std::to_string(sh) + "\n255\n";
    std::vector<uint8_t> ppm(header.size() + sw*sh*3);
    BoardDisplay display;
#ifdef _WIN32
    if (_isatty(_fileno(stdout)) || _setmode(_fileno(stdout), _O_BINARY) == -1)
        throw runtime_error("pipe stdout to a binary consumer");
#else
    if (isatty(STDOUT_FILENO))
        throw runtime_error("pipe stdout to a binary consumer");
#endif
    static_assert(std::endian::native == std::endian::little);
    for (size_t i = 0; i < (still ? 1 : samples.size()); ++i) {
        char name[32];
        std::snprintf(name, sizeof(name), "frame_%04u.ppm", unsigned(i));
        const auto path = still ? root/"frame.ppm" : root/"frames"/name;
        const auto &hash = still ? video.at("frame_ppm_sha256") : samples[i].at("sha256");
        std::ifstream stream(path, std::ios::binary);
        if (!stream.read(reinterpret_cast<char *>(ppm.data()), ppm.size()) || stream.peek() != EOF ||
            !std::equal(header.begin(), header.end(), ppm.begin()) ||
            Sha256::hex(ppm.data(), ppm.size()) != hash.as_string())
            throw runtime_error("missing, malformed or changed frame: " + board_path_text(path));
        if (!display.latch(ppm.data()+header.size(), int(sw), int(sh), paired))
            throw runtime_error("invalid publication");
        const auto *pixels = display.render(w, h, mode);
        const size_t count = size_t(w)*h;
        if (!pixels || std::fwrite(pixels, sizeof(*pixels), count, stdout) != count)
            throw runtime_error("cannot write BGR0 frame");
    }
    if (std::fflush(stdout)) throw runtime_error("cannot flush frame data");
    return 0;
}

} // namespace boothush::board
