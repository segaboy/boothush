#pragma once

// Included after the isolated Windows SDK includes in board_play_window.h, or
// after platform/linux/shim/panel_gdi.h, which has the same calls without GDI.
// The same DIB renderer feeds play, stopped snapshots and replay sidecars.
#include "board_activity.h"
#include "board_model.h"
#include <array>
#include <chrono>
#include <numeric>
#include <tuple>

namespace boothush::board {

class BoardCanvas {
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ original_ = nullptr;
    void *bits_ = nullptr;
    BITMAPINFO info_{};

    void release() {
        if (original_) SelectObject(dc, original_);
        if (bitmap_) DeleteObject(bitmap_);
        original_ = bitmap_ = nullptr;
        bits_ = nullptr;
    }

public:
    HDC dc = nullptr;
    BoardCanvas() = default;
    BoardCanvas(const BoardCanvas &) = delete;
    BoardCanvas &operator=(const BoardCanvas &) = delete;
    ~BoardCanvas() {
        release();
        if (dc) DeleteDC(dc);
    }

    bool resize(int width, int height) {
        auto &h = info_.bmiHeader;
        if (!dc) dc = CreateCompatibleDC(nullptr);
        if (!dc || width <= 0 || height <= 0) return false;
        if (bits_ && width == h.biWidth && height == -h.biHeight) return true;
        release();
        h.biSize = sizeof(h);
        h.biWidth = width;
        h.biHeight = -height;
        h.biPlanes = 1;
        h.biBitCount = 32;
        h.biCompression = BI_RGB;
        bitmap_ = CreateDIBSection(dc, &info_, DIB_RGB_COLORS, &bits_, nullptr, 0);
        if (!bitmap_) return false;
        original_ = SelectObject(dc, bitmap_);
        if (!original_) { release(); return false; }
        return true;
    }

    bool save(const std::string &path, std::string &err) const {
        const auto &h = info_.bmiHeader;
        BITMAPFILEHEADER file{};
        file.bfType = 0x4d42;
        file.bfOffBits = sizeof(file) + sizeof(h);
        const DWORD bytes = DWORD(h.biWidth * -h.biHeight * 4);
        file.bfSize = file.bfOffBits + bytes;
        HANDLE out = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE) {
            err = "cannot create new dashboard image: " + path;
            return false;
        }
        auto write = [out](const void *data, DWORD count) {
            DWORD actual = 0;
            return WriteFile(out, data, count, &actual, nullptr) && actual == count;
        };
        bool ok = GdiFlush() && write(&file, sizeof(file)) && write(&h, sizeof(h)) && write(bits_, bytes);
        if (!CloseHandle(out) || !ok) {
            err = "cannot write dashboard image: " + path;
            return false;
        }
        return true;
    }
};

// Each row tracks published counter deltas, including a fixed history of
// eight 125 ms guest-time buckets. No wall-clock sampling or guest reads.
struct BoardPulse {
    uint64_t total = 0, bucket = 0, last_ns = 0;
    std::array<uint64_t, 8> bars{};

    void sample(uint64_t time_ns, uint64_t value) {
        const uint64_t now = time_ns / 125000000;
        if (now < bucket || value < total) *this = {};
        const size_t elapsed = static_cast<size_t>(std::min<uint64_t>(now - bucket, bars.size()));
        if (elapsed) {
            for (size_t i = elapsed; i < bars.size(); ++i) bars[i - elapsed] = bars[i];
            std::fill(bars.end() - elapsed, bars.end(), 0);
            bucket = now;
        }
        if (value > total) {
            bars.back() += value - total;
            last_ns = time_ns;
            total = value;
        }
    }

    uint64_t recent() const {
        return std::accumulate(bars.begin(), bars.end(), uint64_t{});
    }
    int glow(uint64_t time_ns) const {
        if (!total || time_ns < last_ns || time_ns - last_ns >= 550000000) return 0;
        return std::min(255, int((550000000 - (time_ns - last_ns)) / 1600000));
    }
};

// A publication supplies all completed dispatches since the last sample.
// Group their cycle totals, not averages of frame percentages, in 50 ms
// guest-time buckets. Gaps in publication leave empty buckets.
struct BoardCycleHistory {
    struct Sample {
        uint64_t idle = 0, other = 0;
        uint64_t total() const { return idle + other; }
        double share() const { return total() ? double(other) / total() : 0; }
    };
    Sample previous{}, latest{};
    std::array<Sample, 60> bars{};
    uint64_t bucket = 0;

    void sample(uint64_t ns, const IdleProfile &p) {
        const auto now = ns / 50000000;
        if (now < bucket || p.idle < previous.idle || p.other < previous.other) *this = {};
        const auto delta = std::min<uint64_t>(now - bucket, bars.size());
        if (delta) {
            for (size_t i = delta; i < bars.size(); ++i) bars[i - delta] = bars[i];
            std::fill(bars.end() - delta, bars.end(), Sample{});
            bucket = now;
        }
        latest = {p.idle - previous.idle, p.other - previous.other};
        previous = {p.idle, p.other};
        bars.back().idle += latest.idle;
        bars.back().other += latest.other;
    }
};

class BoardDashboard {
    ActivityFrame frame_;
    JsonValue labels_;
    std::map<std::string, BoardPulse> events_, reads_, writes_;
    std::map<std::string, BoardPulse> stores_, replies_, traffic_;
    std::map<std::string, BoardCycleHistory> cycle_history_;
    std::vector<size_t> cpu_order_, bank_order_;
    uint64_t ranked_ns_ = 0;
    int active_ = 0, pinned_ = 0;
    int priority(const std::string &id) const {
        const auto &v = labels_.at(id).at("priority");
        if (v.is_int()) return int(v.as_int());
        return id == "ps1.vram_1m" || id == "dreamcast.vram_8m" ? 1 : 0;
    }
    const BoardPulse &recent_event(const CpuActivity &c) const {
        const auto &result = events_.at(c.id);
        if (c.probed && (result.recent() || !c.job.monitored)) return result;
        if (c.job.monitored) return replies_.at(c.id);
        return stores_.at(c.id);
    }
    void rank_summary();
    static constexpr int summary_rows = 30;
    int cpu_slots() const {
        const int n = std::max(1, int(frame_.cpus.size() + frame_.banks.size()));
        return std::clamp((summary_rows * int(frame_.cpus.size()) + n/2) / n, 1, summary_rows-1);
    }
    int hidden_active(int first) const {
        int count = active_;
        const int stop = std::min(first+cpu_slots(), int(cpu_order_.size()));
        for (int i = first; i < stop; ++i)
            count -= recent_event(frame_.cpus[cpu_order_[i]]).recent() > 0;
        return count;
    }
    int page_ = 0, pages_ = 1;
    int width_ = 640;
    bool detailed_ = false, live_ = false;
    using Clock = std::chrono::steady_clock;
    Clock::time_point start_{};
    uint64_t painted_ = 0, last_painted_ = 0;
    uint64_t first_time_ = 0, first_frame_ = 0;
    uint32_t first_step_ = 0;
    double elapsed_s_ = 0;
    bool profiling_ = false, borderless_ = false;
    uint64_t draws_ = 0, draw_ns_ = 0;
    void draw_wide();
    HDC dc_ = nullptr;

    static constexpr COLORREF ink = RGB(9, 16, 27), alt = RGB(13, 23, 37);
    static constexpr COLORREF border = RGB(37, 57, 76), strip = RGB(21, 36, 54);
    static constexpr COLORREF white = RGB(235, 243, 255), faint = RGB(159, 181, 203);
    static constexpr COLORREF cyan = RGB(67, 234, 233), green = RGB(158, 240, 131);
    static constexpr COLORREF gold = RGB(255, 187, 95);
    enum Font { Title, Section, Label, Body, Number, Narrow, Count };
    HFONT fonts_[Count]{};
    int font_width_ = 0, font_row_ = 0;

    void release_fonts() {
        for (auto &f : fonts_) {
            if (f) DeleteObject(f);
            f = nullptr;
        }
    }

    // Font heights depend only on panel width and row height in pixels.
    // draw() restores the DC before the next layout can retire its fonts.
    void prepare_fonts(int row) {
        if (width_ == font_width_ && row == font_row_) return;
        release_fonts();
        auto font = [&](int size, int weight, const wchar_t *face = L"Segoe UI") {
            return CreateFontW(-std::max(1,px(size)),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,face);
        };
        fonts_[Title] = font(22, FW_BOLD);
        fonts_[Section] = font(17, FW_BOLD);
        fonts_[Label] = font(detailed_ ? 15 : 13, FW_BOLD);
        fonts_[Body] = font(std::min(row-3, detailed_ ? 18 : 16), FW_SEMIBOLD);
        fonts_[Narrow] = font(detailed_ ? 16 : 14, FW_SEMIBOLD);
        fonts_[Number] = font(std::min(row-2, detailed_ ? 18 : 17), FW_NORMAL, L"Consolas");
        font_width_ = width_;
        font_row_ = row;
        for (auto f : fonts_) if (!f) font_width_ = 0; // Retry transient allocation failures.
    }

    static COLORREF mix(COLORREF a, COLORREF b, int val) {
        auto channel = [val](int x, int y) { return (x * (255-val) + y * val) / 255; };
        return RGB(channel(GetRValue(a), GetRValue(b)), channel(GetGValue(a), GetGValue(b)),
                   channel(GetBValue(a), GetBValue(b)));
    }
    int px(int n) const { return MulDiv(n, width_, detailed_ ? 480 : 640); }
    void box(int x, int y, int w, int h, COLORREF color) const {
        RECT r{px(x), px(y), px(x+w), px(y+h)};
        SetDCBrushColor(dc_, color);
        FillRect(dc_, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    void text(Font font, int start, int end, int y, int h,
              const std::string &s, COLORREF color, UINT align = DT_LEFT) const {
        if (s.empty()) return;
        wchar_t buf[256];
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(std::min<size_t>(s.size(), 255)), buf, 256);
        RECT r{px(start), px(y), px(end), px(y+h)};
        SelectObject(dc_, fonts_[font]);
        if (font == Body) {
            SIZE extent{};
            if (GetTextExtentPoint32W(dc_, buf, n, &extent) && extent.cx > r.right-r.left)
                SelectObject(dc_, fonts_[Narrow]);
        }
        SetTextColor(dc_, color);
        DrawTextW(dc_, buf, n, &r, align | DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }
    void lamp(int x, int y, COLORREF color, int strength) const {
        box(x-6, y-6, 12, 12, mix(ink, color, strength / 5));
        box(x-4, y-4, 8, 8, mix(border, color, strength));
        if (strength) box(x-2, y-2, 4, 4, mix(border, mix(color, white, 100), strength));
    }
    static std::string fixed(double n, int precision) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%.*f", precision, n);
        return buf;
    }
    static std::string size_label(uint64_t n) {
        if (n < 1024) return std::to_string(n);
        double value = double(n);
        int scale = 0;
        while (value >= 1024 && scale < 4) { value /= 1024; ++scale; }
        return fixed(value, value == std::floor(value) || value >= 1000 ? 0 : 1) + " KMGT"[scale];
    }
    static std::string count_label(uint64_t n) {
        if (n < 1000000) return std::to_string(n);
        if (n < 1000000000) return fixed(double(n) / 1e6, 1) + "M";
        return fixed(double(n) / 1e9, 1) + "G";
    }

    // Use the board's system prefix for a stable shared color across
    // processors and banks. A presentation file never controls counters.
    void identity(const std::string &id, int y, int h) const {
        const auto &label = labels_.at(id);
        auto pos = id.find('.');
        std::string system = id.substr(0, pos);
        unsigned key = 0;
        for (unsigned char c : system) key = key * 31 + c;
        constexpr COLORREF family[] = {
            RGB(139, 202, 255), RGB(255, 160, 152), RGB(188, 166, 255), RGB(148, 226, 193),
            RGB(255, 204, 128), RGB(169, 184, 255), RGB(121, 223, 240), RGB(232, 167, 222)
        };
        COLORREF color = family[key % 8];
        auto name = pos == std::string::npos ? id : id.substr(pos + 1);
        if (name.starts_with("cpu_")) name.erase(0, 4);
        if (name.starts_with("addon_")) name.erase(0, 6);
        if (label.has("system")) system = label.at("system").as_string();
        if (label.has("name")) name = label.at("name").as_string();
        box(12, y+2, 3, h-4, mix(ink, color, 188));
        text(Body, 23, 134, y, h, system, color);
        text(Body, 138, 240, y, h, name, white);
    }

    void cpu(const CpuActivity &c, int y, int h) const {
        const auto &e = events_.at(c.id);
        const COLORREF color = c.probed ? gold : cyan;
        const int light = e.glow(frame_.time_ns);
        identity(c.id, y, h);
        text(Body, 244, 401, y, h, labels_.at(c.id).at("role").as_string(), faint);
        text(Number, 405, 464, y, h, c.hz ? fixed(double(c.hz) / 1000000, 2) : "-", white, DT_RIGHT);
        lamp(485, y + h/2, color, light);
        const uint64_t peak = *std::max_element(e.bars.begin(), e.bars.end());
        for (int i = 0; i < 8; ++i) {
            const auto n = e.bars[i];
            const int bar = n ? 3 + int((h - 10) * double(n) / double(peak)) : 2;
            box(500 + i*6, y + h - 4 - bar, 4, bar, n ? mix(border, color, 126 + i*17) : border);
        }
        text(Number, 551, 625, y, h, count_label(e.total), mix(faint, color, light), DT_RIGHT);
    }

    void bank(const BankActivity &b, int y, int h) const {
        const double used = b.capacity ? double(b.populated) / double(b.capacity) : 0;
        identity(b.id, y, h);
        text(Number, 240, 305, y, h, size_label(b.populated), white, DT_RIGHT);
        text(Number, 305, 323, y, h, "/", faint, DT_CENTER);
        text(Number, 323, 380, y, h, size_label(b.capacity), faint);
        // Split the track into quanta, preserving the fractional end.
        const int stop = int(std::round(std::clamp(used, 0., 1.) * 147));
        for (int i = 0; i < 15; ++i) {
            const int filled = std::clamp(stop - i*10, 0, 7);
            box(383 + i*10, y+h/2-4, 7, 8, border);
            if (filled) box(383 + i*10, y+h/2-4, filled, 8, mix(cyan, green, i * 17));
        }
        std::string pct = used > 0 && used < 0.001 ? "<0.1%" :
                          used < 1 && used >= 0.9995 ? ">99.9%" : fixed(used*100, 1)+"%";
        text(Number, 532, 589, y, h, pct, white, DT_RIGHT);
        lamp(604, y+h/2, cyan, reads_.at(b.id).glow(frame_.time_ns));
        lamp(623, y+h/2, gold, writes_.at(b.id).glow(frame_.time_ns));
    }

    void header(int y, bool memory, int count) const {
        COLORREF accent = memory ? green : cyan;
        box(0, y, 640, 28, strip);
        box(0, y, 640, 1, border);
        box(0, y, 4, 28, accent);
        text(Section, 14, 253, y, 28, std::string(memory ? "MEMORY  /  " : "PROCESSORS  /  ") +
             std::to_string(count), accent);
        if (memory) {
            text(Label, 210, 478, y, 28, "UNIQUE LOADED OR WRITTEN BYTES", faint, DT_RIGHT);
            lamp(496, y+14, cyan, 255);
            text(Label, 506, 554, y, 28, "READ", white);
            lamp(565, y+14, gold, 255);
            text(Label, 576, 633, y, 28, "WRITE", white);
        } else {
            lamp(368, y+14, cyan, 255);
            text(Label, 380, 470, y, 28, "WRITES", white);
            lamp(475, y+14, gold, 255);
            text(Label, 487, 633, y, 28, "STATE CHANGES", white);
        }
        y += 28;
        text(Label, 23, 134, y, 22, "SYSTEM", faint);
        text(Label, 138, 236, y, 22, memory ? "BANK" : "CHIP", faint);
        if (memory) {
            text(Label, 240, 381, y, 22, "USED / CAPACITY", faint, DT_CENTER);
            text(Label, 383, 582, y, 22, "POPULATED", faint);
            text(Label, 595, 613, y, 22, "R", cyan, DT_CENTER);
            text(Label, 614, 632, y, 22, "W", gold, DT_CENTER);
        } else {
            text(Label, 244, 400, y, 22, "ROLE", faint);
            text(Label, 405, 464, y, 22, "MHz", faint, DT_RIGHT);
            text(Label, 473, 552, y, 22, "HISTORY", faint, DT_CENTER);
            text(Label, 552, 625, y, 22, "TOTAL", faint, DT_RIGHT);
        }
        box(12, y+21, 616, 1, border);
    }

public:
    BoardDashboard() = default;
    BoardDashboard(const BoardDashboard &) = delete;
    BoardDashboard &operator=(const BoardDashboard &) = delete;
    ~BoardDashboard() { release_fonts(); }

    bool configure(const std::string &path, std::string &err) {
        if (path.empty()) return true;
        std::string data;
        if (!read_text_file(path, data, err) || !parse_json(data, labels_, err)) return false;
        if (!labels_.is_object()) { err = "expected dashboard label object"; return false; }
        for (const auto &[key, value] : labels_.as_object()) {
            if (!value.is_object()) { err = "expected label object for " + key; return false; }
            const auto &priority = value.at("priority");
            if (value.has("priority") && (!priority.is_int() || priority.as_u64(10) > 9)) {
                err = "expected integer priority from 0 through 9 for " + key;
                return false;
            }
            for (const auto *field : {"system", "name", "role", "title", "depends"}) {
                const auto &str = value.at(field);
                if (value.has(field) && (!str.is_string() || str.as_string().size() > 160)) {
                    err = "invalid dashboard " + std::string(field) + " for " + key;
                    return false;
                }
            }
        }
        const auto &panel = labels_.at("$panel");
        detailed_ = panel.at("details").as_bool();
        for (const auto *option : {"profile", "borderless"}) {
            if (panel.has(option) && !panel.at(option).is_bool()) {
                err = "invalid boolean panel flag " + std::string(option);
                return false;
            }
        }
        profiling_ = detailed_ && panel.at("profile").as_bool();
        borderless_ = detailed_ && panel.at("borderless").as_bool();
        if (detailed_) page_ = int(panel.at("page").as_u64() % 512);
        return true;
    }

    bool detailed() const { return detailed_; }
    bool borderless() const { return borderless_; }
    bool profiling() const { return profiling_; }
    void add_profile(JsonValue &doc) const {
        if (detailed_) {
            auto &summary = doc["panel_sample"];
            summary["publication_ns"] = frame_.time_ns;
            summary["ranked_ns"] = ranked_ns_;
            summary["active_cpus"] = active_;
            summary["pinned_cpus"] = pinned_;
            summary["first_page_cpu_rows"] = std::min(cpu_slots(), int(cpu_order_.size()));
            summary["first_page_active_hidden"] = hidden_active(0);
            JsonValue::Array cpus, banks;
            for (size_t i : cpu_order_) cpus.emplace_back(frame_.cpus[i].id);
            for (size_t i : bank_order_) banks.emplace_back(frame_.banks[i].id);
            summary["cpu_order"] = std::move(cpus);
            summary["bank_order"] = std::move(banks);
        }
        if (!profiling_) return;
        auto &host = doc["host_profile"];
        host["draws"] = draws_;
        host["panel_ns"] = draw_ns_;
        host["unique_painted"] = painted_;
    }
    void live() { live_ = true; }
    std::wstring title() const {
        const auto &s = labels_.at("$panel").at("title").as_string();
        if (s.empty()) return L"BootHush  |  Click to focus";
        wchar_t buf[256];
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), buf, 256);
        return std::wstring(buf, n);
    }
    void painted() {
        if (frame_.publications > last_painted_) {
            last_painted_ = frame_.publications;
            ++painted_;
        }
    }

    void update(const ActivityFrame &frame) {
        frame_ = frame;
        if (detailed_ && frame.publications) {
            if (!first_frame_) {
                first_frame_ = frame.publications;
                first_time_ = frame.time_ns;
                first_step_ = frame.simulation;
                if (live_) start_ = Clock::now();
            }
            if (live_) elapsed_s_ = std::chrono::duration<double>(Clock::now() - start_).count();
        }
        for (const auto &c : frame_.cpus) {
            events_[c.id].sample(frame.time_ns, c.probed ? c.changes : c.writes);
            if (detailed_ && c.profile.end) cycle_history_[c.id].sample(frame.time_ns, c.profile);
        }
        for (const auto &b : frame_.banks) {
            reads_[b.id].sample(frame.time_ns, b.reads);
            writes_[b.id].sample(frame.time_ns, b.writes);
        }
        auto order = [](const auto &a, const auto &b) { return a.id < b.id; };
        std::sort(frame_.cpus.begin(), frame_.cpus.end(), order);
        std::sort(frame_.banks.begin(), frame_.banks.end(), order);
        if (detailed_) rank_summary();
    }
    void flip(int direction) { page_ = (page_ + direction + pages_) % pages_; }

    void draw(HDC dc, int left, int width, int height, int top = 0) {
        if (width < 1 || height < 1) return;
        dc_ = dc;
        int saved = SaveDC(dc);
        if (!saved) return;
        width_ = width;
        SetViewportOrgEx(dc, left, top, nullptr);
        IntersectClipRect(dc, 0, 0, width, height);
        SetBkMode(dc, TRANSPARENT);
        if (detailed_) {
            Clock::time_point before;
            if (profiling_) {
                GdiFlush(); // exclude previously queued guest scaling
                before = Clock::now();
            }
            draw_wide();
            if (profiling_) {
                GdiFlush();
                ++draws_;
                draw_ns_ += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-before).count();
            }
            RestoreDC(dc, saved);
            return;
        }
        const int h = MulDiv(height, 640, width);
        box(0, 0, 640, h+2, ink);
        const int nc = int(frame_.cpus.size()), nb = int(frame_.banks.size());
        const int rows = std::max(2, (h-188)/19);
        const int per_cpu = std::clamp(rows * nc / std::max(1, nc+nb), 1, rows-1);
        const int per_bank = rows - per_cpu;
        pages_ = std::max({1, (nc + per_cpu - 1)/per_cpu, (nb + per_bank - 1)/per_bank});
        page_ %= pages_;
        const int cpu_start = (page_ % std::max(1, (nc + per_cpu - 1)/per_cpu)) * per_cpu;
        const int bank_start = (page_ % std::max(1, (nb + per_bank - 1)/per_bank)) * per_bank;
        const int row = std::clamp((h-188) / std::max(1, std::min(nc,per_cpu)+std::min(nb,per_bank)), 19, 27);
        prepare_fonts(row);

        // Trace motif, title and the actual guest publication timestamp.
        box(0, 0, 640, 3, cyan);
        constexpr int motif[7] = {6,14,23,11,17,10,6};
        for (int i = 0; i < 7; ++i)
            box(15 + i*5, 26 - motif[i]/2, 3, motif[i], mix(cyan, green, i*40));
        text(Title, 62, 195, 0, 50, "BOOTHUSH", white);
        text(Body, 197, 395, 0, 50, "BOARD MONITOR", cyan);
        text(Label, 383, 506, 0, 50, "GUEST TIME", faint, DT_RIGHT);
        const auto ms = frame_.time_ns / 1000000;
        char clock[48];
        std::snprintf(clock, sizeof(clock), "%02u:%02u.%03u", unsigned(ms/60000),
                      unsigned(ms/1000%60), unsigned(ms%1000));
        text(Number, 510, 625, 0, 50, clock, white, DT_RIGHT);

        int y = 50;
        header(y, false, nc);
        y += 50;
        for (int i = cpu_start; i < std::min(nc,cpu_start+per_cpu); ++i, y += row) {
            if (!(i % 2)) box(0, y, 640, row, alt);
            cpu(frame_.cpus[i], y, row);
        }
        y += 4;
        header(y, true, nb);
        y += 50;
        for (int i = bank_start; i < std::min(nb,bank_start+per_bank); ++i, y += row) {
            if (!(i % 2)) box(0, y, 640, row, alt);
            bank(frame_.banks[i], y, row);
        }
        box(0, h-30, 640, 32, strip);
        text(Label, 15, 123, h-30, 30, "F2   PANEL", cyan);
        if (pages_ > 1)
            text(Label, 130, 327, h-30, 30, "PGUP/DN   " + std::to_string(page_+1) +
                 " / " + std::to_string(pages_), gold);
        else text(Label, 130, 344, h-30, 30, "HISTORY   8 x 125 MS", faint);
        text(Label, 340, 625, h-30, 30, "K = KiB     M = MiB     G = GiB", faint, DT_RIGHT);
        box(0, 0, 1, h+1, border);
        RestoreDC(dc, saved);
    }
};

#include "board_dashboard_wide.inl"

} // namespace boothush::board
