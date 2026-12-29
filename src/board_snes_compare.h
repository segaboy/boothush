#pragma once

#include "board_json.h"
#include "board_model.h"
#include "board_path.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace boothush::board {

struct SnesDumpLayout {
    static constexpr uint32_t kWidth = 256;
    static constexpr uint32_t kHeight = 224;
    static constexpr size_t kFrameBytes = size_t(kWidth) * size_t(kHeight) * 3;
    static constexpr uint32_t kAudioRate = 44100;
    static constexpr size_t kAudioSamplesPerFrame = 735;
    static constexpr size_t kAudioFrameBytes = kAudioSamplesPerFrame * 4;
};

namespace detail {

inline bool read_file_exact(std::ifstream &in, uint64_t offset, void *dst, size_t bytes) {
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    return static_cast<bool>(in.read(reinterpret_cast<char *>(dst), static_cast<std::streamsize>(bytes)));
}

inline uint64_t count_lines_fast(const std::filesystem::path &p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return 0;
    std::vector<char> buf(65536);
    uint64_t lines = 0;
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto got = static_cast<size_t>(in.gcount());
        for (size_t i = 0; i < got; ++i) {
            if (buf[i] == '\n') ++lines;
        }
    }
    return lines;
}

inline std::string sha256_file_stream(const std::filesystem::path &p, bool &ok) {
    ok = false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    Sha256 h;
    std::vector<uint8_t> buf(262144);
    while (in) {
        in.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const auto got = static_cast<size_t>(in.gcount());
        if (got) h.update(buf.data(), got);
    }
    if (!in.eof()) return {};
    auto digest = h.finish();
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(64, '0');
    for (size_t i = 0; i < 32; ++i) {
        out[i * 2] = kHex[digest[i] >> 4];
        out[i * 2 + 1] = kHex[digest[i] & 15];
    }
    ok = true;
    return out;
}

inline int16_t read_s16le(const uint8_t *p) {
    return static_cast<int16_t>(uint16_t(p[0]) | (uint16_t(p[1]) << 8));
}

inline double pearson_corr_lag(const std::vector<double> &a, const std::vector<double> &b, int lag) {
    const size_t n = std::min(a.size(), b.size());
    const size_t shift = static_cast<size_t>(std::abs(lag));
    if (n <= shift + 1) return 0.0;
    const size_t m = n - shift;
    const size_t a0 = lag > 0 ? shift : 0;
    const size_t b0 = lag < 0 ? shift : 0;
    double sa = 0.0, sb = 0.0;
    for (size_t i = 0; i < m; ++i) {
        sa += a[a0 + i];
        sb += b[b0 + i];
    }
    const double ma = sa / static_cast<double>(m);
    const double mb = sb / static_cast<double>(m);
    double num = 0.0, da = 0.0, db = 0.0;
    for (size_t i = 0; i < m; ++i) {
        const double xa = a[a0 + i] - ma;
        const double xb = b[b0 + i] - mb;
        num += xa * xb;
        da += xa * xa;
        db += xb * xb;
    }
    const double denom = std::sqrt(da * db);
    return denom > 0.0 ? num / denom : 0.0;
}

inline double pearson_corr(const std::vector<double> &a, const std::vector<double> &b) {
    return pearson_corr_lag(a, b, 0);
}

inline std::vector<double> snes_audio_envelopes(const std::filesystem::path &audio_path, uint32_t first_frame,
                                                uint32_t count, std::string &err,
                                                int32_t *peak_out = nullptr, uint64_t *clipped_out = nullptr) {
    std::vector<double> env;
    if (peak_out) *peak_out = 0;
    if (clipped_out) *clipped_out = 0;
    std::error_code ec;
    const auto sz = std::filesystem::file_size(audio_path, ec);
    if (ec) {
        err = "cannot inspect audio.pcm: " + board_path_text(audio_path);
        return env;
    }
    const uint64_t avail_frames = sz / SnesDumpLayout::kAudioFrameBytes;
    if (first_frame >= avail_frames || count > avail_frames - first_frame) {
        err = "requested audio frame range exceeds audio.pcm length";
        return env;
    }
    std::ifstream in(audio_path, std::ios::binary);
    if (!in) {
        err = "cannot open audio.pcm: " + board_path_text(audio_path);
        return env;
    }
    in.seekg(static_cast<std::streamoff>(uint64_t(first_frame) * SnesDumpLayout::kAudioFrameBytes), std::ios::beg);
    std::vector<uint8_t> buf(SnesDumpLayout::kAudioFrameBytes);
    env.reserve(count);
    int32_t peak = 0;
    uint64_t clipped = 0;
    for (uint32_t f = 0; f < count; ++f) {
        if (!in.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(buf.size()))) {
            err = "truncated audio.pcm read";
            env.clear();
            return env;
        }
        double sum_sq = 0.0;
        for (size_t i = 0; i < SnesDumpLayout::kAudioSamplesPerFrame; ++i) {
            const int32_t li = static_cast<int32_t>(read_s16le(&buf[i * 4 + 0]));
            const int32_t ri = static_cast<int32_t>(read_s16le(&buf[i * 4 + 2]));
            const int32_t mag = std::max(std::abs(li), std::abs(ri));
            if (mag > peak) peak = mag;
            if (mag >= 32767) ++clipped;
            const double mono = 0.5 * (static_cast<double>(li) + static_cast<double>(ri));
            sum_sq += mono * mono;
        }
        env.push_back(std::sqrt(sum_sq / static_cast<double>(SnesDumpLayout::kAudioSamplesPerFrame)));
    }
    if (peak_out) *peak_out = peak;
    if (clipped_out) *clipped_out = clipped;
    return env;
}

inline std::vector<double> wav_mono_envelopes(const std::filesystem::path &wav_path, uint32_t first_frame,
                                              uint32_t count, std::string &err,
                                              int32_t *peak_out = nullptr, uint64_t *clipped_out = nullptr) {
    std::vector<double> env;
    if (peak_out) *peak_out = 0;
    if (clipped_out) *clipped_out = 0;
    std::ifstream in(wav_path, std::ios::binary);
    if (!in) {
        err = "cannot open WAV: " + board_path_text(wav_path);
        return env;
    }
    std::array<uint8_t, 44> hdr{};
    if (!in.read(reinterpret_cast<char *>(hdr.data()), static_cast<std::streamsize>(hdr.size())) ||
        std::memcmp(hdr.data(), "RIFF", 4) != 0 || std::memcmp(hdr.data() + 8, "WAVE", 4) != 0) {
        err = "invalid WAV header: " + board_path_text(wav_path);
        return env;
    }
    const uint32_t rate = uint32_t(hdr[24]) | (uint32_t(hdr[25]) << 8) |
                          (uint32_t(hdr[26]) << 16) | (uint32_t(hdr[27]) << 24);
    const uint16_t ch = uint16_t(hdr[22]) | (uint16_t(hdr[23]) << 8);
    if (rate != SnesDumpLayout::kAudioRate || (ch != 1 && ch != 2) ||
        std::memcmp(hdr.data() + 12, "fmt ", 4) || hdr[20] != 1 || hdr[21] ||
        hdr[34] != 16 || hdr[35] || std::memcmp(hdr.data() + 36, "data", 4)) {
        err = "expected 44.1 kHz 16-bit mono/stereo WAV";
        return env;
    }
    const size_t frame_bytes = SnesDumpLayout::kAudioSamplesPerFrame * 2 * ch;
    std::error_code ec;
    const auto sz = std::filesystem::file_size(wav_path, ec);
    if (ec || sz < 44) {
        err = "truncated WAV file";
        return env;
    }
    const uint64_t avail_frames = (sz - 44) / frame_bytes;
    const uint32_t take = (first_frame < avail_frames)
        ? static_cast<uint32_t>(std::min<uint64_t>(count, avail_frames - first_frame))
        : 0u;
    in.seekg(static_cast<std::streamoff>(44ULL + uint64_t(first_frame) * frame_bytes), std::ios::beg);
    std::vector<uint8_t> buf(frame_bytes);
    env.reserve(take);
    int32_t peak = 0;
    uint64_t clipped = 0;
    for (uint32_t f = 0; f < take; ++f) {
        if (!in.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(buf.size()))) break;
        double sum_sq = 0.0;
        for (size_t i = 0; i < SnesDumpLayout::kAudioSamplesPerFrame; ++i) {
            double sample = 0.0;
            int32_t mag = 0;
            if (ch == 1) {
                const int32_t s = static_cast<int32_t>(read_s16le(&buf[i * 2]));
                mag = std::abs(s);
                sample = static_cast<double>(s);
            } else {
                const int32_t li = static_cast<int32_t>(read_s16le(&buf[i * 4]));
                const int32_t ri = static_cast<int32_t>(read_s16le(&buf[i * 4 + 2]));
                mag = std::max(std::abs(li), std::abs(ri));
                sample = 0.5 * (static_cast<double>(li) + static_cast<double>(ri));
            }
            if (mag > peak) peak = mag;
            if (mag >= 32767) ++clipped;
            sum_sq += sample * sample;
        }
        env.push_back(std::sqrt(sum_sq / static_cast<double>(SnesDumpLayout::kAudioSamplesPerFrame)));
    }
    if (peak_out) *peak_out = peak;
    if (clipped_out) *clipped_out = clipped;
    return env;
}

inline std::string sanitize_stem(const std::string &name) {
    std::string out;
    out.reserve(name.size());
    for (char c : name) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_') out.push_back(c);
        else out.push_back('_');
    }
    return out.empty() ? "segment" : out;
}

// Write a 768x224 uncompressed 24-bit BMP: [SNES | PORT | diff_scale-amplified abs diff].
inline bool write_snes_diff_bmp(const std::filesystem::path &path,
                                const uint8_t *snes_rgb, const uint8_t *port_rgb, std::string &err,
                                uint32_t diff_scale = 4) {
    constexpr uint32_t W = SnesDumpLayout::kWidth;
    constexpr uint32_t H = SnesDumpLayout::kHeight;
    constexpr uint32_t out_w = W * 3;
    constexpr uint32_t row_bytes = out_w * 3; // 2304, already multiple of 4
    constexpr uint32_t img_bytes = row_bytes * H;
    constexpr uint32_t file_bytes = 54 + img_bytes;
    const int scale = static_cast<int>(std::clamp<uint32_t>(diff_scale, 1, 16));
    uint8_t hdr[54]{};
    hdr[0] = 'B'; hdr[1] = 'M';
    auto put32 = [&](int off, uint32_t v) {
        hdr[off + 0] = uint8_t(v & 255); hdr[off + 1] = uint8_t((v >> 8) & 255);
        hdr[off + 2] = uint8_t((v >> 16) & 255); hdr[off + 3] = uint8_t((v >> 24) & 255);
    };
    put32(2, file_bytes); put32(10, 54); put32(14, 40);
    put32(18, out_w); put32(22, H);
    hdr[26] = 1; hdr[28] = 24;
    put32(34, img_bytes);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) { err = "cannot write diff BMP: " + board_path_text(path); return false; }
    out.write(reinterpret_cast<const char *>(hdr), 54);
    std::vector<uint8_t> row(row_bytes);
    for (uint32_t y = 0; y < H; ++y) {
        const uint32_t sy = H - 1 - y; // bottom-up BMP
        const uint8_t *sr = snes_rgb + size_t(sy) * W * 3;
        const uint8_t *pr = port_rgb + size_t(sy) * W * 3;
        for (uint32_t x = 0; x < W; ++x) {
            const uint8_t *sp = sr + x * 3;
            const uint8_t *pp = pr + x * 3;
            const size_t o0 = size_t(x) * 3;
            const size_t o1 = size_t(x + W) * 3;
            const size_t o2 = size_t(x + W * 2) * 3;
            row[o0 + 0] = sp[2]; row[o0 + 1] = sp[1]; row[o0 + 2] = sp[0];
            row[o1 + 0] = pp[2]; row[o1 + 1] = pp[1]; row[o1 + 2] = pp[0];
            const int dr = std::min(255, std::abs(int(pp[0]) - int(sp[0])) * scale);
            const int dg = std::min(255, std::abs(int(pp[1]) - int(sp[1])) * scale);
            const int db = std::min(255, std::abs(int(pp[2]) - int(sp[2])) * scale);
            row[o2 + 0] = uint8_t(db); row[o2 + 1] = uint8_t(dg); row[o2 + 2] = uint8_t(dr);
        }
        out.write(reinterpret_cast<const char *>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    if (!out) { err = "failed writing diff BMP: " + board_path_text(path); return false; }
    return true;
}

} // namespace detail

inline bool inspect_snes_dump(const std::filesystem::path &dir, bool hash_streams,
                              JsonValue &report, std::string &err) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        err = "SNES dump directory does not exist: " + board_path_text(dir);
        return false;
    }
    const fs::path frames_path = dir / "frames.rgb";
    if (!fs::is_regular_file(frames_path, ec)) {
        err = "SNES dump missing frames.rgb: " + board_path_text(frames_path);
        return false;
    }
    const uint64_t frames_bytes = fs::file_size(frames_path, ec);
    if (ec || frames_bytes == 0 || (frames_bytes % SnesDumpLayout::kFrameBytes) != 0) {
        err = "frames.rgb size must be a nonzero multiple of 172032 bytes (256x224x3)";
        return false;
    }
    const uint64_t frame_count = frames_bytes / SnesDumpLayout::kFrameBytes;

    std::ifstream fin(frames_path, std::ios::binary);
    if (!fin) {
        err = "cannot open frames.rgb: " + board_path_text(frames_path);
        return false;
    }

    constexpr size_t kChunkFrames = 32;
    std::vector<uint8_t> buf(kChunkFrames * SnesDumpLayout::kFrameBytes);
    Sha256 frames_sha;
    std::array<bool, 256> distinct_peaks{};
    uint64_t nonblack_frames = 0;
    double max_luma_step = 0.0;
    double prev_luma = 0.0;
    bool have_prev = false;

    struct Segment { uint64_t start = 0, end = 0; };
    std::vector<Segment> segments;
    bool in_seg = false;
    uint64_t seg_start = 0;

    uint64_t f_idx = 0;
    while (f_idx < frame_count) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(kChunkFrames, frame_count - f_idx));
        const size_t nbytes = n * SnesDumpLayout::kFrameBytes;
        if (!fin.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(nbytes))) {
            err = "truncated read from frames.rgb";
            return false;
        }
        if (hash_streams) frames_sha.update(buf.data(), nbytes);
        for (size_t i = 0; i < n; ++i, ++f_idx) {
            const uint8_t *fp = buf.data() + i * SnesDumpLayout::kFrameBytes;
            uint8_t peak = 0;
            uint64_t sum = 0;
            for (size_t k = 0; k < SnesDumpLayout::kFrameBytes; ++k) {
                const uint8_t v = fp[k];
                if (v > peak) peak = v;
                sum += v;
            }
            distinct_peaks[peak] = true;
            const double mean_luma = static_cast<double>(sum) / static_cast<double>(SnesDumpLayout::kFrameBytes);
            if (have_prev) {
                const double step = std::abs(mean_luma - prev_luma);
                if (step > max_luma_step) max_luma_step = step;
            }
            prev_luma = mean_luma;
            have_prev = true;
            if (peak > 0) {
                ++nonblack_frames;
                if (!in_seg) {
                    in_seg = true;
                    seg_start = f_idx;
                }
            } else if (in_seg) {
                segments.push_back({seg_start, f_idx});
                in_seg = false;
            }
        }
    }
    if (in_seg) segments.push_back({seg_start, frame_count});

    uint32_t peak_count = 0;
    for (bool used : distinct_peaks) {
        if (used) ++peak_count;
    }

    report = JsonValue::Object{};
    report["schema_version"] = "boothush.snes_dump_report.v1";
    report["status"] = "ok";
    report["dump_dir"] = board_path_text(dir);
    JsonValue video;
    video["width"] = int64_t(SnesDumpLayout::kWidth);
    video["height"] = int64_t(SnesDumpLayout::kHeight);
    video["frames"] = frame_count;
    video["nonblack_frames"] = nonblack_frames;
    video["distinct_peak_levels"] = int64_t(peak_count);
    video["max_luma_step"] = max_luma_step;
    JsonValue::Array segs_json;
    for (const auto &s : segments) {
        JsonValue item;
        item["start"] = s.start;
        item["end"] = s.end;
        segs_json.push_back(std::move(item));
    }
    video["nonblack_segments"] = std::move(segs_json);
    if (hash_streams) {
        auto d = frames_sha.finish();
        static constexpr char kHex[] = "0123456789abcdef";
        std::string hx(64, '0');
        for (size_t i = 0; i < 32; ++i) {
            hx[i * 2] = kHex[d[i] >> 4];
            hx[i * 2 + 1] = kHex[d[i] & 15];
        }
        video["frames_rgb_sha256"] = hx;
    }
    report["video"] = std::move(video);

    const fs::path audio_path = dir / "audio.pcm";
    if (fs::is_regular_file(audio_path, ec)) {
        const uint64_t abytes = fs::file_size(audio_path, ec);
        if (ec || (abytes % 4) != 0) {
            err = "audio.pcm size must be a multiple of 4 bytes";
            return false;
        }
        std::ifstream ain(audio_path, std::ios::binary);
        if (!ain) {
            err = "cannot open audio.pcm";
            return false;
        }
        Sha256 asha;
        std::vector<uint8_t> abuf(735 * 4 * 64);
        uint64_t total_pairs = abytes / 4;
        int32_t max_abs = 0;
        uint64_t clipped = 0;
        double sum_sq = 0.0;
        uint64_t audio_nonzero_pairs = 0;
        uint64_t pair_idx = 0;
        while (pair_idx < total_pairs) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(abuf.size() / 4, total_pairs - pair_idx));
            if (!ain.read(reinterpret_cast<char *>(abuf.data()), static_cast<std::streamsize>(n * 4))) {
                err = "truncated read from audio.pcm";
                return false;
            }
            if (hash_streams) asha.update(abuf.data(), n * 4);
            for (size_t i = 0; i < n; ++i) {
                const int32_t l = detail::read_s16le(&abuf[i * 4 + 0]);
                const int32_t r = detail::read_s16le(&abuf[i * 4 + 2]);
                const int32_t al = std::abs(l), ar = std::abs(r);
                const int32_t m = std::max(al, ar);
                if (m > max_abs) max_abs = m;
                if (l == 32767 || l == -32768 || r == 32767 || r == -32768) ++clipped;
                if (m > 8) ++audio_nonzero_pairs;
                const double mono = 0.5 * (static_cast<double>(l) + static_cast<double>(r));
                sum_sq += mono * mono;
            }
            pair_idx += n;
        }
        JsonValue audio;
        audio["sample_rate"] = int64_t(SnesDumpLayout::kAudioRate);
        audio["stereo_samples"] = total_pairs;
        audio["frames"] = total_pairs / SnesDumpLayout::kAudioSamplesPerFrame;
        audio["peak"] = int64_t(max_abs);
        audio["clipped"] = clipped;
        audio["nonzero_samples"] = audio_nonzero_pairs;
        audio["rms"] = total_pairs ? std::sqrt(sum_sq / static_cast<double>(total_pairs)) : 0.0;
        if (hash_streams) {
            auto d = asha.finish();
            static constexpr char kHex[] = "0123456789abcdef";
            std::string hx(64, '0');
            for (size_t i = 0; i < 32; ++i) {
                hx[i * 2] = kHex[d[i] >> 4];
                hx[i * 2 + 1] = kHex[d[i] & 15];
            }
            audio["audio_pcm_sha256"] = hx;
        }
        report["audio"] = std::move(audio);
    }

    JsonValue trace_streams;
    auto check_trace = [&](const char *filename, size_t per_frame) {
        const fs::path p = dir / filename;
        if (!fs::is_regular_file(p, ec)) return;
        const uint64_t bytes = fs::file_size(p, ec);
        JsonValue item;
        item["bytes"] = bytes;
        item["frames"] = per_frame ? (bytes / per_frame) : 0;
        item["aligned"] = per_frame ? ((bytes % per_frame) == 0 && (bytes / per_frame) == frame_count) : false;
        if (hash_streams) {
            bool ok = false;
            auto hx = detail::sha256_file_stream(p, ok);
            if (ok) item["sha256"] = hx;
        }
        trace_streams[filename] = std::move(item);
    };
    check_trace("cgram.bin", 512);
    check_trace("oam.bin", 544);
    check_trace("windows.bin", 896);
    check_trace("fixed.bin", 896);
    for (const char *axis : {"bg1x.bin", "bg1y.bin", "bg2x.bin", "bg2y.bin",
                            "bg3x.bin", "bg3y.bin", "bg4x.bin", "bg4y.bin"}) {
        check_trace(axis, 448);
    }
    for (const char *csv : {"log.csv", "color.csv"}) {
        const fs::path p = dir / csv;
        if (fs::is_regular_file(p, ec)) {
            JsonValue item;
            item["bytes"] = fs::file_size(p, ec);
            item["lines"] = detail::count_lines_fast(p);
            trace_streams[csv] = std::move(item);
        }
    }
    if (!trace_streams.as_object().empty()) report["trace_streams"] = std::move(trace_streams);
    return true;
}

struct WorstFrameRecord {
    uint32_t port_frame = 0;
    uint32_t snes_frame = 0;
    uint64_t abs_err = 0;
    uint64_t sq_err = 0;
    bool has_diff = false;
    uint16_t min_x = 0, min_y = 0, max_x = 0, max_y = 0;
    std::vector<uint8_t> port_rgb;
    std::vector<uint8_t> snes_rgb;
    std::string diff_bmp;
};

struct SnesCompareRange {
    std::string name;
    std::filesystem::path dump_dir;
    uint32_t port_first = 0;
    uint32_t snes_first = 0;
    uint32_t count = 0;

    // Open stream & accumulators
    std::ifstream frames_in;
    std::vector<uint8_t> snes_buf;
    uint64_t next_file_frame = 0;
    uint64_t frames_compared = 0;
    uint64_t diff_frames = 0;
    uint64_t port_black_frames = 0, snes_black_frames = 0;
    uint64_t abs_err_sum = 0;
    uint64_t abs_r_sum = 0, abs_g_sum = 0, abs_b_sum = 0;
    uint64_t sq_err_sum = 0;
    uint64_t sq_r_sum = 0, sq_g_sum = 0, sq_b_sum = 0;
    int64_t signed_r_sum = 0, signed_g_sum = 0, signed_b_sum = 0;
    uint64_t exact_pixels = 0;
    uint64_t q3_pixels = 0;
    double worst_frame_q3_frac = 1.0;
    uint32_t worst_q3_frame = 0;
    uint32_t max_channel_err = 0;
    uint32_t max_channel_err_frame = 0;
    uint32_t first_different = UINT32_MAX, worst_frame = 0, best_frame = 0;
    uint64_t worst_abs = 0, worst_sq = 0, best_abs = UINT64_MAX;
    bool worst_has_diff = false;
    uint16_t worst_min_x = 0, worst_min_y = 0, worst_max_x = 0, worst_max_y = 0;
    std::vector<double> frame_maes;
    std::vector<double> frame_psnrs;
    std::vector<double> frame_luma_diffs;
    std::vector<double> port_lumas, snes_lumas;
    std::array<bool, 256> port_peaks{};
    std::array<bool, 256> snes_peaks{};
    uint64_t port_prev_sum = 0, snes_prev_sum = 0;
    bool have_prev_luma = false;
    double port_max_luma_step = 0.0, snes_max_luma_step = 0.0;
    double max_frame_luma_diff = 0.0;
    uint32_t worst_luma_frame = 0;
    std::vector<WorstFrameRecord> top_worst;
    std::string worst_diff_bmp;
};

class SnesComparator {
public:
    std::filesystem::path default_dump_dir;
    std::filesystem::path diff_dir;
    std::filesystem::path csv_path;
    std::filesystem::path audio_csv_path;
    std::filesystem::path baseline_path;
    JsonValue baseline_doc;
    std::ofstream csv_out;
    std::vector<SnesCompareRange> ranges;
    bool compare_audio = false;
    bool live = false;
    bool has_roi = false;
    uint32_t roi_x = 0, roi_y = 0;
    uint32_t roi_w = SnesDumpLayout::kWidth, roi_h = SnesDumpLayout::kHeight;
    uint32_t stride = 1, live_frames = 0;
    uint32_t top_diffs = 1;
    uint32_t diff_scale = 4;
    std::vector<double> source_envelopes;
    int32_t source_audio_peak = 0;
    uint64_t source_audio_clipped = 0;
    uint32_t audio_first = 0;
    uint32_t audio_count = 0;
    double min_psnr = -1.0;
    double min_channel_psnr = -1.0;
    double max_channel_psnr_spread = -1.0;
    double min_p01_psnr = -1.0;
    double min_p05_psnr = -1.0;
    double min_p10_psnr = -1.0;
    double min_p25_psnr = -1.0;
    double min_p50_psnr = -1.0;
    double min_p75_psnr = -1.0;
    double min_p90_psnr = -1.0;
    double max_mae = -1.0;
    double max_channel_mae = -1.0;
    double max_channel_mae_spread = -1.0;
    double max_mean_rmse = -1.0;
    double max_p25_mae = -1.0;
    double max_p50_mae = -1.0;
    double max_p75_mae = -1.0;
    double max_p90_mae = -1.0;
    double max_p95_mae = -1.0;
    double max_p99_mae = -1.0;
    double min_worst_psnr = -1.0;
    double max_worst_mae = -1.0;
    double max_worst_bbox_frac = -1.0;
    double min_exact_frac = -1.0;
    double min_exact_frame_frac = -1.0;
    double min_q3_frac = -1.0;
    double min_worst_q3_frac = -1.0;
    double min_audio_corr = -2.0;
    double min_rms_ratio = -1.0;
    double max_rms_ratio = -1.0;
    double min_rms_p10_ratio = -1.0;
    double max_rms_p10_ratio = -1.0;
    double min_rms_p25_ratio = -1.0;
    double max_rms_p25_ratio = -1.0;
    double min_rms_p50_ratio = -1.0;
    double max_rms_p50_ratio = -1.0;
    double min_rms_p95_ratio = -1.0;
    double max_rms_p95_ratio = -1.0;
    double min_rms_max_ratio = -1.0;
    double max_rms_max_ratio = -1.0;
    double min_peak_ratio = -1.0;
    double max_peak_ratio = -1.0;
    double min_active_rms_ratio = -1.0;
    double max_active_rms_ratio = -1.0;
    double min_active_audio_frac = -1.0;
    double max_audio_mean_rms_diff = -1.0;
    double max_audio_p50_rms_diff = -1.0;
    double max_audio_p95_rms_diff = -1.0;
    double max_audio_max_rms_diff = -1.0;
    double max_psnr_drop = -1.0;
    double max_channel_psnr_drop = -1.0;
    double max_channel_psnr_spread_increase = -1.0;
    double max_channel_mae_spread_increase = -1.0;
    double max_p01_psnr_drop = -1.0;
    double max_p05_psnr_drop = -1.0;
    double max_p10_psnr_drop = -1.0;
    double max_p25_psnr_drop = -1.0;
    double max_p50_psnr_drop = -1.0;
    double max_p75_psnr_drop = -1.0;
    double max_p90_psnr_drop = -1.0;
    double max_worst_psnr_drop = -1.0;
    double max_mae_increase = -1.0;
    double max_p25_mae_increase = -1.0;
    double max_p75_mae_increase = -1.0;
    double max_p90_mae_increase = -1.0;
    double max_p95_mae_increase = -1.0;
    double max_p50_luma_diff_increase = -1.0;
    double max_p95_luma_diff_increase = -1.0;
    double max_rmse_increase = -1.0;
    double max_exact_frac_drop = -1.0;
    double max_q3_frac_drop = -1.0;
    double max_luma_corr_drop = -1.0;
    double max_audio_corr_drop = -1.0;
    double max_rms_ratio_drift = -1.0;
    double max_rms_p50_ratio_drift = -1.0;
    double max_rms_p95_ratio_drift = -1.0;
    double max_rms_max_ratio_drift = -1.0;
    double max_active_rms_ratio_drift = -1.0;
    double max_peak_ratio_drift = -1.0;
    double max_audio_mean_rms_diff_increase = -1.0;
    double max_audio_p50_rms_diff_increase = -1.0;
    double max_audio_p95_rms_diff_increase = -1.0;
    double max_channel_bias = -1.0;
    double max_luma_diff = -1.0;
    double max_p50_luma_diff = -1.0;
    double max_p95_luma_diff = -1.0;
    double max_frame_luma_diff = -1.0;
    double max_luma_std_diff = -1.0;
    double max_luma_step_delta = -1.0;
    double min_luma_corr = -2.0;
    int max_video_lag = -1;
    int max_audio_lag = -1;
    int64_t max_audio_clip = -1;
    int64_t min_audio_peak = -1;
    int64_t max_audio_peak = -1;
    int64_t max_audio_silent_frames = -1;
    int64_t max_audio_silence_delta = -1;
    int64_t max_diff_frames = -1;
    int64_t min_exact_frames = -1;
    int64_t min_nonblack_frames = -1;
    int64_t max_black_frame_delta = -1;
    int64_t max_channel_err_limit = -1;
    int64_t min_peak_levels = -1;

    size_t roi_pixels() const { return size_t(roi_w) * size_t(roi_h); }
    size_t roi_bytes() const { return roi_pixels() * 3; }

    static bool parse_roi_spec(const std::string &spec, uint32_t &x, uint32_t &y,
                               uint32_t &w, uint32_t &h, std::string &err) {
        std::vector<std::string> parts;
        std::stringstream ss(spec);
        std::string item;
        while (std::getline(ss, item, ':')) parts.push_back(item);
        if (parts.size() != 4 || spec.empty() || spec.back() == ':') {
            err = "expected --snes-roi X:Y:W:H within 256x224";
            return false;
        }
        auto parse_u = [](const std::string &s, uint32_t &v) {
            if (s.empty()) return false;
            uint64_t t = 0;
            for (char c : s) {
                if (c < '0' || c > '9') return false;
                t = t * 10 + uint64_t(c - '0');
                if (t > 10000) return false;
            }
            v = static_cast<uint32_t>(t);
            return true;
        };
        if (!parse_u(parts[0], x) || !parse_u(parts[1], y) ||
            !parse_u(parts[2], w) || !parse_u(parts[3], h) ||
            !w || !h || x >= SnesDumpLayout::kWidth || y >= SnesDumpLayout::kHeight ||
            w > SnesDumpLayout::kWidth - x || h > SnesDumpLayout::kHeight - y) {
            err = "invalid --snes-roi bounds (must fit inside 256x224 with W>=1, H>=1): " + spec;
            return false;
        }
        return true;
    }

    static bool parse_double_opt(const std::string &s, double &out, double lo, double hi) {
        if (s.empty()) return false;
        try {
            size_t pos = 0;
            const double v = std::stod(s, &pos);
            if (pos != s.size() || !std::isfinite(v) || v < lo || v > hi) return false;
            out = v;
            return true;
        } catch (...) {
            return false;
        }
    }
    std::array<uint8_t, 256> q3_lut{};
    std::array<uint32_t, SnesDumpLayout::kHeight> row_lut{};
    std::array<uint32_t, SnesDumpLayout::kWidth> col_lut{};
    uint32_t cached_w = 0, cached_h = 0;

    SnesComparator() {
        for (int i = 0; i < 256; ++i) {
            q3_lut[static_cast<size_t>(i)] = static_cast<uint8_t>((i * 7 + 127) / 255);
        }
    }

    static bool parse_range_spec(const std::string &spec, const std::filesystem::path &fallback_dir,
                                 SnesCompareRange &out, std::string &err) {
        // Format: NAME:PORT_FIRST:SNES_FIRST:COUNT[@ALT_DUMP_DIR]
        const auto at = spec.find('@');
        const std::string core = at == std::string::npos ? spec : spec.substr(0, at);
        out.dump_dir = at == std::string::npos ? fallback_dir : board_path_utf8(spec.substr(at + 1));
        std::vector<std::string> parts;
        std::stringstream ss(core);
        std::string item;
        while (std::getline(ss, item, ':')) parts.push_back(item);
        if (parts.size() != 4 || parts[0].empty() || core.back() == ':' ||
            (at != std::string::npos && at + 1 == spec.size())) {
            err = "expected --snes-range NAME:PORT_FIRST:SNES_FIRST:COUNT[@ALT_DUMP_DIR]";
            return false;
        }
        auto parse_u32 = [](const std::string &s, uint32_t &v) -> bool {
            if (s.empty()) return false;
            uint64_t tmp = 0;
            for (char c : s) {
                if (c < '0' || c > '9') return false;
                tmp = tmp * 10 + static_cast<uint64_t>(c - '0');
                if (tmp > UINT32_MAX) return false;
            }
            v = static_cast<uint32_t>(tmp);
            return true;
        };
        out.name = parts[0];
        if (!parse_u32(parts[1], out.port_first) || !parse_u32(parts[2], out.snes_first) ||
            !parse_u32(parts[3], out.count) || !out.count ||
            out.count > UINT32_MAX - std::max(out.port_first, out.snes_first)) {
            err = "invalid integer bounds in --snes-range: " + spec;
            return false;
        }
        return true;
    }

    static bool load_scenes_file(const std::filesystem::path &scenes_path,
                                 const std::filesystem::path &fallback_dir,
                                 std::vector<SnesCompareRange> &out, std::string &err) {
        std::string text;
        JsonValue doc;
        if (!read_text_file(board_path_text(scenes_path), text, err) || !parse_json(text, doc, err)) {
            err = "invalid --snes-scenes JSON: " + err;
            return false;
        }
        if (!doc.is_object() || doc.at("schema_version").as_string() != "boothush.snes_scenes.v1" ||
            !doc.at("scenes").is_array()) {
            err = "--snes-scenes requires schema_version boothush.snes_scenes.v1 and a scenes array";
            return false;
        }
        const auto &scenes = doc.at("scenes").as_array();
        if (scenes.empty() || scenes.size() > 128) {
            err = "--snes-scenes requires 1..128 scenes";
            return false;
        }
        const auto base_dir = scenes_path.parent_path();
        for (const auto &sc : scenes) {
            if (!sc.is_object()) {
                err = "each entry in --snes-scenes must be an object";
                return false;
            }
            for (const auto &[k, _] : sc.as_object()) {
                if (k != "name" && k != "port_first" && k != "snes_first" && k != "count" && k != "dump_dir") {
                    err = "unknown scene field in --snes-scenes: " + k;
                    return false;
                }
            }
            const auto &name = sc.at("name").as_string();
            if (name.empty() || !sc.at("port_first").is_int() || !sc.at("count").is_int()) {
                err = "each scene requires non-empty name, integer port_first, and integer count";
                return false;
            }
            const int64_t pf = sc.at("port_first").as_int(-1);
            const int64_t sf = sc.has("snes_first") ? sc.at("snes_first").as_int(-1) : pf;
            const int64_t cnt = sc.at("count").as_int(-1);
            if (pf < 0 || pf > int64_t(UINT32_MAX) || sf < 0 || sf > int64_t(UINT32_MAX) ||
                cnt <= 0 || cnt > int64_t(UINT32_MAX) ||
                uint64_t(cnt) > uint64_t(UINT32_MAX) - uint64_t(std::max(pf, sf))) {
                err = "invalid bounds in --snes-scenes entry '" + name + "'";
                return false;
            }
            SnesCompareRange r;
            r.name = name;
            r.port_first = static_cast<uint32_t>(pf);
            r.snes_first = static_cast<uint32_t>(sf);
            r.count = static_cast<uint32_t>(cnt);
            if (sc.has("dump_dir")) {
                const auto &dd = sc.at("dump_dir").as_string();
                if (dd.empty()) {
                    err = "empty dump_dir in --snes-scenes entry '" + name + "'";
                    return false;
                }
                const auto p = board_path_utf8(dd);
                r.dump_dir = p.is_absolute() || base_dir.empty() ? p : (base_dir / p);
            } else {
                r.dump_dir = fallback_dir;
            }
            out.push_back(std::move(r));
        }
        return true;
    }

    static bool load_baseline_file(const std::filesystem::path &path, JsonValue &out, std::string &err) {
        std::string text;
        if (!read_text_file(board_path_text(path), text, err) || !parse_json(text, out, err)) {
            err = "invalid --snes-baseline JSON: " + err;
            return false;
        }
        if (!out.is_object() || out.at("schema_version").as_string() != "boothush.snes_comparison.v1" ||
            !out.at("segments").is_object()) {
            err = "--snes-baseline requires a boothush.snes_comparison.v1 JSON report";
            return false;
        }
        return true;
    }

    void prepare_luts(uint32_t w, uint32_t h) {
        if (cached_w == w && cached_h == h) return;
        cached_w = w;
        cached_h = h;
        for (uint32_t y = 0; y < SnesDumpLayout::kHeight; ++y) {
            const uint32_t r = h == SnesDumpLayout::kHeight ? y : (y * h + SnesDumpLayout::kHeight - 1) / SnesDumpLayout::kHeight;
            row_lut[y] = std::min(r, h - 1);
        }
        for (uint32_t x = 0; x < SnesDumpLayout::kWidth; ++x) {
            const uint32_t c = w == SnesDumpLayout::kWidth ? x : (x * w + SnesDumpLayout::kWidth - 1) / SnesDumpLayout::kWidth;
            col_lut[x] = std::min(c, w - 1);
        }
    }

    bool open(uint32_t max_port_frames, std::string &err) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (live) {
            if (!max_port_frames || !stride || (stride != 1 && compare_audio)) {
                err = "live comparison requires a whole 60 Hz sample and stride 1 for audio";
                return false;
            }
            live_frames = max_port_frames;
            if (ranges.empty()) {
                SnesCompareRange r;
                r.name = "full";
                r.count = live_frames;
                ranges.push_back(std::move(r));
            }
        }
        if (ranges.empty()) {
            const fs::path frames_path = default_dump_dir / "frames.rgb";
            if (!fs::is_regular_file(frames_path, ec)) {
                err = "missing SNES frames.rgb in " + board_path_text(default_dump_dir);
                return false;
            }
            const uint64_t avail = fs::file_size(frames_path, ec) / SnesDumpLayout::kFrameBytes;
            const uint32_t count = static_cast<uint32_t>(std::min<uint64_t>(avail, max_port_frames ? max_port_frames : avail));
            if (!count) {
                err = "SNES frames.rgb has zero frames";
                return false;
            }
            SnesCompareRange r;
            r.name = "full";
            r.dump_dir = default_dump_dir;
            r.port_first = 0;
            r.snes_first = 0;
            r.count = count;
            ranges.push_back(std::move(r));
        }
        std::set<std::string> names;
        for (auto &r : ranges) {
            if (!names.insert(r.name).second) {
                err = "duplicate SNES range name: " + r.name;
                return false;
            }
            if (r.dump_dir.empty()) r.dump_dir = default_dump_dir;
            if (live) {
                if (r.dump_dir != default_dump_dir || r.snes_first != r.port_first ||
                    r.count + r.port_first > live_frames ||
                    ((uint64_t(r.port_first) + stride - 1) / stride) * stride >= r.port_first + r.count) {
                    err = "live ranges need aligned timelines, at least one sample and no alternate dump";
                    return false;
                }
                continue;
            }
            const fs::path fp = r.dump_dir / "frames.rgb";
            const uint64_t sz = fs::file_size(fp, ec);
            if (ec || (sz % SnesDumpLayout::kFrameBytes) != 0) {
                err = "invalid SNES frames.rgb: " + board_path_text(fp);
                return false;
            }
            const uint64_t avail = sz / SnesDumpLayout::kFrameBytes;
            if (r.snes_first >= avail || r.count > avail - r.snes_first) {
                err = "range '" + r.name + "' exceeds SNES frames.rgb frame count";
                return false;
            }
            r.frames_in.open(fp, std::ios::binary);
            if (!r.frames_in) {
                err = "cannot open SNES frames.rgb: " + board_path_text(fp);
                return false;
            }
            if (stride > 1 &&
                ((uint64_t(r.port_first) + stride - 1) / stride) * stride >= uint64_t(r.port_first) + r.count) {
                err = "range '" + r.name + "' contains no frames matching --snes-stride";
                return false;
            }
            r.snes_buf.resize(SnesDumpLayout::kFrameBytes);
            if (r.snes_first > 0) {
                r.frames_in.seekg(static_cast<std::streamoff>(uint64_t(r.snes_first) * SnesDumpLayout::kFrameBytes),
                                  std::ios::beg);
            }
            r.next_file_frame = r.snes_first;
        }
        if (!csv_path.empty()) {
            if (fs::exists(csv_path, ec)) {
                err = "refusing to overwrite existing CSV: " + board_path_text(csv_path);
                return false;
            }
            csv_out.open(csv_path, std::ios::binary | std::ios::trunc);
            if (!csv_out) {
                err = "cannot open SNES CSV output: " + board_path_text(csv_path);
                return false;
            }
            csv_out << "segment,port_frame,snes_frame,mae,psnr_db,exact_frac,q3_frac,max_channel_err,port_peak,snes_peak\n";
            csv_out << std::fixed << std::setprecision(6);
        }
        if (!audio_csv_path.empty()) {
            if (!compare_audio) {
                err = "--snes-audio-csv requires audio comparison (--snes-audio or --port-wav)";
                return false;
            }
            if (fs::exists(audio_csv_path, ec)) {
                err = "refusing to overwrite existing audio CSV: " + board_path_text(audio_csv_path);
                return false;
            }
        }
        return true;
    }

    uint32_t max_requested_port_frame() const {
        if (live) return live_frames;
        uint32_t m = 0;
        for (const auto &r : ranges) m = std::max(m, r.port_first + r.count);
        return m;
    }

    bool observe_frame(uint32_t port_frame_idx, const uint8_t *port_rgb, uint32_t w, uint32_t h,
                       std::string &err, const uint8_t *live_rgb = nullptr) {
        // Overlapping segments frequently examine the same frame. Compute its
        // pixel statistics once, retaining independent temporal state per range.
        struct Stats {
            uint64_t abs_err_sum = 0, abs_r = 0, abs_g = 0, abs_b = 0, sq_err_sum = 0, sq_r = 0, sq_g = 0, sq_b = 0, exact_pixels = 0, q3_pixels = 0;
            int64_t signed_r = 0, signed_g = 0, signed_b = 0;
            uint32_t max_channel_err = 0;
            uint8_t p_peak = 0, s_peak = 0;
            uint64_t p_sum = 0, s_sum = 0;
            uint16_t min_x = UINT16_MAX, min_y = UINT16_MAX, max_x = 0, max_y = 0;
        } stats;
        const SnesCompareRange *cached = nullptr;
        uint32_t cached_idx = 0;
        const uint8_t *cached_ref = nullptr;
        const bool native_256 = (w == SnesDumpLayout::kWidth && h == SnesDumpLayout::kHeight);
        for (auto &r : ranges) {
            if (port_frame_idx < r.port_first || port_frame_idx >= r.port_first + r.count) continue;
            const uint32_t snes_idx = r.snes_first + (port_frame_idx - r.port_first);
            if (!cached || cached_idx != snes_idx || cached->dump_dir != r.dump_dir) {
                cached = &r;
                cached_idx = snes_idx;
                const uint8_t *ref = live_rgb;
                if (!ref) {
                    if (r.next_file_frame != snes_idx) {
                        r.frames_in.clear();
                        r.frames_in.seekg(static_cast<std::streamoff>(
                            uint64_t(snes_idx) * SnesDumpLayout::kFrameBytes), std::ios::beg);
                    }
                    if (!r.frames_in.read(reinterpret_cast<char *>(r.snes_buf.data()),
                                           static_cast<std::streamsize>(r.snes_buf.size()))) {
                        err = "failed reading SNES reference frame in range " + r.name;
                        return false;
                    }
                    r.next_file_frame = uint64_t(snes_idx) + 1;
                    ref = r.snes_buf.data();
                }
                cached_ref = ref;
                stats = {};
                auto &[abs_sum, ar, ag, ab, sq_sum, sqr, sqg, sqb, exact, q3, sr, sg, sb, max_diff, p_peak, s_peak, p_sum, s_sum, dmin_x, dmin_y, dmax_x, dmax_y] = stats;
                if (native_256 && !has_roi) {
                    constexpr size_t kPixels = size_t(SnesDumpLayout::kWidth) * SnesDumpLayout::kHeight;
                    const uint8_t *pp = port_rgb;
                    const uint8_t *sp = ref;
                    for (size_t i = 0; i < kPixels; ++i, pp += 3, sp += 3) {
                        const int r0 = pp[0], g0 = pp[1], b0 = pp[2];
                        const int r1 = sp[0], g1 = sp[1], b1 = sp[2];
                        sr += (r0 - r1); sg += (g0 - g1); sb += (b0 - b1);
                        const int dr = r0 >= r1 ? r0 - r1 : r1 - r0;
                        const int dg = g0 >= g1 ? g0 - g1 : g1 - g0;
                        const int db = b0 >= b1 ? b0 - b1 : b1 - b0;
                        ar += uint64_t(dr); ag += uint64_t(dg); ab += uint64_t(db);
                        abs_sum += uint64_t(dr + dg + db);
                        const uint64_t dr2 = uint64_t(dr * dr), dg2 = uint64_t(dg * dg), db2 = uint64_t(db * db);
                        sqr += dr2; sqg += dg2; sqb += db2;
                        sq_sum += dr2 + dg2 + db2;
                        const uint32_t mx = static_cast<uint32_t>(dr >= dg ? (dr >= db ? dr : db) : (dg >= db ? dg : db));
                        if (mx > max_diff) max_diff = mx;
                        if ((dr | dg | db) == 0) {
                            ++exact;
                        } else {
                            const uint16_t px = static_cast<uint16_t>(i & 255u);
                            const uint16_t py = static_cast<uint16_t>(i >> 8);
                            if (px < dmin_x) dmin_x = px;
                            if (px > dmax_x) dmax_x = px;
                            if (py < dmin_y) dmin_y = py;
                            if (py > dmax_y) dmax_y = py;
                        }
                        if (q3_lut[r0] == q3_lut[r1] && q3_lut[g0] == q3_lut[g1] && q3_lut[b0] == q3_lut[b1]) ++q3;
                        const uint8_t pm = static_cast<uint8_t>(r0 >= g0 ? (r0 >= b0 ? r0 : b0) : (g0 >= b0 ? g0 : b0));
                        const uint8_t sm = static_cast<uint8_t>(r1 >= g1 ? (r1 >= b1 ? r1 : b1) : (g1 >= b1 ? g1 : b1));
                        if (pm > p_peak) p_peak = pm;
                        if (sm > s_peak) s_peak = sm;
                        p_sum += uint64_t(r0 + g0 + b0);
                        s_sum += uint64_t(r1 + g1 + b1);
                    }
                } else {
                    if (!native_256) prepare_luts(w, h);
                    const uint32_t y_end = roi_y + roi_h;
                    const uint32_t x_end = roi_x + roi_w;
                    for (uint32_t y = roi_y; y < y_end; ++y) {
                        const uint8_t *port_row = port_rgb + size_t(native_256 ? y : row_lut[y]) * w * 3;
                        const uint8_t *snes_row = ref + size_t(y) * SnesDumpLayout::kWidth * 3;
                        for (uint32_t x = roi_x; x < x_end; ++x) {
                            const uint8_t *pp = port_row + size_t(native_256 ? x : col_lut[x]) * 3;
                            const uint8_t *sp = snes_row + size_t(x) * 3;
                            sr += int(pp[0]) - int(sp[0]);
                            sg += int(pp[1]) - int(sp[1]);
                            sb += int(pp[2]) - int(sp[2]);
                            const int dr = std::abs(int(pp[0]) - int(sp[0]));
                            const int dg = std::abs(int(pp[1]) - int(sp[1]));
                            const int db = std::abs(int(pp[2]) - int(sp[2]));
                            ar += uint64_t(dr); ag += uint64_t(dg); ab += uint64_t(db);
                            abs_sum += uint64_t(dr + dg + db);
                            const uint64_t dr2 = uint64_t(dr * dr), dg2 = uint64_t(dg * dg), db2 = uint64_t(db * db);
                            sqr += dr2; sqg += dg2; sqb += db2;
                            sq_sum += dr2 + dg2 + db2;
                            const uint32_t mx = static_cast<uint32_t>(std::max({dr, dg, db}));
                            if (mx > max_diff) max_diff = mx;
                            if ((dr | dg | db) == 0) {
                                ++exact;
                            } else {
                                const uint16_t px = static_cast<uint16_t>(x), py = static_cast<uint16_t>(y);
                                if (px < dmin_x) dmin_x = px;
                                if (px > dmax_x) dmax_x = px;
                                if (py < dmin_y) dmin_y = py;
                                if (py > dmax_y) dmax_y = py;
                            }
                            if (q3_lut[pp[0]] == q3_lut[sp[0]] &&
                                q3_lut[pp[1]] == q3_lut[sp[1]] &&
                                q3_lut[pp[2]] == q3_lut[sp[2]]) {
                                ++q3;
                            }
                            p_peak = std::max({p_peak, pp[0], pp[1], pp[2]});
                            s_peak = std::max({s_peak, sp[0], sp[1], sp[2]});
                            p_sum += uint64_t(pp[0]) + pp[1] + pp[2];
                            s_sum += uint64_t(sp[0]) + sp[1] + sp[2];
                        }
                    }
                }
            }
            const double frame_bytes_d = double(roi_bytes());
            r.abs_err_sum += stats.abs_err_sum;
            r.abs_r_sum += stats.abs_r;
            r.abs_g_sum += stats.abs_g;
            r.abs_b_sum += stats.abs_b;
            r.sq_err_sum += stats.sq_err_sum;
            r.sq_r_sum += stats.sq_r;
            r.sq_g_sum += stats.sq_g;
            r.sq_b_sum += stats.sq_b;
            r.signed_r_sum += stats.signed_r;
            r.signed_g_sum += stats.signed_g;
            r.signed_b_sum += stats.signed_b;
            r.exact_pixels += stats.exact_pixels;
            r.q3_pixels += stats.q3_pixels;
            const double frame_q3_frac = roi_pixels() ? double(stats.q3_pixels) / double(roi_pixels()) : 1.0;
            if (!r.frames_compared || frame_q3_frac < r.worst_frame_q3_frac) {
                r.worst_frame_q3_frac = frame_q3_frac;
                r.worst_q3_frame = port_frame_idx;
            }
            r.frame_maes.push_back(double(stats.abs_err_sum) / frame_bytes_d);
            const double f_mse = double(stats.sq_err_sum) / frame_bytes_d;
            r.frame_psnrs.push_back(f_mse > 0.0 ? 10.0 * std::log10((255.0 * 255.0) / f_mse) : 99.0);
            if (stats.max_channel_err > r.max_channel_err) {
                r.max_channel_err = stats.max_channel_err;
                r.max_channel_err_frame = port_frame_idx;
            }
            const bool frame_has_diff = stats.abs_err_sum > 0;
            if (frame_has_diff) {
                ++r.diff_frames;
                if (r.first_different == UINT32_MAX) r.first_different = port_frame_idx;
            }
            if (!r.frames_compared || stats.abs_err_sum < r.best_abs) {
                r.best_abs = stats.abs_err_sum;
                r.best_frame = port_frame_idx;
            }
            if (!r.frames_compared || stats.abs_err_sum > r.worst_abs) {
                r.worst_abs = stats.abs_err_sum;
                r.worst_sq = stats.sq_err_sum;
                r.worst_frame = port_frame_idx;
                r.worst_has_diff = frame_has_diff;
                if (frame_has_diff) {
                    r.worst_min_x = stats.min_x; r.worst_min_y = stats.min_y;
                    r.worst_max_x = stats.max_x; r.worst_max_y = stats.max_y;
                }
            }
            constexpr size_t kMaxTopWorst = 5;
            if (r.top_worst.size() < kMaxTopWorst || stats.abs_err_sum > r.top_worst.back().abs_err) {
                WorstFrameRecord rec;
                rec.port_frame = port_frame_idx;
                rec.snes_frame = snes_idx;
                rec.abs_err = stats.abs_err_sum;
                rec.sq_err = stats.sq_err_sum;
                rec.has_diff = frame_has_diff;
                if (frame_has_diff) {
                    rec.min_x = stats.min_x; rec.min_y = stats.min_y;
                    rec.max_x = stats.max_x; rec.max_y = stats.max_y;
                }
                if (!diff_dir.empty() && cached_ref) {
                    rec.snes_rgb.assign(cached_ref, cached_ref + SnesDumpLayout::kFrameBytes);
                    rec.port_rgb.resize(SnesDumpLayout::kFrameBytes);
                    if (native_256) {
                        std::memcpy(rec.port_rgb.data(), port_rgb, SnesDumpLayout::kFrameBytes);
                    } else {
                        prepare_luts(w, h);
                        for (uint32_t y = 0; y < SnesDumpLayout::kHeight; ++y) {
                            const uint8_t *pr = port_rgb + size_t(row_lut[y]) * w * 3;
                            uint8_t *dst = rec.port_rgb.data() + size_t(y) * SnesDumpLayout::kWidth * 3;
                            for (uint32_t x = 0; x < SnesDumpLayout::kWidth; ++x) {
                                const uint8_t *pp = pr + size_t(col_lut[x]) * 3;
                                dst[x * 3 + 0] = pp[0]; dst[x * 3 + 1] = pp[1]; dst[x * 3 + 2] = pp[2];
                            }
                        }
                    }
                }
                auto pos = std::find_if(r.top_worst.begin(), r.top_worst.end(),
                                        [&](const WorstFrameRecord &o) { return rec.abs_err > o.abs_err; });
                r.top_worst.insert(pos, std::move(rec));
                if (r.top_worst.size() > kMaxTopWorst) r.top_worst.pop_back();
            }
            const auto p_peak = stats.p_peak, s_peak = stats.s_peak;
            if (p_peak == 0) ++r.port_black_frames;
            if (s_peak == 0) ++r.snes_black_frames;
            const auto p_sum = stats.p_sum, s_sum = stats.s_sum;
            r.port_peaks[p_peak] = true;
            r.snes_peaks[s_peak] = true;
            if (r.have_prev_luma) {
                r.port_max_luma_step = std::max(r.port_max_luma_step,
                    std::abs(double(p_sum) - double(r.port_prev_sum)) / frame_bytes_d);
                r.snes_max_luma_step = std::max(r.snes_max_luma_step,
                    std::abs(double(s_sum) - double(r.snes_prev_sum)) / frame_bytes_d);
            }
            r.port_prev_sum = p_sum;
            r.snes_prev_sum = s_sum;
            const double fl_p = double(p_sum) / frame_bytes_d;
            const double fl_s = double(s_sum) / frame_bytes_d;
            const double fl_d = std::abs(fl_p - fl_s);
            if (!r.frames_compared || fl_d > r.max_frame_luma_diff) {
                r.max_frame_luma_diff = fl_d;
                r.worst_luma_frame = port_frame_idx;
            }
            r.frame_luma_diffs.push_back(fl_d);
            r.port_lumas.push_back(fl_p);
            r.snes_lumas.push_back(fl_s);
            r.have_prev_luma = true;
            ++r.frames_compared;
            if (csv_out.is_open()) {
                const double kPx = double(roi_pixels());
                const double fmae = double(stats.abs_err_sum) / frame_bytes_d;
                const double fmse = double(stats.sq_err_sum) / frame_bytes_d;
                const double fpsnr = fmse > 0.0 ? 10.0 * std::log10((255.0 * 255.0) / fmse) : 99.0;
                csv_out << detail::sanitize_stem(r.name) << ','
                        << port_frame_idx << ',' << snes_idx << ','
                        << fmae << ',' << fpsnr << ','
                        << (double(stats.exact_pixels) / kPx) << ','
                        << (double(stats.q3_pixels) / kPx) << ','
                        << stats.max_channel_err << ','
                        << uint32_t(p_peak) << ',' << uint32_t(s_peak) << '\n';
            }
        }
        return true;
    }

    bool write_worst_diffs(std::string &err) {
        if (csv_out.is_open()) {
            csv_out.flush();
            const bool ok = !csv_out.fail();
            csv_out.close();
            if (!ok) { err = "failed writing SNES CSV output: " + board_path_text(csv_path); return false; }
        }
        if (diff_dir.empty()) return true;
        std::error_code ec;
        std::filesystem::create_directories(diff_dir, ec);
        if (ec) { err = "cannot create diff directory: " + board_path_text(diff_dir); return false; }
        const size_t emit_n = std::clamp<size_t>(top_diffs, 1, 5);
        for (auto &r : ranges) {
            if (!r.frames_compared) continue;
            const size_t lim = std::min(emit_n, r.top_worst.size());
            for (size_t k = 0; k < lim; ++k) {
                auto &rec = r.top_worst[k];
                if (rec.port_rgb.size() != SnesDumpLayout::kFrameBytes ||
                    rec.snes_rgb.size() != SnesDumpLayout::kFrameBytes) continue;
                const auto filename = detail::sanitize_stem(r.name) + "_f" + std::to_string(rec.port_frame) + ".bmp";
                const auto out_path = diff_dir / filename;
                if (!detail::write_snes_diff_bmp(out_path, rec.snes_rgb.data(), rec.port_rgb.data(), err, diff_scale))
                    return false;
                rec.diff_bmp = board_path_text(out_path);
                if (k == 0) r.worst_diff_bmp = rec.diff_bmp;
            }
        }
        return true;
    }

    JsonValue build_report(const std::vector<int16_t> *port_mono_pcm = nullptr,
                           const std::filesystem::path *port_wav_path = nullptr,
                           std::string *audio_err = nullptr) const {
        JsonValue doc;
        doc["schema_version"] = "boothush.snes_comparison.v1";
        doc["status"] = "ok";
        doc["default_dump_dir"] = board_path_text(default_dump_dir);
        if (!csv_path.empty()) doc["csv_path"] = board_path_text(csv_path);
        if (!diff_dir.empty()) doc["diff_scale"] = uint64_t(diff_scale);
        if (live) {
            doc["source"] = "stdin-rgb24-s16le";
            doc["timeline_frames"] = uint64_t(live_frames);
            doc["stride"] = uint64_t(stride);
        } else if (stride > 1) {
            doc["stride"] = uint64_t(stride);
        }
        if (has_roi) {
            JsonValue::Array ra;
            ra.emplace_back(uint64_t(roi_x));
            ra.emplace_back(uint64_t(roi_y));
            ra.emplace_back(uint64_t(roi_w));
            ra.emplace_back(uint64_t(roi_h));
            doc["roi"] = std::move(ra);
        }
        const double rbytes = double(roi_bytes());
        JsonValue segments;
        for (const auto &r : ranges) {
            JsonValue seg;
            seg["port_first"] = uint64_t(r.port_first);
            seg["snes_first"] = uint64_t(r.snes_first);
            seg["requested_frames"] = uint64_t(r.count);
            seg["frames_compared"] = r.frames_compared;
            seg["diff_frames"] = r.diff_frames;
            seg["exact_frames"] = r.frames_compared - r.diff_frames;
            seg["exact_frame_fraction"] = r.frames_compared ? double(r.frames_compared - r.diff_frames) / double(r.frames_compared) : 0.0;
            seg["port_black_frames"] = r.port_black_frames;
            seg["snes_black_frames"] = r.snes_black_frames;
            seg["port_nonblack_frames"] = r.frames_compared - r.port_black_frames;
            seg["snes_nonblack_frames"] = r.frames_compared - r.snes_black_frames;
            seg["black_frame_delta"] = int64_t(r.port_black_frames) - int64_t(r.snes_black_frames);
            if (r.first_different != UINT32_MAX) seg["first_different_port_frame"] = uint64_t(r.first_different);
            if (r.frames_compared) {
                seg["best_port_frame"] = uint64_t(r.best_frame);
                seg["min_frame_mae"] = double(r.best_abs) / rbytes;
                seg["worst_port_frame"] = uint64_t(r.worst_frame);
                seg["worst_snes_frame"] = uint64_t(r.worst_frame - r.port_first + r.snes_first);
                seg["worst_frame_mae"] = double(r.worst_abs) / rbytes;
                const double wmse = double(r.worst_sq) / rbytes;
                seg["worst_frame_psnr_db"] = wmse > 0.0 ? 10.0 * std::log10((255.0 * 255.0) / wmse) : 99.0;
                seg["worst_frame_q3_frac"] = r.worst_frame_q3_frac;
                seg["worst_q3_port_frame"] = uint64_t(r.worst_q3_frame);
                if (r.worst_has_diff) {
                    JsonValue::Array bb;
                    bb.emplace_back(uint64_t(r.worst_min_x));
                    bb.emplace_back(uint64_t(r.worst_min_y));
                    bb.emplace_back(uint64_t(r.worst_max_x));
                    bb.emplace_back(uint64_t(r.worst_max_y));
                    seg["worst_diff_bbox"] = std::move(bb);
                    const uint64_t bw = uint64_t(r.worst_max_x - r.worst_min_x + 1);
                    const uint64_t bh = uint64_t(r.worst_max_y - r.worst_min_y + 1);
                    seg["worst_diff_bbox_area_frac"] = roi_pixels() ? double(bw * bh) / double(roi_pixels()) : 0.0;
                } else {
                    seg["worst_diff_bbox_area_frac"] = 0.0;
                }
                if (!r.frame_maes.empty()) {
                    auto sorted_maes = r.frame_maes;
                    std::sort(sorted_maes.begin(), sorted_maes.end());
                    const auto pct = [&](double q) {
                        const size_t idx = std::min(sorted_maes.size() - 1,
                            static_cast<size_t>(std::floor(q * double(sorted_maes.size() - 1))));
                        return sorted_maes[idx];
                    };
                    seg["p25_frame_mae"] = pct(0.25);
                    seg["p50_frame_mae"] = pct(0.50);
                    seg["p75_frame_mae"] = pct(0.75);
                    seg["p90_frame_mae"] = pct(0.90);
                    seg["p95_frame_mae"] = pct(0.95);
                    seg["p99_frame_mae"] = pct(0.99);
                }
                if (!r.frame_psnrs.empty()) {
                    auto sorted_psnrs = r.frame_psnrs;
                    std::sort(sorted_psnrs.begin(), sorted_psnrs.end());
                    const auto ppct = [&](double q) {
                        const size_t idx = std::min(sorted_psnrs.size() - 1,
                            static_cast<size_t>(std::floor(q * double(sorted_psnrs.size() - 1))));
                        return sorted_psnrs[idx];
                    };
                    seg["p01_frame_psnr_db"] = ppct(0.01);
                    seg["p05_frame_psnr_db"] = ppct(0.05);
                    seg["p10_frame_psnr_db"] = ppct(0.10);
                    seg["p25_frame_psnr_db"] = ppct(0.25);
                    seg["p50_frame_psnr_db"] = ppct(0.50);
                    seg["p75_frame_psnr_db"] = ppct(0.75);
                    seg["p90_frame_psnr_db"] = ppct(0.90);
                }
                if (!r.worst_diff_bmp.empty()) seg["worst_diff_bmp"] = r.worst_diff_bmp;
                if (!r.top_worst.empty()) {
                    JsonValue::Array tw;
                    tw.reserve(r.top_worst.size());
                    for (const auto &rec : r.top_worst) {
                        JsonValue item;
                        item["port_frame"] = uint64_t(rec.port_frame);
                        item["snes_frame"] = uint64_t(rec.snes_frame);
                        item["mae"] = double(rec.abs_err) / rbytes;
                        const double rm = double(rec.sq_err) / rbytes;
                        item["psnr_db"] = rm > 0.0 ? 10.0 * std::log10((255.0 * 255.0) / rm) : 99.0;
                        if (rec.has_diff) {
                            JsonValue::Array bb;
                            bb.emplace_back(uint64_t(rec.min_x));
                            bb.emplace_back(uint64_t(rec.min_y));
                            bb.emplace_back(uint64_t(rec.max_x));
                            bb.emplace_back(uint64_t(rec.max_y));
                            item["diff_bbox"] = std::move(bb);
                        }
                        if (!rec.diff_bmp.empty()) item["diff_bmp"] = rec.diff_bmp;
                        tw.push_back(std::move(item));
                    }
                    seg["top_worst_frames"] = std::move(tw);
                }
            }
            const uint64_t pixels = r.frames_compared * uint64_t(roi_pixels());
            const double mean_abs = pixels ? double(r.abs_err_sum) / double(pixels * 3) : 0.0;
            const double mse = pixels ? double(r.sq_err_sum) / double(pixels * 3) : 0.0;
            const double psnr = mse > 0.0 ? 10.0 * std::log10((255.0 * 255.0) / mse) : 99.0;
            uint32_t pp = 0, sp = 0;
            for (bool b : r.port_peaks) if (b) ++pp;
            for (bool b : r.snes_peaks) if (b) ++sp;
            seg["mean_abs_channel_error_0_to_255"] = mean_abs;
            seg["mean_rmse"] = std::sqrt(mse);
            const double mr = pixels ? double(r.abs_r_sum) / double(pixels) : 0.0;
            const double mg = pixels ? double(r.abs_g_sum) / double(pixels) : 0.0;
            const double mb = pixels ? double(r.abs_b_sum) / double(pixels) : 0.0;
            JsonValue::Array cmae;
            cmae.emplace_back(mr);
            cmae.emplace_back(mg);
            cmae.emplace_back(mb);
            seg["channel_mae_rgb"] = std::move(cmae);
            const double max_cm = std::max({mr, mg, mb});
            const double min_cm = std::min({mr, mg, mb});
            seg["max_channel_mae"] = max_cm;
            seg["channel_mae_spread"] = max_cm - min_cm;
            auto ch_psnr = [pixels](uint64_t sq_c) {
                const double m = pixels ? double(sq_c) / double(pixels) : 0.0;
                return m > 0.0 ? 10.0 * std::log10((255.0 * 255.0) / m) : 99.0;
            };
            const double pr_db = ch_psnr(r.sq_r_sum);
            const double pg_db = ch_psnr(r.sq_g_sum);
            const double pb_db = ch_psnr(r.sq_b_sum);
            JsonValue::Array cpsnr;
            cpsnr.emplace_back(pr_db);
            cpsnr.emplace_back(pg_db);
            cpsnr.emplace_back(pb_db);
            const double min_ch_p = std::min({pr_db, pg_db, pb_db});
            const double max_ch_p = std::max({pr_db, pg_db, pb_db});
            seg["channel_psnr_rgb"] = std::move(cpsnr);
            seg["min_channel_psnr_db"] = min_ch_p;
            seg["channel_psnr_spread_db"] = max_ch_p - min_ch_p;
            const double br = pixels ? double(r.signed_r_sum) / double(pixels) : 0.0;
            const double bg = pixels ? double(r.signed_g_sum) / double(pixels) : 0.0;
            const double bb_v = pixels ? double(r.signed_b_sum) / double(pixels) : 0.0;
            JsonValue::Array bias;
            bias.emplace_back(br);
            bias.emplace_back(bg);
            bias.emplace_back(bb_v);
            seg["mean_channel_bias_rgb"] = std::move(bias);
            seg["max_channel_bias_abs"] = std::max({std::abs(br), std::abs(bg), std::abs(bb_v)});
            seg["max_channel_error"] = uint64_t(r.max_channel_err);
            if (r.max_channel_err > 0) seg["max_channel_err_port_frame"] = uint64_t(r.max_channel_err_frame);
            seg["psnr_db"] = psnr;
            seg["pixel_fraction_exact"] = pixels ? double(r.exact_pixels) / double(pixels) : 0.0;
            seg["pixel_fraction_after_3bit_quantization"] = pixels ? double(r.q3_pixels) / double(pixels) : 0.0;
            seg["port_distinct_peak_levels"] = uint64_t(pp);
            seg["snes_distinct_peak_levels"] = uint64_t(sp);
            seg["peak_levels_delta"] = int64_t(pp) - int64_t(sp);
            seg["port_max_luma_step"] = r.port_max_luma_step;
            seg["snes_max_luma_step"] = r.snes_max_luma_step;
            seg["max_luma_step_delta"] = r.port_max_luma_step - r.snes_max_luma_step;
            if (!r.port_lumas.empty()) {
                double pl = 0.0, sl = 0.0;
                for (double v : r.port_lumas) pl += v;
                for (double v : r.snes_lumas) sl += v;
                pl /= double(r.port_lumas.size());
                sl /= double(r.snes_lumas.size());
                double pvar = 0.0, svar = 0.0;
                for (double v : r.port_lumas) { const double d = v - pl; pvar += d * d; }
                for (double v : r.snes_lumas) { const double d = v - sl; svar += d * d; }
                const double pstd = std::sqrt(pvar / double(r.port_lumas.size()));
                const double sstd = std::sqrt(svar / double(r.snes_lumas.size()));
                seg["port_mean_luma"] = pl;
                seg["snes_mean_luma"] = sl;
                seg["port_luma_std"] = pstd;
                seg["snes_luma_std"] = sstd;
                seg["luma_std_diff"] = pstd - sstd;
                seg["mean_luma_diff"] = pl - sl;
                if (!r.frame_luma_diffs.empty()) {
                    auto sorted_ld = r.frame_luma_diffs;
                    std::sort(sorted_ld.begin(), sorted_ld.end());
                    const size_t idx50 = std::min(sorted_ld.size() - 1,
                        static_cast<size_t>(std::floor(0.50 * double(sorted_ld.size() - 1))));
                    const size_t idx95 = std::min(sorted_ld.size() - 1,
                        static_cast<size_t>(std::floor(0.95 * double(sorted_ld.size() - 1))));
                    seg["p50_frame_luma_diff"] = sorted_ld[idx50];
                    seg["p95_frame_luma_diff"] = sorted_ld[idx95];
                }
                seg["max_frame_luma_diff"] = r.max_frame_luma_diff;
                seg["worst_luma_port_frame"] = uint64_t(r.worst_luma_frame);
            }
            if (r.port_lumas.size() >= 2) {
                const double lc0 = detail::pearson_corr_lag(r.port_lumas, r.snes_lumas, 0);
                int best_vlag = 0;
                double best_lc = lc0;
                const int vmax = std::min<int>(5, static_cast<int>(r.port_lumas.size()) - 2);
                for (int d = 1; d <= vmax; ++d) {
                    for (int lag : {d, -d}) {
                        const double c = detail::pearson_corr_lag(r.port_lumas, r.snes_lumas, lag);
                        if (c > best_lc + 1e-6) {
                            best_lc = c;
                            best_vlag = lag;
                        }
                    }
                }
                seg["luma_correlation"] = lc0;
                seg["best_luma_lag_frames"] = int64_t(best_vlag);
                seg["best_luma_correlation"] = best_lc;
            }
            segments[r.name] = std::move(seg);
        }
        doc["segments"] = std::move(segments);

        if (compare_audio) {
            namespace fs = std::filesystem;
            const fs::path ap = default_dump_dir / "audio.pcm";
            std::string dummy;
            std::string &aerr = audio_err ? *audio_err : dummy;
            std::error_code ec;
            if (live || fs::is_regular_file(ap, ec)) {
                const uint64_t snes_audio_frames = live ? source_envelopes.size()
                    : fs::file_size(ap, ec) / SnesDumpLayout::kAudioFrameBytes;
                std::vector<double> port_env;
                int32_t port_peak = 0, snes_peak = 0;
                uint64_t port_clipped = 0, snes_clipped = 0;
                if (port_mono_pcm && !port_mono_pcm->empty()) {
                    const uint64_t port_frames = port_mono_pcm->size() / SnesDumpLayout::kAudioSamplesPerFrame;
                    const uint32_t count = audio_count ? audio_count
                        : static_cast<uint32_t>(std::min<uint64_t>(port_frames, snes_audio_frames));
                    if (audio_first < port_frames && audio_first < snes_audio_frames) {
                        const uint32_t n = static_cast<uint32_t>(
                            std::min<uint64_t>(count, std::min(port_frames, snes_audio_frames) - audio_first));
                        port_env.reserve(n);
                        for (uint32_t f = 0; f < n; ++f) {
                            double sum_sq = 0.0;
                            const size_t base = size_t(audio_first + f) * SnesDumpLayout::kAudioSamplesPerFrame;
                            for (size_t i = 0; i < SnesDumpLayout::kAudioSamplesPerFrame; ++i) {
                                const int32_t si = static_cast<int32_t>((*port_mono_pcm)[base + i]);
                                const int32_t mag = std::abs(si);
                                if (mag > port_peak) port_peak = mag;
                                if (mag >= 32767) ++port_clipped;
                                const double s = static_cast<double>(si);
                                sum_sq += s * s;
                            }
                            port_env.push_back(std::sqrt(sum_sq / double(SnesDumpLayout::kAudioSamplesPerFrame)));
                        }
                    }
                } else if (port_wav_path && !port_wav_path->empty()) {
                    const uint32_t count = audio_count ? audio_count
                        : static_cast<uint32_t>(snes_audio_frames > audio_first ? snes_audio_frames - audio_first : 0);
                    port_env = detail::wav_mono_envelopes(*port_wav_path, audio_first, count, aerr,
                                                          &port_peak, &port_clipped);
                }
                if (!port_env.empty()) {
                    std::vector<double> snes_env;
                    if (live) {
                        if (audio_first < source_envelopes.size()) {
                            const size_t avail = source_envelopes.size() - audio_first;
                            const size_t take = std::min(avail, port_env.size());
                            snes_env.assign(source_envelopes.begin() + audio_first,
                                            source_envelopes.begin() + audio_first + take);
                        }
                        snes_peak = source_audio_peak;
                        snes_clipped = source_audio_clipped;
                    } else {
                        snes_env = detail::snes_audio_envelopes(
                            ap, audio_first, static_cast<uint32_t>(port_env.size()), aerr,
                            &snes_peak, &snes_clipped);
                    }
                    if (!snes_env.empty()) {
                        const size_t n = std::min(port_env.size(), snes_env.size());
                        double psum = 0.0, ssum = 0.0, port_rms_max = 0.0, snes_rms_max = 0.0;
                        uint64_t port_silent = 0, snes_silent = 0;
                        double max_rms_diff = 0.0, sum_rms_diff = 0.0;
                        uint32_t worst_audio_f = audio_first;
                        std::vector<double> rms_diffs, active_ratios, p_sorted, s_sorted;
                        rms_diffs.reserve(n);
                        active_ratios.reserve(n);
                        p_sorted.reserve(n);
                        s_sorted.reserve(n);
                        for (size_t i = 0; i < n; ++i) {
                            psum += port_env[i];
                            ssum += snes_env[i];
                            p_sorted.push_back(port_env[i]);
                            s_sorted.push_back(snes_env[i]);
                            if (port_env[i] > port_rms_max) port_rms_max = port_env[i];
                            if (snes_env[i] > snes_rms_max) snes_rms_max = snes_env[i];
                            if (port_env[i] < 1.0) ++port_silent;
                            if (snes_env[i] < 1.0) ++snes_silent;
                            else active_ratios.push_back(port_env[i] / snes_env[i]);
                            const double diff = std::abs(port_env[i] - snes_env[i]);
                            sum_rms_diff += diff;
                            rms_diffs.push_back(diff);
                            if (diff > max_rms_diff || i == 0) {
                                max_rms_diff = diff;
                                worst_audio_f = audio_first + static_cast<uint32_t>(i);
                            }
                        }
                        std::sort(rms_diffs.begin(), rms_diffs.end());
                        std::sort(active_ratios.begin(), active_ratios.end());
                        std::sort(p_sorted.begin(), p_sorted.end());
                        std::sort(s_sorted.begin(), s_sorted.end());
                        const size_t p10_aidx = n ? std::min(n - 1, static_cast<size_t>(std::floor(0.10 * double(n - 1)))) : 0;
                        const size_t p25_aidx = n ? std::min(n - 1, static_cast<size_t>(std::floor(0.25 * double(n - 1)))) : 0;
                        const size_t p95_aidx = n ? std::min(n - 1, static_cast<size_t>(std::ceil(0.95 * double(n))) - 1) : 0;
                        const double p50_rms_diff = rms_diffs.empty() ? 0.0 : rms_diffs[rms_diffs.size() / 2];
                        const double p95_rms_diff = rms_diffs.empty() ? 0.0 : rms_diffs[p95_aidx];
                        const double port_rms_p10 = p_sorted.empty() ? 0.0 : p_sorted[p10_aidx];
                        const double snes_rms_p10 = s_sorted.empty() ? 0.0 : s_sorted[p10_aidx];
                        const double port_rms_p25 = p_sorted.empty() ? 0.0 : p_sorted[p25_aidx];
                        const double snes_rms_p25 = s_sorted.empty() ? 0.0 : s_sorted[p25_aidx];
                        const double port_rms_p95 = p_sorted.empty() ? 0.0 : p_sorted[p95_aidx];
                        const double snes_rms_p95 = s_sorted.empty() ? 0.0 : s_sorted[p95_aidx];
                        const double pmean = n ? psum / double(n) : 0.0;
                        const double smean = n ? ssum / double(n) : 0.0;
                        const double corr0 = detail::pearson_corr_lag(port_env, snes_env, 0);
                        int best_lag = 0;
                        double best_corr = corr0;
                        const int max_search = std::min<int>(5, n > 2 ? static_cast<int>(n - 2) : 0);
                        for (int d = 1; d <= max_search; ++d) {
                            for (int lag : {d, -d}) {
                                const double c = detail::pearson_corr_lag(port_env, snes_env, lag);
                                if (c > best_corr + 1e-6) {
                                    best_corr = c;
                                    best_lag = lag;
                                }
                            }
                        }
                        JsonValue au;
                        au["first_frame"] = uint64_t(audio_first);
                        au["frames"] = uint64_t(snes_env.size());
                        au["envelope_correlation"] = corr0;
                        au["port_rms_mean"] = pmean;
                        au["snes_rms_mean"] = smean;
                        au["port_rms_p10"] = port_rms_p10;
                        au["snes_rms_p10"] = snes_rms_p10;
                        au["rms_p10_ratio"] = snes_rms_p10 > 0.0 ? (port_rms_p10 / snes_rms_p10) : 0.0;
                        au["port_rms_p25"] = port_rms_p25;
                        au["snes_rms_p25"] = snes_rms_p25;
                        au["rms_p25_ratio"] = snes_rms_p25 > 0.0 ? (port_rms_p25 / snes_rms_p25) : 0.0;
                        const double port_rms_p50 = p_sorted.empty() ? 0.0 : p_sorted[p_sorted.size() / 2];
                        const double snes_rms_p50 = s_sorted.empty() ? 0.0 : s_sorted[s_sorted.size() / 2];
                        au["port_rms_p50"] = port_rms_p50;
                        au["snes_rms_p50"] = snes_rms_p50;
                        au["rms_p50_ratio"] = snes_rms_p50 > 0.0 ? (port_rms_p50 / snes_rms_p50) : 0.0;
                        au["port_rms_p95"] = port_rms_p95;
                        au["snes_rms_p95"] = snes_rms_p95;
                        au["rms_p95_ratio"] = snes_rms_p95 > 0.0 ? (port_rms_p95 / snes_rms_p95) : 0.0;
                        au["port_rms_max"] = port_rms_max;
                        au["snes_rms_max"] = snes_rms_max;
                        au["rms_max_ratio"] = snes_rms_max > 0.0 ? (port_rms_max / snes_rms_max) : 0.0;
                        au["rms_ratio"] = smean > 0.0 ? (pmean / smean) : 0.0;
                        au["active_audio_frames"] = uint64_t(active_ratios.size());
                        au["active_frame_fraction"] = n ? double(active_ratios.size()) / double(n) : 0.0;
                        if (!active_ratios.empty()) {
                            double ar_sum = 0.0;
                            for (double v : active_ratios) ar_sum += v;
                            au["active_rms_ratio_mean"] = ar_sum / double(active_ratios.size());
                            au["active_rms_ratio_median"] = active_ratios[active_ratios.size() / 2];
                        }
                        au["best_lag_frames"] = int64_t(best_lag);
                        au["best_lag_correlation"] = best_corr;
                        au["port_peak_sample"] = int64_t(port_peak);
                        au["snes_peak_sample"] = int64_t(snes_peak);
                        au["peak_ratio"] = snes_peak > 0 ? (double(port_peak) / double(snes_peak)) : 0.0;
                        au["port_clipped_samples"] = port_clipped;
                        au["snes_clipped_samples"] = snes_clipped;
                        au["port_silent_frames"] = port_silent;
                        au["snes_silent_frames"] = snes_silent;
                        au["silence_frame_delta"] = int64_t(port_silent) - int64_t(snes_silent);
                        au["worst_audio_frame"] = uint64_t(worst_audio_f);
                        au["mean_frame_rms_diff"] = n ? (sum_rms_diff / double(n)) : 0.0;
                        au["p50_frame_rms_diff"] = p50_rms_diff;
                        au["max_frame_rms_diff"] = max_rms_diff;
                        au["p95_frame_rms_diff"] = p95_rms_diff;
                        if (!audio_csv_path.empty()) {
                            std::ofstream aout(audio_csv_path, std::ios::binary | std::ios::trunc);
                            if (!aout) {
                                aerr = "cannot open SNES audio CSV output: " + board_path_text(audio_csv_path);
                            } else {
                                aout << "frame,port_rms,snes_rms,rms_ratio\n" << std::fixed << std::setprecision(6);
                                for (size_t i = 0; i < n; ++i) {
                                    const double ratio = snes_env[i] > 0.0 ? (port_env[i] / snes_env[i]) : 0.0;
                                    aout << (uint64_t(audio_first) + i) << "," << port_env[i] << ","
                                         << snes_env[i] << "," << ratio << "\n";
                                }
                                if (!aout) {
                                    aerr = "failed writing SNES audio CSV output: " + board_path_text(audio_csv_path);
                                } else {
                                    au["audio_csv_path"] = board_path_text(audio_csv_path);
                                }
                            }
                        }
                        doc["audio"] = std::move(au);
                    }
                }
            }
            if (live && (!port_mono_pcm || port_mono_pcm->size() / SnesDumpLayout::kAudioSamplesPerFrame < live_frames ||
                         source_envelopes.size() != live_frames))
                aerr = "incomplete live audio, increase --capture-seconds or shorten the comparison";
            if (aerr.empty() && !doc.has("audio"))
                aerr = "expected overlapping complete audio frames in audio.pcm and port mix";
            if (aerr.empty() && audio_count && doc.at("audio").at("frames").as_u64() != audio_count)
                aerr = "requested audio range exceeds available audio";
        }

        if (min_psnr >= 0.0 || min_channel_psnr >= 0.0 || max_channel_psnr_spread >= 0.0 || min_p01_psnr >= 0.0 || min_p05_psnr >= 0.0 || min_p10_psnr >= 0.0 || min_p25_psnr >= 0.0 || min_p50_psnr >= 0.0 || min_p75_psnr >= 0.0 || min_p90_psnr >= 0.0 || max_mae >= 0.0 || max_channel_mae >= 0.0 || max_channel_mae_spread >= 0.0 || max_mean_rmse >= 0.0 || max_p25_mae >= 0.0 || max_p50_mae >= 0.0 || max_p75_mae >= 0.0 || max_p90_mae >= 0.0 || max_p95_mae >= 0.0 || max_p99_mae >= 0.0 || min_worst_psnr >= 0.0 || max_worst_mae >= 0.0 || max_worst_bbox_frac >= 0.0 ||
            min_exact_frac >= 0.0 || min_exact_frame_frac >= 0.0 || min_q3_frac >= 0.0 || min_worst_q3_frac >= 0.0 || max_channel_bias >= 0.0 || max_luma_diff >= 0.0 || max_p50_luma_diff >= 0.0 || max_p95_luma_diff >= 0.0 || max_frame_luma_diff >= 0.0 || max_luma_std_diff >= 0.0 || max_luma_step_delta >= 0.0 || min_luma_corr >= -1.0 || max_video_lag >= 0 ||
            min_audio_corr >= -1.0 || min_rms_ratio >= 0.0 || max_rms_ratio >= 0.0 || min_rms_p10_ratio >= 0.0 || max_rms_p10_ratio >= 0.0 || min_rms_p25_ratio >= 0.0 || max_rms_p25_ratio >= 0.0 || min_rms_p50_ratio >= 0.0 || max_rms_p50_ratio >= 0.0 || min_rms_p95_ratio >= 0.0 || max_rms_p95_ratio >= 0.0 || min_rms_max_ratio >= 0.0 || max_rms_max_ratio >= 0.0 || min_peak_ratio >= 0.0 || max_peak_ratio >= 0.0 || min_active_rms_ratio >= 0.0 || max_active_rms_ratio >= 0.0 || min_active_audio_frac >= 0.0 || max_audio_mean_rms_diff >= 0.0 || max_audio_p50_rms_diff >= 0.0 || max_audio_p95_rms_diff >= 0.0 || max_audio_max_rms_diff >= 0.0 ||
            max_audio_lag >= 0 || max_audio_clip >= 0 || min_audio_peak >= 0 || max_audio_peak >= 0 || max_audio_silent_frames >= 0 || max_audio_silence_delta >= 0 || max_diff_frames >= 0 || min_exact_frames >= 0 || min_nonblack_frames >= 0 || max_black_frame_delta >= 0 || max_channel_err_limit >= 0 || min_peak_levels >= 0) {
            JsonValue::Array failures;
            for (const auto &[name, seg] : doc.at("segments").as_object()) {
                if (min_psnr >= 0.0 && seg.at("psnr_db").as_double() < min_psnr) {
                    std::ostringstream ss;
                    ss << name << ": psnr_db " << seg.at("psnr_db").as_double() << " < min_psnr " << min_psnr;
                    failures.emplace_back(ss.str());
                }
                if (min_channel_psnr >= 0.0 && seg.has("min_channel_psnr_db") && seg.at("min_channel_psnr_db").as_double() < min_channel_psnr) {
                    std::ostringstream ss;
                    ss << name << ": min_channel_psnr_db " << seg.at("min_channel_psnr_db").as_double() << " < min_channel_psnr " << min_channel_psnr;
                    failures.emplace_back(ss.str());
                }
                if (max_channel_psnr_spread >= 0.0 && seg.has("channel_psnr_spread_db") && seg.at("channel_psnr_spread_db").as_double() > max_channel_psnr_spread + 1e-9) {
                    std::ostringstream ss;
                    ss << name << ": channel_psnr_spread_db " << seg.at("channel_psnr_spread_db").as_double() << " > max_channel_psnr_spread " << max_channel_psnr_spread;
                    failures.emplace_back(ss.str());
                }
                if (min_p01_psnr >= 0.0 && seg.has("p01_frame_psnr_db") && seg.at("p01_frame_psnr_db").as_double() < min_p01_psnr) {
                    std::ostringstream ss;
                    ss << name << ": p01_frame_psnr_db " << seg.at("p01_frame_psnr_db").as_double() << " < min_p01_psnr " << min_p01_psnr;
                    failures.emplace_back(ss.str());
                }
                if (min_p05_psnr >= 0.0 && seg.has("p05_frame_psnr_db") && seg.at("p05_frame_psnr_db").as_double() < min_p05_psnr) {
                    std::ostringstream ss;
                    ss << name << ": p05_frame_psnr_db " << seg.at("p05_frame_psnr_db").as_double() << " < min_p05_psnr " << min_p05_psnr;
                    failures.emplace_back(ss.str());
                }
                if (min_p10_psnr >= 0.0 && seg.has("p10_frame_psnr_db") && seg.at("p10_frame_psnr_db").as_double() < min_p10_psnr) {
                    std::ostringstream ss;
                    ss << name << ": p10_frame_psnr_db " << seg.at("p10_frame_psnr_db").as_double() << " < min_p10_psnr " << min_p10_psnr;
                    failures.emplace_back(ss.str());
                }
                if (min_p25_psnr >= 0.0 && seg.has("p25_frame_psnr_db") && seg.at("p25_frame_psnr_db").as_double() < min_p25_psnr) {
                    std::ostringstream ss;
                    ss << name << ": p25_frame_psnr_db " << seg.at("p25_frame_psnr_db").as_double() << " < min_p25_psnr " << min_p25_psnr;
                    failures.emplace_back(ss.str());
                }
                if (min_p50_psnr >= 0.0 && seg.has("p50_frame_psnr_db") && seg.at("p50_frame_psnr_db").as_double() < min_p50_psnr) {
                    std::ostringstream ss;
                    ss << name << ": p50_frame_psnr_db " << seg.at("p50_frame_psnr_db").as_double() << " < min_p50_psnr " << min_p50_psnr;
                    failures.emplace_back(ss.str());
                }
                if (min_p75_psnr >= 0.0 && seg.has("p75_frame_psnr_db") && seg.at("p75_frame_psnr_db").as_double() < min_p75_psnr) {
                    std::ostringstream ss;
                    ss << name << ": p75_frame_psnr_db " << seg.at("p75_frame_psnr_db").as_double() << " < min_p75_psnr " << min_p75_psnr;
                    failures.emplace_back(ss.str());
                }
                if (min_p90_psnr >= 0.0 && seg.has("p90_frame_psnr_db") && seg.at("p90_frame_psnr_db").as_double() < min_p90_psnr) {
                    std::ostringstream ss;
                    ss << name << ": p90_frame_psnr_db " << seg.at("p90_frame_psnr_db").as_double() << " < min_p90_psnr " << min_p90_psnr;
                    failures.emplace_back(ss.str());
                }
                if (max_mae >= 0.0 && seg.at("mean_abs_channel_error_0_to_255").as_double() > max_mae) {
                    std::ostringstream ss;
                    ss << name << ": mean_abs_channel_error " << seg.at("mean_abs_channel_error_0_to_255").as_double()
                       << " > max_mae " << max_mae;
                    failures.emplace_back(ss.str());
                }
                if (max_channel_mae >= 0.0 && seg.has("max_channel_mae") && seg.at("max_channel_mae").as_double() > max_channel_mae) {
                    std::ostringstream ss;
                    ss << name << ": max_channel_mae " << seg.at("max_channel_mae").as_double()
                       << " > max_channel_mae " << max_channel_mae;
                    failures.emplace_back(ss.str());
                }
                if (max_channel_mae_spread >= 0.0 && seg.has("channel_mae_spread") && seg.at("channel_mae_spread").as_double() > max_channel_mae_spread + 1e-9) {
                    std::ostringstream ss;
                    ss << name << ": channel_mae_spread " << seg.at("channel_mae_spread").as_double()
                       << " > max_channel_mae_spread " << max_channel_mae_spread;
                    failures.emplace_back(ss.str());
                }
                if (max_mean_rmse >= 0.0 && seg.has("mean_rmse") && seg.at("mean_rmse").as_double() > max_mean_rmse) {
                    std::ostringstream ss;
                    ss << name << ": mean_rmse " << seg.at("mean_rmse").as_double()
                       << " > max_mean_rmse " << max_mean_rmse;
                    failures.emplace_back(ss.str());
                }
                if (max_p25_mae >= 0.0 && seg.has("p25_frame_mae") && seg.at("p25_frame_mae").as_double() > max_p25_mae) {
                    std::ostringstream ss;
                    ss << name << ": p25_frame_mae " << seg.at("p25_frame_mae").as_double()
                       << " > max_p25_mae " << max_p25_mae;
                    failures.emplace_back(ss.str());
                }
                if (max_p50_mae >= 0.0 && seg.has("p50_frame_mae") && seg.at("p50_frame_mae").as_double() > max_p50_mae) {
                    std::ostringstream ss;
                    ss << name << ": p50_frame_mae " << seg.at("p50_frame_mae").as_double()
                       << " > max_p50_mae " << max_p50_mae;
                    failures.emplace_back(ss.str());
                }
                if (max_p75_mae >= 0.0 && seg.has("p75_frame_mae") && seg.at("p75_frame_mae").as_double() > max_p75_mae) {
                    std::ostringstream ss;
                    ss << name << ": p75_frame_mae " << seg.at("p75_frame_mae").as_double()
                       << " > max_p75_mae " << max_p75_mae;
                    failures.emplace_back(ss.str());
                }
                if (max_p90_mae >= 0.0 && seg.has("p90_frame_mae") && seg.at("p90_frame_mae").as_double() > max_p90_mae) {
                    std::ostringstream ss;
                    ss << name << ": p90_frame_mae " << seg.at("p90_frame_mae").as_double()
                       << " > max_p90_mae " << max_p90_mae;
                    failures.emplace_back(ss.str());
                }
                if (max_p95_mae >= 0.0 && seg.has("p95_frame_mae") && seg.at("p95_frame_mae").as_double() > max_p95_mae) {
                    std::ostringstream ss;
                    ss << name << ": p95_frame_mae " << seg.at("p95_frame_mae").as_double()
                       << " > max_p95_mae " << max_p95_mae;
                    failures.emplace_back(ss.str());
                }
                if (max_p99_mae >= 0.0 && seg.has("p99_frame_mae") && seg.at("p99_frame_mae").as_double() > max_p99_mae) {
                    std::ostringstream ss;
                    ss << name << ": p99_frame_mae " << seg.at("p99_frame_mae").as_double()
                       << " > max_p99_mae " << max_p99_mae;
                    failures.emplace_back(ss.str());
                }
                if (max_diff_frames >= 0 && seg.at("diff_frames").as_u64() > static_cast<uint64_t>(max_diff_frames)) {
                    std::ostringstream ss;
                    ss << name << ": diff_frames " << seg.at("diff_frames").as_u64()
                       << " > max_diff_frames " << max_diff_frames;
                    failures.emplace_back(ss.str());
                }
                if (min_exact_frames >= 0 && seg.at("exact_frames").as_u64() < static_cast<uint64_t>(min_exact_frames)) {
                    std::ostringstream ss;
                    ss << name << ": exact_frames " << seg.at("exact_frames").as_u64()
                       << " < min_exact_frames " << min_exact_frames;
                    failures.emplace_back(ss.str());
                }
                if (min_nonblack_frames >= 0 && seg.at("port_nonblack_frames").as_u64() < static_cast<uint64_t>(min_nonblack_frames)) {
                    std::ostringstream ss;
                    ss << name << ": port_nonblack_frames " << seg.at("port_nonblack_frames").as_u64()
                       << " < min_nonblack_frames " << min_nonblack_frames;
                    failures.emplace_back(ss.str());
                }
                if (max_black_frame_delta >= 0 && std::abs(seg.at("black_frame_delta").as_int()) > max_black_frame_delta) {
                    std::ostringstream ss;
                    ss << name << ": |black_frame_delta| " << std::abs(seg.at("black_frame_delta").as_int())
                       << " > max_black_frame_delta " << max_black_frame_delta;
                    failures.emplace_back(ss.str());
                }
                if (max_channel_err_limit >= 0 && seg.at("max_channel_error").as_u64() > static_cast<uint64_t>(max_channel_err_limit)) {
                    std::ostringstream ss;
                    ss << name << ": max_channel_error " << seg.at("max_channel_error").as_u64()
                       << " > max_channel_err " << max_channel_err_limit;
                    failures.emplace_back(ss.str());
                }
                if (min_worst_psnr >= 0.0 && seg.has("worst_frame_psnr_db") &&
                    seg.at("worst_frame_psnr_db").as_double() < min_worst_psnr) {
                    std::ostringstream ss;
                    ss << name << ": worst_frame_psnr_db " << seg.at("worst_frame_psnr_db").as_double()
                       << " < min_worst_psnr " << min_worst_psnr;
                    failures.emplace_back(ss.str());
                }
                if (max_worst_mae >= 0.0 && seg.has("worst_frame_mae") &&
                    seg.at("worst_frame_mae").as_double() > max_worst_mae) {
                    std::ostringstream ss;
                    ss << name << ": worst_frame_mae " << seg.at("worst_frame_mae").as_double()
                       << " > max_worst_mae " << max_worst_mae;
                    failures.emplace_back(ss.str());
                }
                if (max_worst_bbox_frac >= 0.0 && seg.has("worst_diff_bbox_area_frac") &&
                    seg.at("worst_diff_bbox_area_frac").as_double() > max_worst_bbox_frac + 1e-9) {
                    std::ostringstream ss;
                    ss << name << ": worst_diff_bbox_area_frac " << seg.at("worst_diff_bbox_area_frac").as_double()
                       << " > max_worst_bbox_frac " << max_worst_bbox_frac;
                    failures.emplace_back(ss.str());
                }
                if (min_peak_levels >= 0 && seg.at("port_distinct_peak_levels").as_u64() < static_cast<uint64_t>(min_peak_levels)) {
                    std::ostringstream ss;
                    ss << name << ": port_distinct_peak_levels " << seg.at("port_distinct_peak_levels").as_u64()
                       << " < min_peak_levels " << min_peak_levels;
                    failures.emplace_back(ss.str());
                }
                if (min_exact_frac >= 0.0 && seg.at("pixel_fraction_exact").as_double() < min_exact_frac) {
                    std::ostringstream ss;
                    ss << name << ": exact_frac " << seg.at("pixel_fraction_exact").as_double()
                       << " < min_exact_frac " << min_exact_frac;
                    failures.emplace_back(ss.str());
                }
                if (min_exact_frame_frac >= 0.0 && seg.at("exact_frame_fraction").as_double() < min_exact_frame_frac) {
                    std::ostringstream ss;
                    ss << name << ": exact_frame_fraction " << seg.at("exact_frame_fraction").as_double()
                       << " < min_exact_frame_frac " << min_exact_frame_frac;
                    failures.emplace_back(ss.str());
                }
                if (min_q3_frac >= 0.0 && seg.at("pixel_fraction_after_3bit_quantization").as_double() < min_q3_frac) {
                    std::ostringstream ss;
                    ss << name << ": q3_frac " << seg.at("pixel_fraction_after_3bit_quantization").as_double()
                       << " < min_q3_frac " << min_q3_frac;
                    failures.emplace_back(ss.str());
                }
                if (min_worst_q3_frac >= 0.0 && seg.has("worst_frame_q3_frac") &&
                    seg.at("worst_frame_q3_frac").as_double() < min_worst_q3_frac - 1e-9) {
                    std::ostringstream ss;
                    ss << name << ": worst_frame_q3_frac " << seg.at("worst_frame_q3_frac").as_double()
                       << " < min_worst_q3_frac " << min_worst_q3_frac;
                    failures.emplace_back(ss.str());
                }
                if (max_channel_bias >= 0.0 && seg.has("mean_channel_bias_rgb")) {
                    const auto &ba = seg.at("mean_channel_bias_rgb").as_array();
                    double worst_b = 0.0;
                    for (const auto &v : ba) worst_b = std::max(worst_b, std::abs(v.as_double(0.0)));
                    if (worst_b > max_channel_bias + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": max |channel_bias| " << worst_b << " > max_channel_bias " << max_channel_bias;
                        failures.emplace_back(ss.str());
                    }
                }
                if (max_luma_diff >= 0.0 && seg.has("mean_luma_diff")) {
                    const double ld = std::abs(seg.at("mean_luma_diff").as_double(0.0));
                    if (ld > max_luma_diff + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": |mean_luma_diff| " << ld << " > max_luma_diff " << max_luma_diff;
                        failures.emplace_back(ss.str());
                    }
                }
                if (max_p50_luma_diff >= 0.0 && seg.has("p50_frame_luma_diff")) {
                    const double p50ld = seg.at("p50_frame_luma_diff").as_double(0.0);
                    if (p50ld > max_p50_luma_diff + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p50_frame_luma_diff " << p50ld << " > max_p50_luma_diff " << max_p50_luma_diff;
                        failures.emplace_back(ss.str());
                    }
                }
                if (max_p95_luma_diff >= 0.0 && seg.has("p95_frame_luma_diff")) {
                    const double pld = seg.at("p95_frame_luma_diff").as_double(0.0);
                    if (pld > max_p95_luma_diff + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p95_frame_luma_diff " << pld << " > max_p95_luma_diff " << max_p95_luma_diff;
                        failures.emplace_back(ss.str());
                    }
                }
                if (max_frame_luma_diff >= 0.0 && seg.has("max_frame_luma_diff")) {
                    const double fld = seg.at("max_frame_luma_diff").as_double(0.0);
                    if (fld > max_frame_luma_diff + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": max_frame_luma_diff " << fld << " > max_frame_luma_diff " << max_frame_luma_diff;
                        failures.emplace_back(ss.str());
                    }
                }
                if (max_luma_std_diff >= 0.0 && seg.has("luma_std_diff")) {
                    const double lstd = std::abs(seg.at("luma_std_diff").as_double(0.0));
                    if (lstd > max_luma_std_diff + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": |luma_std_diff| " << lstd << " > max_luma_std_diff " << max_luma_std_diff;
                        failures.emplace_back(ss.str());
                    }
                }
                if (max_luma_step_delta >= 0.0 && seg.has("max_luma_step_delta")) {
                    const double lsd = std::abs(seg.at("max_luma_step_delta").as_double(0.0));
                    if (lsd > max_luma_step_delta + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": |max_luma_step_delta| " << lsd << " > max_luma_step_delta " << max_luma_step_delta;
                        failures.emplace_back(ss.str());
                    }
                }
                if (min_luma_corr >= -1.0) {
                    if (!seg.has("luma_correlation")) {
                        failures.emplace_back(name + ": >= 2 frames required for --min-luma-corr");
                    } else if (seg.at("luma_correlation").as_double() < min_luma_corr) {
                        std::ostringstream ss;
                        ss << name << ": luma_correlation " << seg.at("luma_correlation").as_double()
                           << " < min_luma_corr " << min_luma_corr;
                        failures.emplace_back(ss.str());
                    }
                }
                if (max_video_lag >= 0) {
                    if (!seg.has("best_luma_lag_frames")) {
                        failures.emplace_back(name + ": >= 2 frames required for --max-video-lag");
                    } else if (std::abs(seg.at("best_luma_lag_frames").as_int()) > max_video_lag) {
                        std::ostringstream ss;
                        ss << name << ": |best_luma_lag_frames| " << std::abs(seg.at("best_luma_lag_frames").as_int())
                           << " > max_video_lag " << max_video_lag;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_audio_corr >= -1.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --min-audio-corr");
                } else {
                    const double c = doc.at("audio").at("envelope_correlation").as_double();
                    if (c < min_audio_corr) {
                        std::ostringstream ss;
                        ss << "audio envelope_correlation " << c << " < min_audio_corr " << min_audio_corr;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (max_audio_lag >= 0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --max-audio-lag");
                } else {
                    const int64_t lag = doc.at("audio").at("best_lag_frames").as_int();
                    if (std::abs(lag) > max_audio_lag) {
                        std::ostringstream ss;
                        ss << "audio |best_lag_frames| " << std::abs(lag) << " > max_audio_lag " << max_audio_lag;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (max_audio_clip >= 0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --max-audio-clip");
                } else {
                    const uint64_t clipped = doc.at("audio").at("port_clipped_samples").as_u64();
                    if (clipped > static_cast<uint64_t>(max_audio_clip)) {
                        std::ostringstream ss;
                        ss << "audio port_clipped_samples " << clipped << " > max_audio_clip " << max_audio_clip;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_audio_peak >= 0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --min-audio-peak");
                } else {
                    const int64_t pk = doc.at("audio").at("port_peak_sample").as_int();
                    if (pk < min_audio_peak) {
                        std::ostringstream ss;
                        ss << "audio port_peak_sample " << pk << " < min_audio_peak " << min_audio_peak;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (max_audio_peak >= 0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --max-audio-peak");
                } else {
                    const int64_t pk = doc.at("audio").at("port_peak_sample").as_int();
                    if (pk > max_audio_peak) {
                        std::ostringstream ss;
                        ss << "audio port_peak_sample " << pk << " > max_audio_peak " << max_audio_peak;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (max_audio_silent_frames >= 0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --max-audio-silent-frames");
                } else {
                    const uint64_t sf = doc.at("audio").at("port_silent_frames").as_u64();
                    if (sf > static_cast<uint64_t>(max_audio_silent_frames)) {
                        std::ostringstream ss;
                        ss << "audio port_silent_frames " << sf << " > max_audio_silent_frames " << max_audio_silent_frames;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (max_audio_silence_delta >= 0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --max-audio-silence-delta");
                } else {
                    const int64_t sd = std::abs(doc.at("audio").at("silence_frame_delta").as_int());
                    if (sd > max_audio_silence_delta) {
                        std::ostringstream ss;
                        ss << "audio |silence_frame_delta| " << sd << " > max_audio_silence_delta " << max_audio_silence_delta;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_rms_ratio >= 0.0 || max_rms_ratio >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --min-rms-ratio/--max-rms-ratio");
                } else {
                    const double ratio = doc.at("audio").at("rms_ratio").as_double();
                    if (min_rms_ratio >= 0.0 && ratio < min_rms_ratio) {
                        std::ostringstream ss;
                        ss << "audio rms_ratio " << ratio << " < min_rms_ratio " << min_rms_ratio;
                        failures.emplace_back(ss.str());
                    }
                    if (max_rms_ratio >= 0.0 && ratio > max_rms_ratio) {
                        std::ostringstream ss;
                        ss << "audio rms_ratio " << ratio << " > max_rms_ratio " << max_rms_ratio;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_rms_p10_ratio >= 0.0 || max_rms_p10_ratio >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --min-rms-p10-ratio/--max-rms-p10-ratio");
                } else {
                    const double p10r = doc.at("audio").at("rms_p10_ratio").as_double();
                    if (min_rms_p10_ratio >= 0.0 && p10r < min_rms_p10_ratio - 1e-9) {
                        std::ostringstream ss;
                        ss << "audio rms_p10_ratio " << p10r << " < min_rms_p10_ratio " << min_rms_p10_ratio;
                        failures.emplace_back(ss.str());
                    }
                    if (max_rms_p10_ratio >= 0.0 && p10r > max_rms_p10_ratio + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio rms_p10_ratio " << p10r << " > max_rms_p10_ratio " << max_rms_p10_ratio;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_rms_p25_ratio >= 0.0 || max_rms_p25_ratio >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --min-rms-p25-ratio/--max-rms-p25-ratio");
                } else {
                    const double p25r = doc.at("audio").at("rms_p25_ratio").as_double();
                    if (min_rms_p25_ratio >= 0.0 && p25r < min_rms_p25_ratio - 1e-9) {
                        std::ostringstream ss;
                        ss << "audio rms_p25_ratio " << p25r << " < min_rms_p25_ratio " << min_rms_p25_ratio;
                        failures.emplace_back(ss.str());
                    }
                    if (max_rms_p25_ratio >= 0.0 && p25r > max_rms_p25_ratio + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio rms_p25_ratio " << p25r << " > max_rms_p25_ratio " << max_rms_p25_ratio;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_rms_p50_ratio >= 0.0 || max_rms_p50_ratio >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --min-rms-p50-ratio/--max-rms-p50-ratio");
                } else {
                    const double p50r = doc.at("audio").at("rms_p50_ratio").as_double();
                    if (min_rms_p50_ratio >= 0.0 && p50r < min_rms_p50_ratio - 1e-9) {
                        std::ostringstream ss;
                        ss << "audio rms_p50_ratio " << p50r << " < min_rms_p50_ratio " << min_rms_p50_ratio;
                        failures.emplace_back(ss.str());
                    }
                    if (max_rms_p50_ratio >= 0.0 && p50r > max_rms_p50_ratio + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio rms_p50_ratio " << p50r << " > max_rms_p50_ratio " << max_rms_p50_ratio;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_rms_p95_ratio >= 0.0 || max_rms_p95_ratio >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --min-rms-p95-ratio/--max-rms-p95-ratio");
                } else {
                    const double p95r = doc.at("audio").at("rms_p95_ratio").as_double();
                    if (min_rms_p95_ratio >= 0.0 && p95r < min_rms_p95_ratio - 1e-9) {
                        std::ostringstream ss;
                        ss << "audio rms_p95_ratio " << p95r << " < min_rms_p95_ratio " << min_rms_p95_ratio;
                        failures.emplace_back(ss.str());
                    }
                    if (max_rms_p95_ratio >= 0.0 && p95r > max_rms_p95_ratio + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio rms_p95_ratio " << p95r << " > max_rms_p95_ratio " << max_rms_p95_ratio;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_rms_max_ratio >= 0.0 || max_rms_max_ratio >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --min-rms-max-ratio/--max-rms-max-ratio");
                } else {
                    const double maxr = doc.at("audio").at("rms_max_ratio").as_double();
                    if (min_rms_max_ratio >= 0.0 && maxr < min_rms_max_ratio - 1e-9) {
                        std::ostringstream ss;
                        ss << "audio rms_max_ratio " << maxr << " < min_rms_max_ratio " << min_rms_max_ratio;
                        failures.emplace_back(ss.str());
                    }
                    if (max_rms_max_ratio >= 0.0 && maxr > max_rms_max_ratio + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio rms_max_ratio " << maxr << " > max_rms_max_ratio " << max_rms_max_ratio;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_peak_ratio >= 0.0 || max_peak_ratio >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --min-peak-ratio/--max-peak-ratio");
                } else {
                    const double pr = doc.at("audio").at("peak_ratio").as_double();
                    if (min_peak_ratio >= 0.0 && pr < min_peak_ratio - 1e-9) {
                        std::ostringstream ss;
                        ss << "audio peak_ratio " << pr << " < min_peak_ratio " << min_peak_ratio;
                        failures.emplace_back(ss.str());
                    }
                    if (max_peak_ratio >= 0.0 && pr > max_peak_ratio + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio peak_ratio " << pr << " > max_peak_ratio " << max_peak_ratio;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_active_rms_ratio >= 0.0 || max_active_rms_ratio >= 0.0) {
                if (!doc.has("audio") || !doc.at("audio").has("active_rms_ratio_median")) {
                    failures.emplace_back("active SNES audio frames required for --min-active-rms-ratio/--max-active-rms-ratio");
                } else {
                    const double ar = doc.at("audio").at("active_rms_ratio_median").as_double();
                    if (min_active_rms_ratio >= 0.0 && ar < min_active_rms_ratio) {
                        std::ostringstream ss;
                        ss << "audio active_rms_ratio_median " << ar << " < min_active_rms_ratio " << min_active_rms_ratio;
                        failures.emplace_back(ss.str());
                    }
                    if (max_active_rms_ratio >= 0.0 && ar > max_active_rms_ratio) {
                        std::ostringstream ss;
                        ss << "audio active_rms_ratio_median " << ar << " > max_active_rms_ratio " << max_active_rms_ratio;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (min_active_audio_frac >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --min-active-audio-frac");
                } else {
                    const double af = doc.at("audio").at("active_frame_fraction").as_double();
                    if (af < min_active_audio_frac - 1e-9) {
                        std::ostringstream ss;
                        ss << "audio active_frame_fraction " << af << " < min_active_audio_frac " << min_active_audio_frac;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (max_audio_mean_rms_diff >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --max-audio-mean-rms-diff");
                } else {
                    const double md = doc.at("audio").at("mean_frame_rms_diff").as_double();
                    if (md > max_audio_mean_rms_diff) {
                        std::ostringstream ss;
                        ss << "audio mean_frame_rms_diff " << md << " > max_audio_mean_rms_diff " << max_audio_mean_rms_diff;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (max_audio_p50_rms_diff >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --max-audio-p50-rms-diff");
                } else {
                    const double p50d = doc.at("audio").at("p50_frame_rms_diff").as_double();
                    if (p50d > max_audio_p50_rms_diff) {
                        std::ostringstream ss;
                        ss << "audio p50_frame_rms_diff " << p50d << " > max_audio_p50_rms_diff " << max_audio_p50_rms_diff;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (max_audio_p95_rms_diff >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --max-audio-p95-rms-diff");
                } else {
                    const double pd = doc.at("audio").at("p95_frame_rms_diff").as_double();
                    if (pd > max_audio_p95_rms_diff) {
                        std::ostringstream ss;
                        ss << "audio p95_frame_rms_diff " << pd << " > max_audio_p95_rms_diff " << max_audio_p95_rms_diff;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            if (max_audio_max_rms_diff >= 0.0) {
                if (!doc.has("audio")) {
                    failures.emplace_back("audio comparison required for --max-audio-max-rms-diff");
                } else {
                    const double mxd = doc.at("audio").at("max_frame_rms_diff").as_double();
                    if (mxd > max_audio_max_rms_diff) {
                        std::ostringstream ss;
                        ss << "audio max_frame_rms_diff " << mxd << " > max_audio_max_rms_diff " << max_audio_max_rms_diff;
                        failures.emplace_back(ss.str());
                    }
                }
            }
            JsonValue th;
            th["passed"] = failures.empty();
            if (min_psnr >= 0.0) th["min_psnr"] = min_psnr;
            if (min_channel_psnr >= 0.0) th["min_channel_psnr"] = min_channel_psnr;
            if (max_channel_psnr_spread >= 0.0) th["max_channel_psnr_spread"] = max_channel_psnr_spread;
            if (min_p01_psnr >= 0.0) th["min_p01_psnr"] = min_p01_psnr;
            if (min_p05_psnr >= 0.0) th["min_p05_psnr"] = min_p05_psnr;
            if (min_p10_psnr >= 0.0) th["min_p10_psnr"] = min_p10_psnr;
            if (min_p25_psnr >= 0.0) th["min_p25_psnr"] = min_p25_psnr;
            if (min_p50_psnr >= 0.0) th["min_p50_psnr"] = min_p50_psnr;
            if (min_p75_psnr >= 0.0) th["min_p75_psnr"] = min_p75_psnr;
            if (min_p90_psnr >= 0.0) th["min_p90_psnr"] = min_p90_psnr;
            if (max_mae >= 0.0) th["max_mae"] = max_mae;
            if (max_channel_mae >= 0.0) th["max_channel_mae"] = max_channel_mae;
            if (max_channel_mae_spread >= 0.0) th["max_channel_mae_spread"] = max_channel_mae_spread;
            if (max_mean_rmse >= 0.0) th["max_mean_rmse"] = max_mean_rmse;
            if (max_p25_mae >= 0.0) th["max_p25_mae"] = max_p25_mae;
            if (max_p50_mae >= 0.0) th["max_p50_mae"] = max_p50_mae;
            if (max_p75_mae >= 0.0) th["max_p75_mae"] = max_p75_mae;
            if (max_p90_mae >= 0.0) th["max_p90_mae"] = max_p90_mae;
            if (max_p95_mae >= 0.0) th["max_p95_mae"] = max_p95_mae;
            if (max_p99_mae >= 0.0) th["max_p99_mae"] = max_p99_mae;
            if (min_worst_psnr >= 0.0) th["min_worst_psnr"] = min_worst_psnr;
            if (max_worst_mae >= 0.0) th["max_worst_mae"] = max_worst_mae;
            if (max_worst_bbox_frac >= 0.0) th["max_worst_bbox_frac"] = max_worst_bbox_frac;
            if (min_exact_frac >= 0.0) th["min_exact_frac"] = min_exact_frac;
            if (min_exact_frame_frac >= 0.0) th["min_exact_frame_frac"] = min_exact_frame_frac;
            if (min_q3_frac >= 0.0) th["min_q3_frac"] = min_q3_frac;
            if (min_worst_q3_frac >= 0.0) th["min_worst_q3_frac"] = min_worst_q3_frac;
            if (max_channel_bias >= 0.0) th["max_channel_bias"] = max_channel_bias;
            if (max_luma_diff >= 0.0) th["max_luma_diff"] = max_luma_diff;
            if (max_p50_luma_diff >= 0.0) th["max_p50_luma_diff"] = max_p50_luma_diff;
            if (max_p95_luma_diff >= 0.0) th["max_p95_luma_diff"] = max_p95_luma_diff;
            if (max_frame_luma_diff >= 0.0) th["max_frame_luma_diff"] = max_frame_luma_diff;
            if (max_luma_std_diff >= 0.0) th["max_luma_std_diff"] = max_luma_std_diff;
            if (max_luma_step_delta >= 0.0) th["max_luma_step_delta"] = max_luma_step_delta;
            if (min_luma_corr >= -1.0) th["min_luma_corr"] = min_luma_corr;
            if (max_video_lag >= 0) th["max_video_lag"] = int64_t(max_video_lag);
            if (min_audio_corr >= -1.0) th["min_audio_corr"] = min_audio_corr;
            if (min_rms_ratio >= 0.0) th["min_rms_ratio"] = min_rms_ratio;
            if (max_rms_ratio >= 0.0) th["max_rms_ratio"] = max_rms_ratio;
            if (min_rms_p10_ratio >= 0.0) th["min_rms_p10_ratio"] = min_rms_p10_ratio;
            if (max_rms_p10_ratio >= 0.0) th["max_rms_p10_ratio"] = max_rms_p10_ratio;
            if (min_rms_p25_ratio >= 0.0) th["min_rms_p25_ratio"] = min_rms_p25_ratio;
            if (max_rms_p25_ratio >= 0.0) th["max_rms_p25_ratio"] = max_rms_p25_ratio;
            if (min_rms_p50_ratio >= 0.0) th["min_rms_p50_ratio"] = min_rms_p50_ratio;
            if (max_rms_p50_ratio >= 0.0) th["max_rms_p50_ratio"] = max_rms_p50_ratio;
            if (min_rms_p95_ratio >= 0.0) th["min_rms_p95_ratio"] = min_rms_p95_ratio;
            if (max_rms_p95_ratio >= 0.0) th["max_rms_p95_ratio"] = max_rms_p95_ratio;
            if (min_rms_max_ratio >= 0.0) th["min_rms_max_ratio"] = min_rms_max_ratio;
            if (max_rms_max_ratio >= 0.0) th["max_rms_max_ratio"] = max_rms_max_ratio;
            if (min_peak_ratio >= 0.0) th["min_peak_ratio"] = min_peak_ratio;
            if (max_peak_ratio >= 0.0) th["max_peak_ratio"] = max_peak_ratio;
            if (min_active_rms_ratio >= 0.0) th["min_active_rms_ratio"] = min_active_rms_ratio;
            if (max_active_rms_ratio >= 0.0) th["max_active_rms_ratio"] = max_active_rms_ratio;
            if (min_active_audio_frac >= 0.0) th["min_active_audio_frac"] = min_active_audio_frac;
            if (max_audio_mean_rms_diff >= 0.0) th["max_audio_mean_rms_diff"] = max_audio_mean_rms_diff;
            if (max_audio_p50_rms_diff >= 0.0) th["max_audio_p50_rms_diff"] = max_audio_p50_rms_diff;
            if (max_audio_p95_rms_diff >= 0.0) th["max_audio_p95_rms_diff"] = max_audio_p95_rms_diff;
            if (max_audio_max_rms_diff >= 0.0) th["max_audio_max_rms_diff"] = max_audio_max_rms_diff;
            if (max_audio_lag >= 0) th["max_audio_lag"] = int64_t(max_audio_lag);
            if (max_audio_clip >= 0) th["max_audio_clip"] = uint64_t(max_audio_clip);
            if (min_audio_peak >= 0) th["min_audio_peak"] = uint64_t(min_audio_peak);
            if (max_audio_peak >= 0) th["max_audio_peak"] = uint64_t(max_audio_peak);
            if (max_audio_silent_frames >= 0) th["max_audio_silent_frames"] = uint64_t(max_audio_silent_frames);
            if (max_audio_silence_delta >= 0) th["max_audio_silence_delta"] = uint64_t(max_audio_silence_delta);
            if (max_diff_frames >= 0) th["max_diff_frames"] = uint64_t(max_diff_frames);
            if (min_exact_frames >= 0) th["min_exact_frames"] = uint64_t(min_exact_frames);
            if (min_nonblack_frames >= 0) th["min_nonblack_frames"] = uint64_t(min_nonblack_frames);
            if (max_black_frame_delta >= 0) th["max_black_frame_delta"] = uint64_t(max_black_frame_delta);
            if (max_channel_err_limit >= 0) th["max_channel_err"] = uint64_t(max_channel_err_limit);
            if (min_peak_levels >= 0) th["min_peak_levels"] = uint64_t(min_peak_levels);
            th["failures"] = failures;
            if (!failures.empty()) doc["status"] = "failed";
            doc["thresholds"] = std::move(th);
        }

        if (!baseline_path.empty() && baseline_doc.is_object()) {
            JsonValue bl;
            bl["path"] = board_path_text(baseline_path);
            if (max_psnr_drop >= 0.0) bl["max_psnr_drop_db"] = max_psnr_drop;
            if (max_channel_psnr_drop >= 0.0) bl["max_channel_psnr_drop_db"] = max_channel_psnr_drop;
            if (max_channel_psnr_spread_increase >= 0.0) bl["max_channel_psnr_spread_increase_db"] = max_channel_psnr_spread_increase;
            if (max_channel_mae_spread_increase >= 0.0) bl["max_channel_mae_spread_increase"] = max_channel_mae_spread_increase;
            if (max_p01_psnr_drop >= 0.0) bl["max_p01_psnr_drop_db"] = max_p01_psnr_drop;
            if (max_p05_psnr_drop >= 0.0) bl["max_p05_psnr_drop_db"] = max_p05_psnr_drop;
            if (max_p10_psnr_drop >= 0.0) bl["max_p10_psnr_drop_db"] = max_p10_psnr_drop;
            if (max_p25_psnr_drop >= 0.0) bl["max_p25_psnr_drop_db"] = max_p25_psnr_drop;
            if (max_p50_psnr_drop >= 0.0) bl["max_p50_psnr_drop_db"] = max_p50_psnr_drop;
            if (max_p75_psnr_drop >= 0.0) bl["max_p75_psnr_drop_db"] = max_p75_psnr_drop;
            if (max_p90_psnr_drop >= 0.0) bl["max_p90_psnr_drop_db"] = max_p90_psnr_drop;
            if (max_worst_psnr_drop >= 0.0) bl["max_worst_psnr_drop_db"] = max_worst_psnr_drop;
            if (max_mae_increase >= 0.0) bl["max_mae_increase"] = max_mae_increase;
            if (max_p25_mae_increase >= 0.0) bl["max_p25_mae_increase"] = max_p25_mae_increase;
            if (max_p75_mae_increase >= 0.0) bl["max_p75_mae_increase"] = max_p75_mae_increase;
            if (max_p90_mae_increase >= 0.0) bl["max_p90_mae_increase"] = max_p90_mae_increase;
            if (max_p95_mae_increase >= 0.0) bl["max_p95_mae_increase"] = max_p95_mae_increase;
            if (max_p50_luma_diff_increase >= 0.0) bl["max_p50_luma_diff_increase"] = max_p50_luma_diff_increase;
            if (max_p95_luma_diff_increase >= 0.0) bl["max_p95_luma_diff_increase"] = max_p95_luma_diff_increase;
            if (max_rmse_increase >= 0.0) bl["max_rmse_increase"] = max_rmse_increase;
            if (max_exact_frac_drop >= 0.0) bl["max_exact_frac_drop"] = max_exact_frac_drop;
            if (max_q3_frac_drop >= 0.0) bl["max_q3_frac_drop"] = max_q3_frac_drop;
            if (max_luma_corr_drop >= 0.0) bl["max_luma_corr_drop"] = max_luma_corr_drop;
            if (max_audio_corr_drop >= 0.0) bl["max_audio_corr_drop"] = max_audio_corr_drop;
            if (max_rms_ratio_drift >= 0.0) bl["max_rms_ratio_drift"] = max_rms_ratio_drift;
            if (max_rms_p50_ratio_drift >= 0.0) bl["max_rms_p50_ratio_drift"] = max_rms_p50_ratio_drift;
            if (max_rms_p95_ratio_drift >= 0.0) bl["max_rms_p95_ratio_drift"] = max_rms_p95_ratio_drift;
            if (max_rms_max_ratio_drift >= 0.0) bl["max_rms_max_ratio_drift"] = max_rms_max_ratio_drift;
            if (max_active_rms_ratio_drift >= 0.0) bl["max_active_rms_ratio_drift"] = max_active_rms_ratio_drift;
            if (max_peak_ratio_drift >= 0.0) bl["max_peak_ratio_drift"] = max_peak_ratio_drift;
            if (max_audio_mean_rms_diff_increase >= 0.0) bl["max_audio_mean_rms_diff_increase"] = max_audio_mean_rms_diff_increase;
            if (max_audio_p50_rms_diff_increase >= 0.0) bl["max_audio_p50_rms_diff_increase"] = max_audio_p50_rms_diff_increase;
            if (max_audio_p95_rms_diff_increase >= 0.0) bl["max_audio_p95_rms_diff_increase"] = max_audio_p95_rms_diff_increase;
            JsonValue seg_diffs;
            JsonValue::Array bfail;
            const auto &bsegs = baseline_doc.at("segments").as_object();
            for (const auto &[name, cur] : doc.at("segments").as_object()) {
                auto it = bsegs.find(name);
                if (it == bsegs.end() || !it->second.is_object()) continue;
                const auto &bseg = it->second;
                const double cpsnr = cur.at("psnr_db").as_double(0.0);
                const double bpsnr = bseg.at("psnr_db").as_double(0.0);
                const double d_psnr = cpsnr - bpsnr;
                const double d_mae = cur.at("mean_abs_channel_error_0_to_255").as_double(0.0) -
                                     bseg.at("mean_abs_channel_error_0_to_255").as_double(0.0);
                JsonValue sd;
                sd["baseline_psnr_db"] = bpsnr;
                sd["psnr_delta_db"] = d_psnr;
                sd["mae_delta"] = d_mae;
                if (cur.has("min_channel_psnr_db") && bseg.has("min_channel_psnr_db")) {
                    const double d_cp = cur.at("min_channel_psnr_db").as_double(0.0) -
                                        bseg.at("min_channel_psnr_db").as_double(0.0);
                    sd["min_channel_psnr_delta_db"] = d_cp;
                    if (max_channel_psnr_drop >= 0.0 && d_cp < -max_channel_psnr_drop - 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": min_channel_psnr dropped by " << (-d_cp) << " dB > max_channel_psnr_drop " << max_channel_psnr_drop;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_channel_psnr_drop >= 0.0) {
                    bfail.emplace_back(name + ": min_channel_psnr_db in both current and baseline reports required for --max-channel-psnr-drop");
                }
                if (cur.has("channel_psnr_spread_db") && bseg.has("channel_psnr_spread_db")) {
                    const double d_sp = cur.at("channel_psnr_spread_db").as_double(0.0) -
                                        bseg.at("channel_psnr_spread_db").as_double(0.0);
                    sd["channel_psnr_spread_delta_db"] = d_sp;
                    if (max_channel_psnr_spread_increase >= 0.0 && d_sp > max_channel_psnr_spread_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": channel_psnr_spread_db increased by " << d_sp << " dB > max_channel_psnr_spread_increase " << max_channel_psnr_spread_increase;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_channel_psnr_spread_increase >= 0.0) {
                    bfail.emplace_back(name + ": channel_psnr_spread_db in both current and baseline reports required for --max-channel-psnr-spread-increase");
                }
                if (cur.has("channel_mae_spread") && bseg.has("channel_mae_spread")) {
                    const double d_msp = cur.at("channel_mae_spread").as_double(0.0) -
                                         bseg.at("channel_mae_spread").as_double(0.0);
                    sd["channel_mae_spread_delta"] = d_msp;
                    if (max_channel_mae_spread_increase >= 0.0 && d_msp > max_channel_mae_spread_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": channel_mae_spread increased by " << d_msp << " > max_channel_mae_spread_increase " << max_channel_mae_spread_increase;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_channel_mae_spread_increase >= 0.0) {
                    bfail.emplace_back(name + ": channel_mae_spread in both current and baseline reports required for --max-channel-mae-spread-increase");
                }
                if (cur.has("p01_frame_psnr_db") && bseg.has("p01_frame_psnr_db")) {
                    const double d_p01 = cur.at("p01_frame_psnr_db").as_double(0.0) -
                                         bseg.at("p01_frame_psnr_db").as_double(0.0);
                    sd["p01_psnr_delta_db"] = d_p01;
                    if (max_p01_psnr_drop >= 0.0 && d_p01 < -max_p01_psnr_drop - 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p01_frame_psnr dropped by " << (-d_p01) << " dB > max_p01_psnr_drop " << max_p01_psnr_drop;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p01_psnr_drop >= 0.0) {
                    bfail.emplace_back(name + ": p01_frame_psnr_db in both current and baseline reports required for --max-p01-psnr-drop");
                }
                if (cur.has("p05_frame_psnr_db") && bseg.has("p05_frame_psnr_db")) {
                    const double d_p05 = cur.at("p05_frame_psnr_db").as_double(0.0) -
                                         bseg.at("p05_frame_psnr_db").as_double(0.0);
                    sd["p05_psnr_delta_db"] = d_p05;
                    if (max_p05_psnr_drop >= 0.0 && d_p05 < -max_p05_psnr_drop - 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p05_frame_psnr dropped by " << (-d_p05) << " dB > max_p05_psnr_drop " << max_p05_psnr_drop;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p05_psnr_drop >= 0.0) {
                    bfail.emplace_back(name + ": p05_frame_psnr_db in both current and baseline reports required for --max-p05-psnr-drop");
                }
                if (cur.has("p10_frame_psnr_db") && bseg.has("p10_frame_psnr_db")) {
                    const double d_p10 = cur.at("p10_frame_psnr_db").as_double(0.0) -
                                         bseg.at("p10_frame_psnr_db").as_double(0.0);
                    sd["p10_psnr_delta_db"] = d_p10;
                    if (max_p10_psnr_drop >= 0.0 && d_p10 < -max_p10_psnr_drop - 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p10_frame_psnr dropped by " << (-d_p10) << " dB > max_p10_psnr_drop " << max_p10_psnr_drop;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p10_psnr_drop >= 0.0) {
                    bfail.emplace_back(name + ": p10_frame_psnr_db in both current and baseline reports required for --max-p10-psnr-drop");
                }
                if (cur.has("p25_frame_psnr_db") && bseg.has("p25_frame_psnr_db")) {
                    const double d_p25 = cur.at("p25_frame_psnr_db").as_double(0.0) -
                                         bseg.at("p25_frame_psnr_db").as_double(0.0);
                    sd["p25_psnr_delta_db"] = d_p25;
                    if (max_p25_psnr_drop >= 0.0 && d_p25 < -max_p25_psnr_drop - 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p25_frame_psnr dropped by " << (-d_p25) << " dB > max_p25_psnr_drop " << max_p25_psnr_drop;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p25_psnr_drop >= 0.0) {
                    bfail.emplace_back(name + ": p25_frame_psnr_db in both current and baseline reports required for --max-p25-psnr-drop");
                }
                if (cur.has("p50_frame_psnr_db") && bseg.has("p50_frame_psnr_db")) {
                    const double d_p50 = cur.at("p50_frame_psnr_db").as_double(0.0) -
                                         bseg.at("p50_frame_psnr_db").as_double(0.0);
                    sd["p50_psnr_delta_db"] = d_p50;
                    if (max_p50_psnr_drop >= 0.0 && d_p50 < -max_p50_psnr_drop - 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p50_frame_psnr dropped by " << (-d_p50) << " dB > max_p50_psnr_drop " << max_p50_psnr_drop;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p50_psnr_drop >= 0.0) {
                    bfail.emplace_back(name + ": p50_frame_psnr_db in both current and baseline reports required for --max-p50-psnr-drop");
                }
                if (cur.has("p75_frame_psnr_db") && bseg.has("p75_frame_psnr_db")) {
                    const double d_p75 = cur.at("p75_frame_psnr_db").as_double(0.0) -
                                         bseg.at("p75_frame_psnr_db").as_double(0.0);
                    sd["p75_psnr_delta_db"] = d_p75;
                    if (max_p75_psnr_drop >= 0.0 && d_p75 < -max_p75_psnr_drop - 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p75_frame_psnr dropped by " << (-d_p75) << " dB > max_p75_psnr_drop " << max_p75_psnr_drop;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p75_psnr_drop >= 0.0) {
                    bfail.emplace_back(name + ": p75_frame_psnr_db in both current and baseline reports required for --max-p75-psnr-drop");
                }
                if (cur.has("p90_frame_psnr_db") && bseg.has("p90_frame_psnr_db")) {
                    const double d_p90p = cur.at("p90_frame_psnr_db").as_double(0.0) -
                                          bseg.at("p90_frame_psnr_db").as_double(0.0);
                    sd["p90_psnr_delta_db"] = d_p90p;
                    if (max_p90_psnr_drop >= 0.0 && d_p90p < -max_p90_psnr_drop - 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p90_frame_psnr dropped by " << (-d_p90p) << " dB > max_p90_psnr_drop " << max_p90_psnr_drop;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p90_psnr_drop >= 0.0) {
                    bfail.emplace_back(name + ": p90_frame_psnr_db in both current and baseline reports required for --max-p90-psnr-drop");
                }
                if (cur.has("worst_frame_psnr_db") && bseg.has("worst_frame_psnr_db")) {
                    const double d_wpsnr = cur.at("worst_frame_psnr_db").as_double(0.0) -
                                           bseg.at("worst_frame_psnr_db").as_double(0.0);
                    sd["worst_psnr_delta_db"] = d_wpsnr;
                    if (max_worst_psnr_drop >= 0.0 && d_wpsnr < -max_worst_psnr_drop - 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": worst_frame_psnr dropped by " << (-d_wpsnr) << " dB > max_worst_psnr_drop " << max_worst_psnr_drop;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_worst_psnr_drop >= 0.0) {
                    bfail.emplace_back(name + ": worst_frame_psnr_db in both current and baseline reports required for --max-worst-psnr-drop");
                }
                const double d_exact = cur.at("pixel_fraction_exact").as_double(0.0) -
                                       bseg.at("pixel_fraction_exact").as_double(0.0);
                sd["exact_frac_delta"] = d_exact;
                if (max_exact_frac_drop >= 0.0 && d_exact < -max_exact_frac_drop - 1e-9) {
                    std::ostringstream ss;
                    ss << name << ": exact_frac dropped by " << (-d_exact) << " > max_exact_frac_drop " << max_exact_frac_drop;
                    bfail.emplace_back(ss.str());
                }
                const double d_q3 = cur.at("pixel_fraction_after_3bit_quantization").as_double(0.0) -
                                    bseg.at("pixel_fraction_after_3bit_quantization").as_double(0.0);
                sd["q3_frac_delta"] = d_q3;
                if (max_q3_frac_drop >= 0.0 && d_q3 < -max_q3_frac_drop - 1e-9) {
                    std::ostringstream ss;
                    ss << name << ": q3_frac dropped by " << (-d_q3) << " > max_q3_frac_drop " << max_q3_frac_drop;
                    bfail.emplace_back(ss.str());
                }
                if (cur.has("luma_correlation") && bseg.has("luma_correlation")) {
                    const double d_lc = cur.at("luma_correlation").as_double(0.0) -
                                        bseg.at("luma_correlation").as_double(0.0);
                    sd["luma_corr_delta"] = d_lc;
                    if (max_luma_corr_drop >= 0.0 && d_lc < -max_luma_corr_drop - 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": luma_correlation dropped by " << (-d_lc) << " > max_luma_corr_drop " << max_luma_corr_drop;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_luma_corr_drop >= 0.0) {
                    bfail.emplace_back(name + ": luma_correlation in both current and baseline reports required for --max-luma-corr-drop");
                }
                if (max_psnr_drop >= 0.0 && d_psnr < -max_psnr_drop - 1e-9) {
                    std::ostringstream ss;
                    ss << name << ": psnr dropped by " << (-d_psnr) << " dB > max_psnr_drop " << max_psnr_drop;
                    bfail.emplace_back(ss.str());
                }
                if (max_mae_increase >= 0.0 && d_mae > max_mae_increase + 1e-9) {
                    std::ostringstream ss;
                    ss << name << ": mae increased by " << d_mae << " > max_mae_increase " << max_mae_increase;
                    bfail.emplace_back(ss.str());
                }
                if (cur.has("p25_frame_mae") && bseg.has("p25_frame_mae")) {
                    const double d_p25m = cur.at("p25_frame_mae").as_double(0.0) - bseg.at("p25_frame_mae").as_double(0.0);
                    sd["p25_mae_delta"] = d_p25m;
                    if (max_p25_mae_increase >= 0.0 && d_p25m > max_p25_mae_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p25_frame_mae increased by " << d_p25m << " > max_p25_mae_increase " << max_p25_mae_increase;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p25_mae_increase >= 0.0) {
                    bfail.emplace_back(name + ": p25_frame_mae in both current and baseline reports required for --max-p25-mae-increase");
                }
                if (cur.has("p75_frame_mae") && bseg.has("p75_frame_mae")) {
                    const double d_p75m = cur.at("p75_frame_mae").as_double(0.0) - bseg.at("p75_frame_mae").as_double(0.0);
                    sd["p75_mae_delta"] = d_p75m;
                    if (max_p75_mae_increase >= 0.0 && d_p75m > max_p75_mae_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p75_frame_mae increased by " << d_p75m << " > max_p75_mae_increase " << max_p75_mae_increase;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p75_mae_increase >= 0.0) {
                    bfail.emplace_back(name + ": p75_frame_mae in both current and baseline reports required for --max-p75-mae-increase");
                }
                if (cur.has("p90_frame_mae") && bseg.has("p90_frame_mae")) {
                    const double d_p90 = cur.at("p90_frame_mae").as_double(0.0) - bseg.at("p90_frame_mae").as_double(0.0);
                    sd["p90_mae_delta"] = d_p90;
                    if (max_p90_mae_increase >= 0.0 && d_p90 > max_p90_mae_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p90_frame_mae increased by " << d_p90 << " > max_p90_mae_increase " << max_p90_mae_increase;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p90_mae_increase >= 0.0) {
                    bfail.emplace_back(name + ": p90_frame_mae in both current and baseline reports required for --max-p90-mae-increase");
                }
                if (cur.has("p95_frame_mae") && bseg.has("p95_frame_mae")) {
                    const double d_p95 = cur.at("p95_frame_mae").as_double(0.0) - bseg.at("p95_frame_mae").as_double(0.0);
                    sd["p95_mae_delta"] = d_p95;
                    if (max_p95_mae_increase >= 0.0 && d_p95 > max_p95_mae_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p95_frame_mae increased by " << d_p95 << " > max_p95_mae_increase " << max_p95_mae_increase;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p95_mae_increase >= 0.0) {
                    bfail.emplace_back(name + ": p95_frame_mae in both current and baseline reports required for --max-p95-mae-increase");
                }
                if (cur.has("p50_frame_luma_diff") && bseg.has("p50_frame_luma_diff")) {
                    const double d_p50l = cur.at("p50_frame_luma_diff").as_double(0.0) - bseg.at("p50_frame_luma_diff").as_double(0.0);
                    sd["p50_luma_diff_delta"] = d_p50l;
                    if (max_p50_luma_diff_increase >= 0.0 && d_p50l > max_p50_luma_diff_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p50_frame_luma_diff increased by " << d_p50l << " > max_p50_luma_diff_increase " << max_p50_luma_diff_increase;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p50_luma_diff_increase >= 0.0) {
                    bfail.emplace_back(name + ": p50_frame_luma_diff in both current and baseline reports required for --max-p50-luma-diff-increase");
                }
                if (cur.has("p95_frame_luma_diff") && bseg.has("p95_frame_luma_diff")) {
                    const double d_p95l = cur.at("p95_frame_luma_diff").as_double(0.0) - bseg.at("p95_frame_luma_diff").as_double(0.0);
                    sd["p95_luma_diff_delta"] = d_p95l;
                    if (max_p95_luma_diff_increase >= 0.0 && d_p95l > max_p95_luma_diff_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": p95_frame_luma_diff increased by " << d_p95l << " > max_p95_luma_diff_increase " << max_p95_luma_diff_increase;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_p95_luma_diff_increase >= 0.0) {
                    bfail.emplace_back(name + ": p95_frame_luma_diff in both current and baseline reports required for --max-p95-luma-diff-increase");
                }
                if (cur.has("mean_rmse") && bseg.has("mean_rmse")) {
                    const double d_rmse = cur.at("mean_rmse").as_double(0.0) - bseg.at("mean_rmse").as_double(0.0);
                    sd["mean_rmse_delta"] = d_rmse;
                    if (max_rmse_increase >= 0.0 && d_rmse > max_rmse_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << name << ": mean_rmse increased by " << d_rmse << " > max_rmse_increase " << max_rmse_increase;
                        bfail.emplace_back(ss.str());
                    }
                } else if (max_rmse_increase >= 0.0) {
                    bfail.emplace_back(name + ": mean_rmse in both current and baseline reports required for --max-rmse-increase");
                }
                seg_diffs[name] = std::move(sd);
            }
            bl["segments"] = std::move(seg_diffs);
            if (doc.has("audio") && baseline_doc.has("audio") && baseline_doc.at("audio").is_object()) {
                const double d_corr = doc.at("audio").at("envelope_correlation").as_double(0.0) -
                                      baseline_doc.at("audio").at("envelope_correlation").as_double(0.0);
                const double d_rms = doc.at("audio").at("rms_ratio").as_double(0.0) -
                                     baseline_doc.at("audio").at("rms_ratio").as_double(0.0);
                const bool have_p50r = doc.at("audio").has("rms_p50_ratio") && baseline_doc.at("audio").has("rms_p50_ratio");
                const double d_p50r = have_p50r ? (doc.at("audio").at("rms_p50_ratio").as_double(0.0) -
                                                   baseline_doc.at("audio").at("rms_p50_ratio").as_double(0.0)) : 0.0;
                const bool have_p95r = doc.at("audio").has("rms_p95_ratio") && baseline_doc.at("audio").has("rms_p95_ratio");
                const double d_p95r = have_p95r ? (doc.at("audio").at("rms_p95_ratio").as_double(0.0) -
                                                   baseline_doc.at("audio").at("rms_p95_ratio").as_double(0.0)) : 0.0;
                const bool have_maxr = doc.at("audio").has("rms_max_ratio") && baseline_doc.at("audio").has("rms_max_ratio");
                const double d_maxr = have_maxr ? (doc.at("audio").at("rms_max_ratio").as_double(0.0) -
                                                   baseline_doc.at("audio").at("rms_max_ratio").as_double(0.0)) : 0.0;
                const bool have_actr = doc.at("audio").has("active_rms_ratio_median") && baseline_doc.at("audio").has("active_rms_ratio_median");
                const double d_actr = have_actr ? (doc.at("audio").at("active_rms_ratio_median").as_double(0.0) -
                                                   baseline_doc.at("audio").at("active_rms_ratio_median").as_double(0.0)) : 0.0;
                const bool have_pkr = doc.at("audio").has("peak_ratio") && baseline_doc.at("audio").has("peak_ratio");
                const double d_pkr = have_pkr ? (doc.at("audio").at("peak_ratio").as_double(0.0) -
                                                 baseline_doc.at("audio").at("peak_ratio").as_double(0.0)) : 0.0;
                const bool have_meand = doc.at("audio").has("mean_frame_rms_diff") && baseline_doc.at("audio").has("mean_frame_rms_diff");
                const double d_meand = have_meand ? (doc.at("audio").at("mean_frame_rms_diff").as_double(0.0) -
                                                     baseline_doc.at("audio").at("mean_frame_rms_diff").as_double(0.0)) : 0.0;
                const bool have_p50d = doc.at("audio").has("p50_frame_rms_diff") && baseline_doc.at("audio").has("p50_frame_rms_diff");
                const double d_p50d = have_p50d ? (doc.at("audio").at("p50_frame_rms_diff").as_double(0.0) -
                                                   baseline_doc.at("audio").at("p50_frame_rms_diff").as_double(0.0)) : 0.0;
                const bool have_p95d = doc.at("audio").has("p95_frame_rms_diff") && baseline_doc.at("audio").has("p95_frame_rms_diff");
                const double d_p95d = have_p95d ? (doc.at("audio").at("p95_frame_rms_diff").as_double(0.0) -
                                                   baseline_doc.at("audio").at("p95_frame_rms_diff").as_double(0.0)) : 0.0;
                JsonValue ad;
                ad["corr_delta"] = d_corr;
                ad["rms_ratio_delta"] = d_rms;
                if (have_p50r) ad["rms_p50_ratio_delta"] = d_p50r;
                if (have_p95r) ad["rms_p95_ratio_delta"] = d_p95r;
                if (have_maxr) ad["rms_max_ratio_delta"] = d_maxr;
                if (have_actr) ad["active_rms_ratio_median_delta"] = d_actr;
                if (have_pkr) ad["peak_ratio_delta"] = d_pkr;
                if (have_meand) ad["mean_rms_diff_delta"] = d_meand;
                if (have_p50d) ad["p50_rms_diff_delta"] = d_p50d;
                if (have_p95d) ad["p95_rms_diff_delta"] = d_p95d;
                ad["lag_delta"] = doc.at("audio").at("best_lag_frames").as_int(0) -
                                  baseline_doc.at("audio").at("best_lag_frames").as_int(0);
                if (max_audio_corr_drop >= 0.0 && d_corr < -max_audio_corr_drop - 1e-9) {
                    std::ostringstream ss;
                    ss << "audio: corr dropped by " << (-d_corr) << " > max_audio_corr_drop " << max_audio_corr_drop;
                    bfail.emplace_back(ss.str());
                }
                if (max_rms_ratio_drift >= 0.0 && std::abs(d_rms) > max_rms_ratio_drift + 1e-9) {
                    std::ostringstream ss;
                    ss << "audio: |rms_ratio_delta| " << std::abs(d_rms) << " > max_rms_ratio_drift " << max_rms_ratio_drift;
                    bfail.emplace_back(ss.str());
                }
                if (max_rms_p50_ratio_drift >= 0.0) {
                    if (!have_p50r) {
                        bfail.emplace_back("audio rms_p50_ratio in both current and baseline reports required for --max-rms-p50-ratio-drift");
                    } else if (std::abs(d_p50r) > max_rms_p50_ratio_drift + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio: |rms_p50_ratio_delta| " << std::abs(d_p50r) << " > max_rms_p50_ratio_drift " << max_rms_p50_ratio_drift;
                        bfail.emplace_back(ss.str());
                    }
                }
                if (max_rms_p95_ratio_drift >= 0.0) {
                    if (!have_p95r) {
                        bfail.emplace_back("audio rms_p95_ratio in both current and baseline reports required for --max-rms-p95-ratio-drift");
                    } else if (std::abs(d_p95r) > max_rms_p95_ratio_drift + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio: |rms_p95_ratio_delta| " << std::abs(d_p95r) << " > max_rms_p95_ratio_drift " << max_rms_p95_ratio_drift;
                        bfail.emplace_back(ss.str());
                    }
                }
                if (max_rms_max_ratio_drift >= 0.0) {
                    if (!have_maxr) {
                        bfail.emplace_back("audio rms_max_ratio in both current and baseline reports required for --max-rms-max-ratio-drift");
                    } else if (std::abs(d_maxr) > max_rms_max_ratio_drift + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio: |rms_max_ratio_delta| " << std::abs(d_maxr) << " > max_rms_max_ratio_drift " << max_rms_max_ratio_drift;
                        bfail.emplace_back(ss.str());
                    }
                }
                if (max_active_rms_ratio_drift >= 0.0) {
                    if (!have_actr) {
                        bfail.emplace_back("audio active_rms_ratio_median in both current and baseline reports required for --max-active-rms-ratio-drift");
                    } else if (std::abs(d_actr) > max_active_rms_ratio_drift + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio: |active_rms_ratio_median_delta| " << std::abs(d_actr) << " > max_active_rms_ratio_drift " << max_active_rms_ratio_drift;
                        bfail.emplace_back(ss.str());
                    }
                }
                if (max_peak_ratio_drift >= 0.0) {
                    if (!have_pkr) {
                        bfail.emplace_back("audio peak_ratio in both current and baseline reports required for --max-peak-ratio-drift");
                    } else if (std::abs(d_pkr) > max_peak_ratio_drift + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio: |peak_ratio_delta| " << std::abs(d_pkr) << " > max_peak_ratio_drift " << max_peak_ratio_drift;
                        bfail.emplace_back(ss.str());
                    }
                }
                if (max_audio_mean_rms_diff_increase >= 0.0) {
                    if (!have_meand) {
                        bfail.emplace_back("audio mean_frame_rms_diff in both current and baseline reports required for --max-audio-mean-rms-diff-increase");
                    } else if (d_meand > max_audio_mean_rms_diff_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio: mean_frame_rms_diff increased by " << d_meand << " > max_audio_mean_rms_diff_increase " << max_audio_mean_rms_diff_increase;
                        bfail.emplace_back(ss.str());
                    }
                }
                if (max_audio_p50_rms_diff_increase >= 0.0) {
                    if (!have_p50d) {
                        bfail.emplace_back("audio p50_frame_rms_diff in both current and baseline reports required for --max-audio-p50-rms-diff-increase");
                    } else if (d_p50d > max_audio_p50_rms_diff_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio: p50_frame_rms_diff increased by " << d_p50d << " > max_audio_p50_rms_diff_increase " << max_audio_p50_rms_diff_increase;
                        bfail.emplace_back(ss.str());
                    }
                }
                if (max_audio_p95_rms_diff_increase >= 0.0) {
                    if (!have_p95d) {
                        bfail.emplace_back("audio p95_frame_rms_diff in both current and baseline reports required for --max-audio-p95-rms-diff-increase");
                    } else if (d_p95d > max_audio_p95_rms_diff_increase + 1e-9) {
                        std::ostringstream ss;
                        ss << "audio: p95_frame_rms_diff increased by " << d_p95d << " > max_audio_p95_rms_diff_increase " << max_audio_p95_rms_diff_increase;
                        bfail.emplace_back(ss.str());
                    }
                }
                bl["audio"] = std::move(ad);
            } else if (max_audio_corr_drop >= 0.0 || max_rms_ratio_drift >= 0.0 || max_rms_p50_ratio_drift >= 0.0 || max_rms_p95_ratio_drift >= 0.0 || max_rms_max_ratio_drift >= 0.0 || max_active_rms_ratio_drift >= 0.0 || max_peak_ratio_drift >= 0.0 || max_audio_mean_rms_diff_increase >= 0.0 || max_audio_p50_rms_diff_increase >= 0.0 || max_audio_p95_rms_diff_increase >= 0.0) {
                bfail.emplace_back("audio comparison in both current and baseline reports required for --max-audio-corr-drop/--max-rms-ratio-drift/--max-rms-p50-ratio-drift/--max-rms-p95-ratio-drift/--max-rms-max-ratio-drift/--max-active-rms-ratio-drift/--max-peak-ratio-drift/--max-audio-mean-rms-diff-increase/--max-audio-p50-rms-diff-increase/--max-audio-p95-rms-diff-increase");
            }
            bl["passed"] = bfail.empty();
            bl["failures"] = bfail;
            if (!bfail.empty()) doc["status"] = "failed";
            doc["baseline"] = std::move(bl);
        }
        return doc;
    }

    static std::string format_summary_md(const JsonValue &doc) {
        std::ostringstream md;
        md << std::fixed << std::setprecision(2);
        md << "# BootHush SNES Parity Report\n\n";
        md << "- **Status**: `" << doc.at("status").as_string() << "`";
        if (doc.has("stride")) md << " | **Stride**: " << doc.at("stride").as_u64(1);
        if (doc.has("roi") && doc.at("roi").is_array() && doc.at("roi").as_array().size() == 4) {
            const auto &ra = doc.at("roi").as_array();
            md << " | **ROI**: `" << ra[0].as_u64(0) << ":" << ra[1].as_u64(0)
               << ":" << ra[2].as_u64(0) << "x" << ra[3].as_u64(0) << "`";
        }
        md << "\n";
        if (doc.has("audio") && doc.at("audio").is_object()) {
            const auto &au = doc.at("audio");
            md << std::setprecision(4)
               << "- **Audio**: corr `" << au.at("envelope_correlation").as_double(0.0) << "`"
               << std::setprecision(3)
               << ", rms_ratio `" << au.at("rms_ratio").as_double(0.0) << "`"
               << ", p50_ratio `" << au.at("rms_p50_ratio").as_double(0.0) << "`"
               << ", p95_ratio `" << au.at("rms_p95_ratio").as_double(0.0) << "`"
               << ", max_ratio `" << au.at("rms_max_ratio").as_double(0.0) << "`";
            if (au.has("active_rms_ratio_median")) {
                md << ", active_median `" << au.at("active_rms_ratio_median").as_double(0.0) << "`";
            }
            if (au.has("active_frame_fraction")) {
                md << ", active_frac `" << au.at("active_frame_fraction").as_double(0.0) << "`";
            }
            md << ", lag `" << au.at("best_lag_frames").as_int(0) << "f`"
               << ", port peak `" << au.at("port_peak_sample").as_int(0) << "`"
               << ", peak_ratio `" << au.at("peak_ratio").as_double(0.0) << "`"
               << ", clipped `" << au.at("port_clipped_samples").as_u64(0) << "`"
               << ", silent `" << au.at("port_silent_frames").as_u64(0) << "f`"
               << ", silence_delta `" << au.at("silence_frame_delta").as_int(0) << "f`"
               << std::setprecision(1)
               << ", p95_diff `" << au.at("p95_frame_rms_diff").as_double(0.0) << "`\n"
               << std::setprecision(2);
        }
        if (doc.has("thresholds") && doc.at("thresholds").is_object()) {
            const auto &th = doc.at("thresholds");
            md << "- **Thresholds**: `" << (th.at("passed").as_bool(false) ? "passed" : "failed") << "`\n";
        }
        if (doc.has("baseline") && doc.at("baseline").is_object()) {
            const auto &bl = doc.at("baseline");
            md << "- **Baseline**: `" << (bl.at("passed").as_bool(false) ? "passed" : "failed") << "`\n";
        }
        md << "\n| Segment | Frames | PSNR (dB) | p50 PSNR | p25 PSNR | p01 PSNR | Min Ch PSNR | Ch Spread | Worst PSNR | MAE | p90 MAE | p95 MAE | p95 Luma | 3-bit Match | Luma Corr |\n";
        md << "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
        if (doc.has("segments") && doc.at("segments").is_object()) {
            for (const auto &[name, seg] : doc.at("segments").as_object()) {
                md << "| `" << name << "` | " << seg.at("frames_compared").as_u64(0)
                   << " | " << seg.at("psnr_db").as_double(0.0)
                   << " | " << seg.at("p50_frame_psnr_db").as_double(0.0)
                   << " | " << seg.at("p25_frame_psnr_db").as_double(0.0)
                   << " | " << seg.at("p01_frame_psnr_db").as_double(0.0)
                   << " | " << seg.at("min_channel_psnr_db").as_double(0.0)
                   << " | " << seg.at("channel_psnr_spread_db").as_double(0.0)
                   << " | " << seg.at("worst_frame_psnr_db").as_double(0.0)
                   << " | " << seg.at("mean_abs_channel_error_0_to_255").as_double(0.0)
                   << " | " << seg.at("p90_frame_mae").as_double(0.0)
                   << " | " << seg.at("p95_frame_mae").as_double(0.0)
                   << " | " << seg.at("p95_frame_luma_diff").as_double(0.0)
                   << " | " << (seg.at("pixel_fraction_after_3bit_quantization").as_double(0.0) * 100.0) << "% | ";
                if (seg.has("luma_correlation")) {
                    md << std::setprecision(4) << seg.at("luma_correlation").as_double(0.0)
                       << " (" << seg.at("best_luma_lag_frames").as_int(0) << "f)" << std::setprecision(2);
                } else {
                    md << "-";
                }
                md << " |\n";
            }
        }
        return md.str();
    }
};

inline int run_inspect_snes_cli(int argc, const char *const *argv) {
    std::string dump_dir, report_path;
    bool hash_streams = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--inspect-snes" && i + 1 < argc) dump_dir = argv[++i];
        else if (arg == "--report" && i + 1 < argc) report_path = argv[++i];
        else if (arg == "--hash") hash_streams = true;
        else {
            JsonValue out;
            out["status"] = "error";
            out["error"] = "usage: --inspect-snes DUMP_DIR [--hash] [--report REPORT.json]";
            std::cout << json_canonical(out) << "\n";
            return 2;
        }
    }
    if (dump_dir.empty()) {
        JsonValue out;
        out["status"] = "error";
        out["error"] = "--inspect-snes requires DUMP_DIR";
        std::cout << json_canonical(out) << "\n";
        return 2;
    }
    JsonValue report;
    std::string err;
    if (!inspect_snes_dump(board_path_utf8(dump_dir), hash_streams, report, err)) {
        JsonValue out;
        out["status"] = "error";
        out["error"] = err;
        std::cout << json_canonical(out) << "\n";
        return 2;
    }
    const std::string body = json_canonical(report) + "\n";
    if (!report_path.empty() && !write_text_file(report_path, body, false, err)) {
        JsonValue out;
        out["status"] = "output_error";
        out["error"] = err;
        std::cout << json_canonical(out) << "\n";
        return 2;
    }
    std::cout << body;
    return report.at("status").as_string() == "ok" ? 0 : 1;
}

inline int run_compare_snes_cli(int argc, const char *const *argv) {
    std::string dump_dir, port_frames, port_wav, report_path, summary_md_path, diff_dir, csv_path, audio_csv_path, scenes_path, baseline_path, roi_spec;
    std::vector<std::string> range_specs;
    uint32_t port_w = SnesDumpLayout::kWidth, port_h = SnesDumpLayout::kHeight;
    uint32_t audio_first = 0, audio_count = 0, stride = 1, top_diffs = 1, diff_scale = 0;
    bool check_audio = false;
    double min_psnr = -1.0, min_channel_psnr = -1.0, max_channel_psnr_spread = -1.0, min_p01_psnr = -1.0, min_p05_psnr = -1.0, min_p10_psnr = -1.0, min_p25_psnr = -1.0, min_p50_psnr = -1.0, min_p75_psnr = -1.0, min_p90_psnr = -1.0, max_mae = -1.0, max_channel_mae = -1.0, max_channel_mae_spread = -1.0, max_mean_rmse = -1.0, max_p25_mae = -1.0, max_p50_mae = -1.0, max_p75_mae = -1.0, max_p90_mae = -1.0, max_p95_mae = -1.0, max_p99_mae = -1.0, min_worst_psnr = -1.0, max_worst_mae = -1.0, max_worst_bbox_frac = -1.0, min_exact_frac = -1.0, min_exact_frame_frac = -1.0, min_q3_frac = -1.0, min_worst_q3_frac = -1.0, max_channel_bias = -1.0, max_luma_diff = -1.0, max_p50_luma_diff = -1.0, max_p95_luma_diff = -1.0, max_frame_luma_diff = -1.0, max_luma_std_diff = -1.0, max_luma_step_delta = -1.0, min_luma_corr = -2.0, min_audio_corr = -2.0, min_rms_ratio = -1.0, max_rms_ratio = -1.0, min_rms_p10_ratio = -1.0, max_rms_p10_ratio = -1.0, min_rms_p25_ratio = -1.0, max_rms_p25_ratio = -1.0, min_rms_p50_ratio = -1.0, max_rms_p50_ratio = -1.0, min_rms_p95_ratio = -1.0, max_rms_p95_ratio = -1.0, min_rms_max_ratio = -1.0, max_rms_max_ratio = -1.0, min_peak_ratio = -1.0, max_peak_ratio = -1.0, min_active_rms_ratio = -1.0, max_active_rms_ratio = -1.0, min_active_audio_frac = -1.0, max_audio_mean_rms_diff = -1.0, max_audio_p50_rms_diff = -1.0, max_audio_p95_rms_diff = -1.0, max_audio_max_rms_diff = -1.0, max_psnr_drop = -1.0, max_channel_psnr_drop = -1.0, max_channel_psnr_spread_increase = -1.0, max_channel_mae_spread_increase = -1.0, max_p01_psnr_drop = -1.0, max_p05_psnr_drop = -1.0, max_p10_psnr_drop = -1.0, max_p25_psnr_drop = -1.0, max_p50_psnr_drop = -1.0, max_p75_psnr_drop = -1.0, max_p90_psnr_drop = -1.0, max_worst_psnr_drop = -1.0, max_mae_increase = -1.0, max_p25_mae_increase = -1.0, max_p75_mae_increase = -1.0, max_p90_mae_increase = -1.0, max_p95_mae_increase = -1.0, max_p50_luma_diff_increase = -1.0, max_p95_luma_diff_increase = -1.0, max_rmse_increase = -1.0, max_exact_frac_drop = -1.0, max_q3_frac_drop = -1.0, max_luma_corr_drop = -1.0, max_audio_corr_drop = -1.0, max_rms_ratio_drift = -1.0, max_rms_p50_ratio_drift = -1.0, max_rms_p95_ratio_drift = -1.0, max_rms_max_ratio_drift = -1.0, max_active_rms_ratio_drift = -1.0, max_peak_ratio_drift = -1.0, max_audio_mean_rms_diff_increase = -1.0, max_audio_p50_rms_diff_increase = -1.0, max_audio_p95_rms_diff_increase = -1.0;
    int max_video_lag = -1, max_audio_lag = -1;
    int64_t max_audio_clip = -1, min_audio_peak = -1, max_audio_peak = -1, max_audio_silent_frames = -1, max_audio_silence_delta = -1, max_diff_frames = -1, min_exact_frames = -1, min_nonblack_frames = -1, max_black_frame_delta = -1, max_channel_err_limit = -1, min_peak_levels = -1;
    auto bad_number = [](const std::string &arg) {
        JsonValue out;
        out["status"] = "error";
        out["error"] = "invalid value for " + arg;
        std::cout << json_canonical(out) << "\n";
        return 2;
    };

    auto parse_u32 = [](const std::string &s, uint32_t &v) {
        if (s.empty()) return false;
        uint64_t t = 0;
        for (char c : s) {
            if (c < '0' || c > '9') return false;
            t = t * 10 + uint64_t(c - '0');
            if (t > UINT32_MAX) return false;
        }
        v = static_cast<uint32_t>(t);
        return true;
    };

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--compare-snes" && i + 1 < argc) dump_dir = argv[++i];
        else if (arg == "--port-frames" && i + 1 < argc) port_frames = argv[++i];
        else if (arg == "--port-width" && i + 1 < argc) { if (!parse_u32(argv[++i], port_w) || !port_w) return bad_number(arg); }
        else if (arg == "--port-height" && i + 1 < argc) { if (!parse_u32(argv[++i], port_h) || !port_h) return bad_number(arg); }
        else if (arg == "--port-wav" && i + 1 < argc) { port_wav = argv[++i]; check_audio = true; }
        else if (arg == "--snes-range" && i + 1 < argc) range_specs.push_back(argv[++i]);
        else if (arg == "--snes-roi" && i + 1 < argc && roi_spec.empty()) roi_spec = argv[++i];
        else if (arg == "--snes-scenes" && i + 1 < argc && scenes_path.empty()) scenes_path = argv[++i];
        else if (arg == "--snes-baseline" && i + 1 < argc && baseline_path.empty()) baseline_path = argv[++i];
        else if (arg == "--max-psnr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_psnr_drop, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-channel-psnr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_channel_psnr_drop, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-channel-psnr-spread-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_channel_psnr_spread_increase, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-channel-mae-spread-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_channel_mae_spread_increase, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p01-psnr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p01_psnr_drop, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-p05-psnr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p05_psnr_drop, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-p10-psnr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p10_psnr_drop, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-p25-psnr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p25_psnr_drop, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-p50-psnr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p50_psnr_drop, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-p75-psnr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p75_psnr_drop, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-p90-psnr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p90_psnr_drop, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-worst-psnr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_worst_psnr_drop, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-mae-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_mae_increase, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p25-mae-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p25_mae_increase, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p75-mae-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p75_mae_increase, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p90-mae-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p90_mae_increase, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p95-mae-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p95_mae_increase, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p50-luma-diff-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p50_luma_diff_increase, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p95-luma-diff-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p95_luma_diff_increase, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-rmse-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rmse_increase, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-exact-frac-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_exact_frac_drop, 0.0, 1.0)) return bad_number(arg); }
        else if (arg == "--max-q3-frac-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_q3_frac_drop, 0.0, 1.0)) return bad_number(arg); }
        else if (arg == "--max-luma-corr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_luma_corr_drop, 0.0, 2.0)) return bad_number(arg); }
        else if (arg == "--max-audio-corr-drop" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_audio_corr_drop, 0.0, 2.0)) return bad_number(arg); }
        else if (arg == "--max-rms-ratio-drift" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rms_ratio_drift, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-rms-p50-ratio-drift" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rms_p50_ratio_drift, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-rms-p95-ratio-drift" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rms_p95_ratio_drift, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-rms-max-ratio-drift" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rms_max_ratio_drift, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-active-rms-ratio-drift" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_active_rms_ratio_drift, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-peak-ratio-drift" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_peak_ratio_drift, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-audio-mean-rms-diff-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_audio_mean_rms_diff_increase, 0.0, 32768.0)) return bad_number(arg); }
        else if (arg == "--max-audio-p50-rms-diff-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_audio_p50_rms_diff_increase, 0.0, 32768.0)) return bad_number(arg); }
        else if (arg == "--max-audio-p95-rms-diff-increase" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_audio_p95_rms_diff_increase, 0.0, 32768.0)) return bad_number(arg); }
        else if (arg == "--snes-audio-first" && i + 1 < argc) { if (!parse_u32(argv[++i], audio_first)) return bad_number(arg); }
        else if (arg == "--snes-audio-count" && i + 1 < argc) { if (!parse_u32(argv[++i], audio_count)) return bad_number(arg); }
        else if (arg == "--snes-stride" && i + 1 < argc) { if (!parse_u32(argv[++i], stride) || !stride || stride > 216000) return bad_number(arg); }
        else if (arg == "--snes-diff-dir" && i + 1 < argc) diff_dir = argv[++i];
        else if (arg == "--snes-top-diffs" && i + 1 < argc) { if (!parse_u32(argv[++i], top_diffs) || !top_diffs || top_diffs > 5) return bad_number(arg); }
        else if (arg == "--snes-diff-scale" && i + 1 < argc) { if (diff_scale || !parse_u32(argv[++i], diff_scale) || !diff_scale || diff_scale > 16) return bad_number(arg); }
        else if (arg == "--snes-csv" && i + 1 < argc) csv_path = argv[++i];
        else if (arg == "--snes-audio-csv" && i + 1 < argc) audio_csv_path = argv[++i];
        else if (arg == "--min-psnr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_psnr, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--min-channel-psnr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_channel_psnr, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-channel-psnr-spread" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_channel_psnr_spread, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--min-p01-psnr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_p01_psnr, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--min-p05-psnr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_p05_psnr, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--min-p10-psnr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_p10_psnr, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--min-p25-psnr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_p25_psnr, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--min-p50-psnr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_p50_psnr, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--min-p75-psnr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_p75_psnr, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--min-p90-psnr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_p90_psnr, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-mae" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_mae, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-channel-mae" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_channel_mae, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-channel-mae-spread" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_channel_mae_spread, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-mean-rmse" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_mean_rmse, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p25-mae" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p25_mae, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p50-mae" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p50_mae, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p75-mae" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p75_mae, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p90-mae" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p90_mae, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p95-mae" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p95_mae, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p99-mae" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p99_mae, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-diff-frames" && i + 1 < argc) { uint32_t dv = 0; if (!parse_u32(argv[++i], dv) || dv > 216000u) return bad_number(arg); max_diff_frames = static_cast<int64_t>(dv); }
        else if (arg == "--min-exact-frames" && i + 1 < argc) { uint32_t ev = 0; if (!parse_u32(argv[++i], ev) || ev > 216000u) return bad_number(arg); min_exact_frames = static_cast<int64_t>(ev); }
        else if (arg == "--min-nonblack-frames" && i + 1 < argc) { uint32_t nv = 0; if (!parse_u32(argv[++i], nv) || nv > 216000u) return bad_number(arg); min_nonblack_frames = static_cast<int64_t>(nv); }
        else if (arg == "--max-black-frame-delta" && i + 1 < argc) { uint32_t bv = 0; if (!parse_u32(argv[++i], bv) || bv > 216000u) return bad_number(arg); max_black_frame_delta = static_cast<int64_t>(bv); }
        else if (arg == "--max-channel-err" && i + 1 < argc) { uint32_t cv = 0; if (!parse_u32(argv[++i], cv) || cv > 255u) return bad_number(arg); max_channel_err_limit = static_cast<int64_t>(cv); }
        else if (arg == "--min-peak-levels" && i + 1 < argc) { uint32_t pv = 0; if (!parse_u32(argv[++i], pv) || pv > 256u) return bad_number(arg); min_peak_levels = static_cast<int64_t>(pv); }
        else if (arg == "--min-worst-psnr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_worst_psnr, 0.0, 99.0)) return bad_number(arg); }
        else if (arg == "--max-worst-mae" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_worst_mae, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-worst-bbox-frac" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_worst_bbox_frac, 0.0, 1.0)) return bad_number(arg); }
        else if (arg == "--min-exact-frac" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_exact_frac, 0.0, 1.0)) return bad_number(arg); }
        else if (arg == "--min-exact-frame-frac" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_exact_frame_frac, 0.0, 1.0)) return bad_number(arg); }
        else if (arg == "--min-q3-frac" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_q3_frac, 0.0, 1.0)) return bad_number(arg); }
        else if (arg == "--min-worst-q3-frac" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_worst_q3_frac, 0.0, 1.0)) return bad_number(arg); }
        else if (arg == "--max-channel-bias" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_channel_bias, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-luma-diff" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_luma_diff, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p50-luma-diff" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p50_luma_diff, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-p95-luma-diff" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_p95_luma_diff, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-frame-luma-diff" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_frame_luma_diff, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-luma-std-diff" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_luma_std_diff, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--max-luma-step-delta" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_luma_step_delta, 0.0, 255.0)) return bad_number(arg); }
        else if (arg == "--min-luma-corr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_luma_corr, -1.0, 1.0)) return bad_number(arg); }
        else if (arg == "--max-video-lag" && i + 1 < argc) { uint32_t lv = 0; if (!parse_u32(argv[++i], lv) || lv > 5) return bad_number(arg); max_video_lag = static_cast<int>(lv); }
        else if (arg == "--min-audio-corr" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_audio_corr, -1.0, 1.0)) return bad_number(arg); }
        else if (arg == "--min-rms-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_rms_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-rms-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rms_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--min-rms-p10-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_rms_p10_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-rms-p10-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rms_p10_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--min-rms-p25-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_rms_p25_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-rms-p25-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rms_p25_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--min-rms-p50-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_rms_p50_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-rms-p50-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rms_p50_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--min-rms-p95-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_rms_p95_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-rms-p95-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rms_p95_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--min-rms-max-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_rms_max_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-rms-max-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_rms_max_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--min-peak-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_peak_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-peak-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_peak_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--min-active-rms-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_active_rms_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--max-active-rms-ratio" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_active_rms_ratio, 0.0, 10.0)) return bad_number(arg); }
        else if (arg == "--min-active-audio-frac" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], min_active_audio_frac, 0.0, 1.0)) return bad_number(arg); }
        else if (arg == "--max-audio-mean-rms-diff" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_audio_mean_rms_diff, 0.0, 32768.0)) return bad_number(arg); }
        else if (arg == "--max-audio-p50-rms-diff" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_audio_p50_rms_diff, 0.0, 32768.0)) return bad_number(arg); }
        else if (arg == "--max-audio-p95-rms-diff" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_audio_p95_rms_diff, 0.0, 32768.0)) return bad_number(arg); }
        else if (arg == "--max-audio-max-rms-diff" && i + 1 < argc) { if (!SnesComparator::parse_double_opt(argv[++i], max_audio_max_rms_diff, 0.0, 32768.0)) return bad_number(arg); }
        else if (arg == "--max-audio-lag" && i + 1 < argc) { uint32_t lv = 0; if (!parse_u32(argv[++i], lv) || lv > 5) return bad_number(arg); max_audio_lag = static_cast<int>(lv); }
        else if (arg == "--max-audio-clip" && i + 1 < argc) { uint32_t cv = 0; if (!parse_u32(argv[++i], cv) || cv > 100000000u) return bad_number(arg); max_audio_clip = static_cast<int64_t>(cv); }
        else if (arg == "--min-audio-peak" && i + 1 < argc) { uint32_t mpk = 0; if (!parse_u32(argv[++i], mpk) || mpk > 32767u) return bad_number(arg); min_audio_peak = static_cast<int64_t>(mpk); }
        else if (arg == "--max-audio-peak" && i + 1 < argc) { uint32_t pkv = 0; if (!parse_u32(argv[++i], pkv) || pkv > 32767u) return bad_number(arg); max_audio_peak = static_cast<int64_t>(pkv); }
        else if (arg == "--max-audio-silent-frames" && i + 1 < argc) { uint32_t sv = 0; if (!parse_u32(argv[++i], sv) || sv > 216000u) return bad_number(arg); max_audio_silent_frames = static_cast<int64_t>(sv); }
        else if (arg == "--max-audio-silence-delta" && i + 1 < argc) { uint32_t sdv = 0; if (!parse_u32(argv[++i], sdv) || sdv > 216000u) return bad_number(arg); max_audio_silence_delta = static_cast<int64_t>(sdv); }
        else if (arg == "--report" && i + 1 < argc) report_path = argv[++i];
        else if (arg == "--snes-summary-md" && i + 1 < argc && summary_md_path.empty()) summary_md_path = argv[++i];
        else {
            JsonValue out;
            out["status"] = "error";
            out["error"] = "unknown or incomplete option in --compare-snes: " + arg;
            std::cout << json_canonical(out) << "\n";
            return 2;
        }
    }
    if (dump_dir.empty() || port_frames.empty() || port_w > 8192 || port_h > 8192 || range_specs.size() > 128 ||
        (diff_scale > 0 && diff_dir.empty()) ||
        ((max_psnr_drop >= 0.0 || max_channel_psnr_drop >= 0.0 || max_channel_psnr_spread_increase >= 0.0 || max_channel_mae_spread_increase >= 0.0 || max_p01_psnr_drop >= 0.0 || max_p05_psnr_drop >= 0.0 || max_p10_psnr_drop >= 0.0 || max_p25_psnr_drop >= 0.0 || max_p50_psnr_drop >= 0.0 || max_p75_psnr_drop >= 0.0 || max_p90_psnr_drop >= 0.0 || max_worst_psnr_drop >= 0.0 || max_mae_increase >= 0.0 || max_p25_mae_increase >= 0.0 || max_p75_mae_increase >= 0.0 || max_p90_mae_increase >= 0.0 || max_p95_mae_increase >= 0.0 || max_p50_luma_diff_increase >= 0.0 || max_p95_luma_diff_increase >= 0.0 || max_rmse_increase >= 0.0 || max_exact_frac_drop >= 0.0 || max_q3_frac_drop >= 0.0 || max_luma_corr_drop >= 0.0 || max_audio_corr_drop >= 0.0 || max_rms_ratio_drift >= 0.0 || max_rms_p50_ratio_drift >= 0.0 || max_rms_p95_ratio_drift >= 0.0 || max_rms_max_ratio_drift >= 0.0 || max_active_rms_ratio_drift >= 0.0 || max_peak_ratio_drift >= 0.0 || max_audio_mean_rms_diff_increase >= 0.0 || max_audio_p50_rms_diff_increase >= 0.0 || max_audio_p95_rms_diff_increase >= 0.0) && baseline_path.empty()) ||
        (min_audio_peak >= 0 && max_audio_peak >= 0 && min_audio_peak > max_audio_peak) ||
        (min_rms_ratio >= 0.0 && max_rms_ratio >= 0.0 && min_rms_ratio > max_rms_ratio) ||
        (min_rms_p10_ratio >= 0.0 && max_rms_p10_ratio >= 0.0 && min_rms_p10_ratio > max_rms_p10_ratio) ||
        (min_rms_p25_ratio >= 0.0 && max_rms_p25_ratio >= 0.0 && min_rms_p25_ratio > max_rms_p25_ratio) ||
        (min_rms_p50_ratio >= 0.0 && max_rms_p50_ratio >= 0.0 && min_rms_p50_ratio > max_rms_p50_ratio) ||
        (min_rms_p95_ratio >= 0.0 && max_rms_p95_ratio >= 0.0 && min_rms_p95_ratio > max_rms_p95_ratio) ||
        (min_rms_max_ratio >= 0.0 && max_rms_max_ratio >= 0.0 && min_rms_max_ratio > max_rms_max_ratio) ||
        (min_peak_ratio >= 0.0 && max_peak_ratio >= 0.0 && min_peak_ratio > max_peak_ratio) ||
        (min_active_rms_ratio >= 0.0 && max_active_rms_ratio >= 0.0 && min_active_rms_ratio > max_active_rms_ratio)) {
        JsonValue out;
        out["status"] = "error";
        out["error"] = "usage: --compare-snes DUMP_DIR --port-frames PORT.rgb [--port-width W --port-height H] [--snes-range ...] [--snes-baseline FILE [--max-psnr-drop DB]] [--port-wav MIX.wav] [--report REPORT.json] [--snes-summary-md FILE.md]";
        std::cout << json_canonical(out) << "\n";
        return 2;
    }
    if (!summary_md_path.empty()) {
        std::error_code sm_ec;
        if (std::filesystem::exists(board_path_utf8(summary_md_path), sm_ec)) {
            JsonValue out; out["status"] = "error";
            out["error"] = "refusing to overwrite existing output: " + summary_md_path;
            std::cout << json_canonical(out) << "\n"; return 2;
        }
    }

    SnesComparator comp;
    comp.default_dump_dir = board_path_utf8(dump_dir);
    if (!diff_dir.empty()) comp.diff_dir = board_path_utf8(diff_dir);
    if (!csv_path.empty()) comp.csv_path = board_path_utf8(csv_path);
    if (!audio_csv_path.empty()) comp.audio_csv_path = board_path_utf8(audio_csv_path);
    comp.compare_audio = check_audio;
    comp.audio_first = audio_first;
    comp.audio_count = audio_count;
    comp.stride = stride;
    comp.top_diffs = top_diffs;
    comp.diff_scale = diff_scale ? diff_scale : 4;
    comp.min_psnr = min_psnr;
    comp.min_channel_psnr = min_channel_psnr;
    comp.max_channel_psnr_spread = max_channel_psnr_spread;
    comp.min_p01_psnr = min_p01_psnr;
    comp.min_p05_psnr = min_p05_psnr;
    comp.min_p10_psnr = min_p10_psnr;
    comp.min_p25_psnr = min_p25_psnr;
    comp.min_p50_psnr = min_p50_psnr;
    comp.min_p75_psnr = min_p75_psnr;
    comp.min_p90_psnr = min_p90_psnr;
    comp.max_mae = max_mae;
    comp.max_channel_mae = max_channel_mae;
    comp.max_channel_mae_spread = max_channel_mae_spread;
    comp.max_mean_rmse = max_mean_rmse;
    comp.max_p25_mae = max_p25_mae;
    comp.max_p50_mae = max_p50_mae;
    comp.max_p75_mae = max_p75_mae;
    comp.max_p90_mae = max_p90_mae;
    comp.max_p95_mae = max_p95_mae;
    comp.max_p99_mae = max_p99_mae;
    comp.min_worst_psnr = min_worst_psnr;
    comp.max_worst_mae = max_worst_mae;
    comp.max_worst_bbox_frac = max_worst_bbox_frac;
    comp.min_exact_frac = min_exact_frac;
    comp.min_exact_frame_frac = min_exact_frame_frac;
    comp.min_q3_frac = min_q3_frac;
    comp.min_worst_q3_frac = min_worst_q3_frac;
    comp.max_channel_bias = max_channel_bias;
    comp.max_luma_diff = max_luma_diff;
    comp.max_p50_luma_diff = max_p50_luma_diff;
    comp.max_p95_luma_diff = max_p95_luma_diff;
    comp.max_frame_luma_diff = max_frame_luma_diff;
    comp.max_luma_std_diff = max_luma_std_diff;
    comp.max_luma_step_delta = max_luma_step_delta;
    comp.min_luma_corr = min_luma_corr;
    comp.max_video_lag = max_video_lag;
    comp.min_audio_corr = min_audio_corr;
    comp.min_rms_ratio = min_rms_ratio;
    comp.max_rms_ratio = max_rms_ratio;
    comp.min_rms_p10_ratio = min_rms_p10_ratio;
    comp.max_rms_p10_ratio = max_rms_p10_ratio;
    comp.min_rms_p25_ratio = min_rms_p25_ratio;
    comp.max_rms_p25_ratio = max_rms_p25_ratio;
    comp.min_rms_p50_ratio = min_rms_p50_ratio;
    comp.max_rms_p50_ratio = max_rms_p50_ratio;
    comp.min_rms_p95_ratio = min_rms_p95_ratio;
    comp.max_rms_p95_ratio = max_rms_p95_ratio;
    comp.min_rms_max_ratio = min_rms_max_ratio;
    comp.max_rms_max_ratio = max_rms_max_ratio;
    comp.min_peak_ratio = min_peak_ratio;
    comp.max_peak_ratio = max_peak_ratio;
    comp.min_active_rms_ratio = min_active_rms_ratio;
    comp.max_active_rms_ratio = max_active_rms_ratio;
    comp.min_active_audio_frac = min_active_audio_frac;
    comp.max_audio_mean_rms_diff = max_audio_mean_rms_diff;
    comp.max_audio_p50_rms_diff = max_audio_p50_rms_diff;
    comp.max_audio_p95_rms_diff = max_audio_p95_rms_diff;
    comp.max_audio_max_rms_diff = max_audio_max_rms_diff;
    comp.max_psnr_drop = max_psnr_drop;
    comp.max_channel_psnr_drop = max_channel_psnr_drop;
    comp.max_channel_psnr_spread_increase = max_channel_psnr_spread_increase;
    comp.max_channel_mae_spread_increase = max_channel_mae_spread_increase;
    comp.max_p01_psnr_drop = max_p01_psnr_drop;
    comp.max_p05_psnr_drop = max_p05_psnr_drop;
    comp.max_p10_psnr_drop = max_p10_psnr_drop;
    comp.max_p25_psnr_drop = max_p25_psnr_drop;
    comp.max_p50_psnr_drop = max_p50_psnr_drop;
    comp.max_p75_psnr_drop = max_p75_psnr_drop;
    comp.max_p90_psnr_drop = max_p90_psnr_drop;
    comp.max_worst_psnr_drop = max_worst_psnr_drop;
    comp.max_mae_increase = max_mae_increase;
    comp.max_p25_mae_increase = max_p25_mae_increase;
    comp.max_p75_mae_increase = max_p75_mae_increase;
    comp.max_p90_mae_increase = max_p90_mae_increase;
    comp.max_p95_mae_increase = max_p95_mae_increase;
    comp.max_p50_luma_diff_increase = max_p50_luma_diff_increase;
    comp.max_p95_luma_diff_increase = max_p95_luma_diff_increase;
    comp.max_rmse_increase = max_rmse_increase;
    comp.max_exact_frac_drop = max_exact_frac_drop;
    comp.max_q3_frac_drop = max_q3_frac_drop;
    comp.max_luma_corr_drop = max_luma_corr_drop;
    comp.max_audio_corr_drop = max_audio_corr_drop;
    comp.max_rms_ratio_drift = max_rms_ratio_drift;
    comp.max_rms_p50_ratio_drift = max_rms_p50_ratio_drift;
    comp.max_rms_p95_ratio_drift = max_rms_p95_ratio_drift;
    comp.max_rms_max_ratio_drift = max_rms_max_ratio_drift;
    comp.max_active_rms_ratio_drift = max_active_rms_ratio_drift;
    comp.max_peak_ratio_drift = max_peak_ratio_drift;
    comp.max_audio_mean_rms_diff_increase = max_audio_mean_rms_diff_increase;
    comp.max_audio_p50_rms_diff_increase = max_audio_p50_rms_diff_increase;
    comp.max_audio_p95_rms_diff_increase = max_audio_p95_rms_diff_increase;
    comp.max_audio_lag = max_audio_lag;
    comp.max_audio_clip = max_audio_clip;
    comp.min_audio_peak = min_audio_peak;
    comp.max_audio_peak = max_audio_peak;
    comp.max_audio_silent_frames = max_audio_silent_frames;
    comp.max_audio_silence_delta = max_audio_silence_delta;
    comp.max_diff_frames = max_diff_frames;
    comp.min_exact_frames = min_exact_frames;
    comp.min_nonblack_frames = min_nonblack_frames;
    comp.max_black_frame_delta = max_black_frame_delta;
    comp.max_channel_err_limit = max_channel_err_limit;
    comp.min_peak_levels = min_peak_levels;
    std::string err;
    if (!roi_spec.empty()) {
        if (!SnesComparator::parse_roi_spec(roi_spec, comp.roi_x, comp.roi_y, comp.roi_w, comp.roi_h, err)) {
            JsonValue out; out["status"] = "error"; out["error"] = err;
            std::cout << json_canonical(out) << "\n"; return 2;
        }
        comp.has_roi = true;
    }
    if (!baseline_path.empty()) {
        comp.baseline_path = board_path_utf8(baseline_path);
        if (!SnesComparator::load_baseline_file(comp.baseline_path, comp.baseline_doc, err)) {
            JsonValue out; out["status"] = "error"; out["error"] = err;
            std::cout << json_canonical(out) << "\n"; return 2;
        }
    }
    if (!scenes_path.empty()) {
        if (!SnesComparator::load_scenes_file(board_path_utf8(scenes_path), comp.default_dump_dir, comp.ranges, err)) {
            JsonValue out; out["status"] = "error"; out["error"] = err;
            std::cout << json_canonical(out) << "\n"; return 2;
        }
    }
    for (const auto &rs : range_specs) {
        SnesCompareRange r;
        if (!SnesComparator::parse_range_spec(rs, comp.default_dump_dir, r, err)) {
            JsonValue out; out["status"] = "error"; out["error"] = err;
            std::cout << json_canonical(out) << "\n"; return 2;
        }
        comp.ranges.push_back(std::move(r));
    }
    if (comp.ranges.size() > 128) {
        JsonValue out; out["status"] = "error"; out["error"] = "maximum 128 SNES ranges";
        std::cout << json_canonical(out) << "\n"; return 2;
    }

    namespace fs = std::filesystem;
    const fs::path ppath = board_path_utf8(port_frames);
    std::error_code ec;
    const size_t pframe_bytes = size_t(port_w) * size_t(port_h) * 3;
    const uint64_t pbytes = fs::file_size(ppath, ec);
    if (ec || !pbytes || (pbytes % pframe_bytes) != 0 || pbytes / pframe_bytes > UINT32_MAX) {
        JsonValue out; out["status"] = "error";
        out["error"] = "port frames.rgb missing or size not a multiple of frame bytes";
        std::cout << json_canonical(out) << "\n"; return 2;
    }
    const uint32_t port_frame_count = static_cast<uint32_t>(pbytes / pframe_bytes);
    if (!comp.open(port_frame_count, err)) {
        JsonValue out; out["status"] = "error"; out["error"] = err;
        std::cout << json_canonical(out) << "\n"; return 2;
    }
    if (comp.max_requested_port_frame() > port_frame_count) {
        JsonValue out; out["status"] = "error";
        out["error"] = "requested port frame range exceeds port frames.rgb count";
        std::cout << json_canonical(out) << "\n"; return 2;
    }
    std::ifstream pin(ppath, std::ios::binary);
    std::vector<uint8_t> pbuf(pframe_bytes);
    const uint32_t limit = comp.max_requested_port_frame();
    for (uint32_t idx = 0; idx < limit; idx += stride) {
        bool needed = false;
        for (const auto &r : comp.ranges) {
            if (idx >= r.port_first && idx < r.port_first + r.count) { needed = true; break; }
        }
        if (!needed) continue;
        pin.seekg(static_cast<std::streamoff>(uint64_t(idx) * pframe_bytes), std::ios::beg);
        if (!pin.read(reinterpret_cast<char *>(pbuf.data()), static_cast<std::streamsize>(pframe_bytes))) {
            JsonValue out; out["status"] = "error"; out["error"] = "truncated read on port frames";
            std::cout << json_canonical(out) << "\n"; return 2;
        }
        if (!comp.observe_frame(idx, pbuf.data(), port_w, port_h, err)) {
            JsonValue out; out["status"] = "error"; out["error"] = err;
            std::cout << json_canonical(out) << "\n"; return 2;
        }
    }
    if (!comp.write_worst_diffs(err)) {
        JsonValue out; out["status"] = "output_error"; out["error"] = err;
        std::cout << json_canonical(out) << "\n"; return 2;
    }
    std::string aerr;
    const fs::path pwpath = board_path_utf8(port_wav);
    auto report = comp.build_report(nullptr, port_wav.empty() ? nullptr : &pwpath, &aerr);
    if (!aerr.empty()) {
        JsonValue out; out["status"] = "error"; out["error"] = aerr;
        std::cout << json_canonical(out) << "\n"; return 2;
    }
    const std::string body = json_canonical(report) + "\n";
    if (!report_path.empty() && !write_text_file(report_path, body, false, err)) {
        JsonValue out; out["status"] = "output_error"; out["error"] = err;
        std::cout << json_canonical(out) << "\n"; return 2;
    }
    if (!summary_md_path.empty() && !write_text_file(summary_md_path, SnesComparator::format_summary_md(report), false, err)) {
        JsonValue out; out["status"] = "output_error"; out["error"] = err;
        std::cout << json_canonical(out) << "\n"; return 2;
    }
    std::cout << body;
    return report.at("status").as_string() == "ok" ? 0 : 1;
}

} // namespace boothush::board
