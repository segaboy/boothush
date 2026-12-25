// Supplemental presentation for the 4:9 panel. Coordinates are logical
// pixels on a 480x1080 grid. The game occupies the other 12:9 of the client.
// Keep the original ID order for every detail page. The overview uses small
// index lists ranked once per guest second, without polling the bus.
inline void BoardDashboard::rank_summary() {
    const auto &f = frame_;
    pinned_ = active_ = 0;
    for (const auto &c : f.cpus) {
        stores_[c.id].sample(f.time_ns, c.writes);
        replies_[c.id].sample(f.time_ns, c.job.changes);
        pinned_ += priority(c.id) > 0;
        active_ += recent_event(c).recent() > 0;
    }
    for (const auto &b : f.banks)
        traffic_[b.id].sample(f.time_ns, b.read_bytes + b.written_bytes);

    if (f.publications != 1 && cpu_order_.size() == f.cpus.size() && bank_order_.size() == f.banks.size() &&
        f.time_ns >= ranked_ns_ && f.time_ns - ranked_ns_ < 1000000000) return;
    ranked_ns_ = f.time_ns;
    auto rank = [&](const auto &rows, auto &order, auto score) {
        order.resize(rows.size());
        std::iota(order.begin(), order.end(), size_t{});
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            const auto pa = priority(rows[a].id), pb = priority(rows[b].id);
            if (pa != pb) return pa > pb;
            if (pa) return false; // Fixed pin order within one tier.
            return score(rows[a]) > score(rows[b]);
        });
    };
    rank(f.cpus, cpu_order_, [&](const auto &c) {
        return std::tuple(c.probed ? events_.at(c.id).recent() : 0,
                          replies_.at(c.id).recent(),
                          !c.probed && !c.job.monitored ? stores_.at(c.id).recent() : 0);
    });
    rank(f.banks, bank_order_, [&](const auto &b) {
        return std::pair(traffic_.at(b.id).recent(), reads_.at(b.id).recent() + writes_.at(b.id).recent());
    });
}

inline void BoardDashboard::draw_wide() {
    const auto &panel = labels_.at("$panel");
    const auto &f = frame_;
    const auto &gpu = f.gpu;
    const auto &names = panel.at("phase_names").as_array();
    const int nc = int(f.cpus.size()), nb = int(f.banks.size()), nr = int(f.roster.size());
    constexpr int per_page = 15, per_roster = 27;
    const int cpu_rows = cpu_slots(), mem_rows = summary_rows - cpu_rows;
    auto pages = [](int count, int rows) { return std::max(1, (count+rows-1)/rows); };
    const int cp = pages(nc, cpu_rows), mp = pages(nb, mem_rows);
    const int summary = std::max(cp, mp);
    const int jobs = summary + pages(nc, per_page);
    const int mem = jobs + pages(nb, per_page);
    pages_ = mem + pages(nr, per_roster);
    // Early boot can have fewer banks than the first rendered publication.
    const int page = page_ % pages_;
    prepare_fonts(26);
    box(0, 0, 480, 1080, ink);
    box(0, 0, 480, 3, cyan);
    box(0, 3, 1, 1077, border);
    auto key = [&](int x, int end, int y, const std::string &s, COLORREF color = faint) {
        text(Label, x, end, y, 25, s, color);
    };
    auto num = [&](int x, int end, int y, const std::string &s, COLORREF color = white) {
        text(Number, x, end, y, 25, s, color, DT_RIGHT);
    };
    auto band = [&](int y, const std::string &title, const std::string &note, COLORREF color) {
        box(0, y, 480, 33, strip);
        box(0, y, 4, 33, color);
        text(Section, 13, 254, y, 33, title, color);
        text(Label, 218, 468, y, 33, note, white, DT_RIGHT);
    };
    auto id = [&](const std::string &s) {
        const auto &label = labels_.at(s);
        if (label.has("system") && label.has("name"))
            return label.at("system").as_string() + "  " + label.at("name").as_string();
        return s;
    };
    std::string phase = "BOARD";
    if (panel.has("phase"))
        phase = f.phase < names.size() ? names[f.phase].as_string() : "Phase " + std::to_string(f.phase);
    text(Title, 12, 153, 3, 42, "BOOTHUSH", white);
    text(Body, 157, 348, 3, 42, phase, cyan);
    num(348, 468, 12, fixed(f.time_ns / 1e9, 3) + " s");
    box(10, 45, 460, 1, border);

    // Guest rates use guest seconds. Host rates require live presentation.
    // All averages start at first publication, excluding startup.
    double seconds = f.time_ns > first_time_ ? (f.time_ns - first_time_) / 1e9 : 0;
    bool sim = panel.has("simulation") && f.simulation >= first_step_;
    bool host = live_ && elapsed_s_ >= 0.05;
    std::string values[] = {
        seconds ? fixed((f.publications - first_frame_)/seconds, 1) : "-",
        seconds && sim ? fixed((f.simulation - first_step_)/seconds, 1) : "-",
        host ? fixed(painted_/elapsed_s_, 1) : "-",
        host ? fixed(seconds/elapsed_s_, 2) + "x" : "-"
    };
    constexpr const char *rate[] = {"GUEST FPS", "SIM HZ", "PAINT FPS", "REAL TIME"};
    for (int i = 0; i < 4; ++i) {
        text(Label, 120*i, 120*(i+1), 46, 24, rate[i], faint, DT_CENTER);
        text(Title, 120*i, 120*(i+1), 69, 30, values[i], i < 2 ? cyan : white, DT_CENTER);
    }
    // Keep the three-row GPU strip. Detail pages retain the complete GP0 view.
    const bool movie = gpu.movie && page < summary, show_ta = gpu.ta && page < summary;
    band(105, movie ? "PS1 MOTION DECODER" : gpu.pce_mixed ? "GENESIS + TURBOGRAFX-16" :
         show_ta ? "PVR2 TILE ACCELERATOR" :
         gpu.present ? (gpu.saturn ? "PS1  PVR2  VDP1  32X" : gpu.sega32x ? "GPU / PS1 + PVR2 + 32X" : gpu.dreamcast ? "GPU   /   PS1 + PVR2" : "GPU   /   PS1") : "GPU   /   UNAVAILABLE",
         f.last_interval_ns ? "FRAME   " + fixed(f.last_interval_ns / 1e6, 2) + " ms" : "FRAME   -", gold);
    if (movie) {
        key(12, 104, 140, "SQUARES");
        num(104, 232, 140, count_label(gpu.squares), gold);
        key(250, 340, 140, "CODES IN");
        num(340, 468, 140, size_label(gpu.codes), gold);
        key(12, 104, 165, "PIXELS OUT");
        num(104, 232, 165, size_label(gpu.decoded));
        key(250, 340, 165, "TO GPU");
        num(340, 468, 165, size_label(gpu.uploaded));
    } else if (gpu.pce_mixed) {
        key(12, 156, 140, "HuC6270 SCROLL X");
        num(156, 230, 140, std::to_string(gpu.scroll_x), cyan);
        key(250, 394, 140, "HuC6270 SCROLL Y");
        num(394, 468, 140, std::to_string(gpu.scroll_y), cyan);
        key(12, 156, 165, "VDC WRITES");
        num(156, 230, 165, count_label(gpu.vdc_writes));
        key(250, 394, 165, "VCE WRITES");
        num(394, 468, 165, count_label(gpu.vce_writes));
        key(12, 156, 190, "VDP CTRL WRITES");
        num(156, 230, 190, count_label(gpu.vdp_ctrl_writes), gold);
        key(250, 394, 190, "VDP DATA WRITES");
        num(394, 468, 190, count_label(gpu.vdp_data_writes), gold);
    } else if (show_ta) {
        // Six glyphs fit each cell in 720p captures. Round through unit
        // boundaries before formatting, e.g. 999,999,999 becomes 1.0G.
        auto total = [&](int x, int end, uint64_t n) {
            double value = double(n);
            unsigned unit = 0;
            while (value >= 999.95) { value /= 1000; ++unit; }
            num(x, end, 140, n < 1000000 ? std::to_string(n) : fixed(value, 1) + " KMGTPE"[unit], gold);
        };
        key(12, 42, 140, "TRI");
        total(42, 113, gpu.ta_triangles);
        key(124, 151, 140, "PX");
        total(151, 223, gpu.ta_pixels);
        key(234, 266, 140, "TEX");
        total(266, 338, gpu.ta_texture_reads);
        key(348, 395, 140, "TILES");
        total(395, 468, gpu.ta_tiles);
        key(12, 118, 165, "PS1 GP0 DONE");
        num(118, 194, 165, count_label(gpu.completed));
        key(210, 244, 165, "TRI");
        num(244, 318, 165, count_label(gpu.triangles));
        key(334, 398, 165, "TEX B");
        num(398, 468, 165, size_label(gpu.texture_bytes));
    } else if (gpu.present) {
        key(12, 144, 140, "GP0 IN / DONE");
        num(135, 302, 140, count_label(gpu.submitted) + " / " + count_label(gpu.completed));
        key(317, 410, 140, "PENDING");
        num(413, 468, 140, gpu.pending ? "1" : "0", gpu.pending ? gold : green);
        key(12, 49, 165, "TRI");
        num(48, 116, 165, count_label(gpu.triangles));
        key(126, 161, 165, "PX");
        num(160, 229, 165, count_label(gpu.pixels));
        key(238, 277, 165, "TEX");
        num(277, 340, 165, size_label(gpu.texture_bytes));
        key(351, 404, 165, "RECT");
        num(404, 468, 165, count_label(gpu.rectangles));
    }
    int y = gpu.pce_mixed && !movie ? 218 : 198;
    if (gpu.dreamcast && (movie || !gpu.pce_mixed)) {
        key(12, 154, 190, gpu.sega32x ? "32X SWAPS" : "PVR2 REG WRITES");
        num(147, 232, 190, count_label(gpu.sega32x ? gpu.overlay_swaps : gpu.pvr_commands), gold);
        key(243, 385, 190, gpu.saturn ? "VDP1 SPRITES" : "SCAN PIXELS");
        num(385, 468, 190, count_label(gpu.saturn ? gpu.vdp1_sprites : gpu.pvr_pixels), gold);
        y = 218;
    }
    auto tint = [&](int i, int h) { if (!(i % 2)) box(1, y, 479, h, alt); };
    if (page < summary) {
        int c0 = (page % cp) * cpu_rows, b0 = (page % mp) * mem_rows;
        band(y, "CPU   "+std::to_string(nc)+" / "+std::to_string(nr), "", cyan);
        text(Label, 132, 203, y, 33, std::to_string(pinned_)+" PIN", cyan, DT_RIGHT);
        text(Label, 206, 306, y, 33, std::to_string(active_)+" ACTIVE", white, DT_RIGHT);
        text(Label, 311, 468, y, 33, std::to_string(hidden_active(c0))+" LIVE OFF PAGE", green, DT_RIGHT);
        y += 33;
        key(29, 205, y, "CHIP");
        key(209, 345, y, "GUEST JOB");
        text(Label, 345, 468, y, 25, "ACTIVITY  1s", faint, DT_RIGHT);
        y += 26;
        for (int i = c0; i < std::min(nc, c0+cpu_rows); ++i, y += 23) {
            const auto &c = f.cpus[cpu_order_[i]];
            const auto &p = recent_event(c);
            const bool changed = c.probed && events_.at(c.id).recent();
            const auto color = changed ? gold : c.job.monitored ? green : cyan;
            const std::string kind = c.command_driven ? "CMD " : changed ? "CHG " : c.job.monitored ? "ACK " : "WR ";
            const auto count = p.recent();
            tint(i, 23);
            if (priority(c.id)) box(1, y+2, 3, 19, cyan);
            lamp(15, y+11, color, count ? std::max(80, p.glow(f.time_ns)) : 0);
            text(Body, 29, 205, y, 23, id(c.id), white);
            text(Body, 209, 360, y, 23, labels_.at(c.id).at("role").as_string(), faint);
            num(361, 468, y-1, count ? kind + count_label(count) : c.job.pending ? "WAIT" : "IDLE",
                count ? color : c.job.pending ? gold : faint);
        }
        y += 6;
        band(y, "MEM   /   " + std::to_string(nb), "UNIQUE LOADED OR WRITTEN", green);
        y += 33;
        key(12, 182, y, "BANK");
        key(206, 318, y, "USED / LIMIT");
        key(336, 411, y, "FILLED");
        key(430, 449, y, "R", cyan);
        key(455, 479, y, "W", gold);
        y += 26;
        for (int i = b0; i < std::min(nb, b0+mem_rows); ++i, y += 23) {
            const auto &b = f.banks[bank_order_[i]];
            const double pct = b.capacity ? 100.*b.populated/b.capacity : 0;
            tint(i, 23);
            if (priority(b.id)) box(1, y+2, 3, 19, green);
            text(Body, 12, 200, y, 23, id(b.id), white);
            num(202, 323, y-1, size_label(b.populated)+"/"+size_label(b.capacity));
            std::string p = pct && pct < 0.1 ? "<0.1%" : pct < 100 && pct >= 99.95 ? ">99.9%" : fixed(pct, 1)+"%";
            num(320, 412, y, p, green);
            box(325, y+21, 88, 2, border);
            box(325, y+21, int(std::round(pct*0.88)), 2, green);
            lamp(436, y+11, cyan, reads_.at(b.id).glow(f.time_ns));
            lamp(462, y+11, gold, writes_.at(b.id).glow(f.time_ns));
        }
        // Use spare overview space only. Never displace a CPU or RAM row.
        const int graphs = int(cycle_history_.size());
        if (graphs && y + 44 + 80 * graphs <= 1032) {
            band(y + 8, "NON-IDLE CYCLES", "3 s HISTORY     LAST FRAME", cyan);
            y += 44;
            const int h = std::min(110, (1032 - y) / graphs);
            constexpr COLORREF colors[] = {cyan, green, gold};
            int row = 0;
            for (auto idx : cpu_order_) {
                const auto &c = f.cpus[idx];
                if (!c.profile.end) continue;
                const auto &history = cycle_history_.at(c.id);
                const auto &latest = history.latest;
                const auto color = colors[row++ % 3];
                const auto pct = latest.share() * 100;
                const auto value = !latest.total() ? "-" : pct > 0 && pct < 0.1 ? "<0.1%" :
                    pct < 100 && pct >= 99.95 ? ">99.9%" : fixed(pct, 1) + "%";
                text(Body, 12, 250, y, 27, id(c.id), white);
                num(250, 354, y, fixed(c.hz / 1e6, 2) + " MHz", faint);
                text(Title, 355, 468, y, 27, value, color, DT_RIGHT);
                const int floor_y = y + h - 10, height = h - 45;
                box(48, floor_y - height, 420, height, alt);
                for (int i = 0; i <= 2; ++i) {
                    const int line = floor_y - i * height / 2;
                    text(Label, 5, 40, line-10, 20, std::to_string(i * 50), faint, DT_RIGHT);
                    box(48, line, 420, 1, border);
                }
                for (size_t i = 0; i < history.bars.size(); ++i) {
                    const auto &bar = history.bars[i];
                    const int x = 48 + 7 * int(i);
                    if (i % 20 == 0) box(x, floor_y - height, 1, height, border);
                    if (!bar.total()) continue;
                    const int fill = bar.other ? std::max(1, int(std::round(height * bar.share()))) : 0;
                    if (fill) box(x + 1, floor_y - fill, 6, fill, mix(ink, color, 115));
                    box(x + 1, floor_y - fill, 6, 1, color);
                }
                y += h;
            }
        }
    } else if (page < jobs) {
        band(y, "GUEST JOBS", "CYCLES INCLUDE WAITS", cyan);
        y += 34;
        key(12, 463, y, "Q = PENDING TAG    ACK = SAMPLED REPLY CHANGES");
        y += 27;
        const int first = per_page*(page-summary);
        for (int i = first; i < std::min(nc,first+per_page); ++i, y += 50) {
            const auto &c = f.cpus[i];
            const auto &job = c.job;
            const auto &label = labels_.at(c.id);
            tint(i, 50);
            text(Body, 12, 244, y, 26, c.id, white);
            num(248, 354, y, fixed(c.hz/1e6, 2)+" MHz", faint);
            num(357, 468, y, count_label(c.cycles)+" cy", cyan);
            std::string name = label.at("role").as_string();
            if (label.has("depends")) name += " / " + label.at("depends").as_string();
            text(Narrow, 12, 224, y+24, 25, name, faint);
            if (c.command_driven) {
                num(226, 468, y+24, "CMD " + count_label(c.changes) + "   ON PARENT", gold);
            } else if (job.monitored) {
                std::string last = job.changes ? fixed((f.time_ns-job.last_reply_ns)/1e6, 0)+" ms" : "-";
                num(226, 468, y+24, (job.pending ? "Q1  " : "Q0  ") + std::string("ACK ") +
                    count_label(job.changes)+"  "+last, job.pending ? gold : green);
            } else num(226, 468, y+24, "Q -  ACK -", faint);
        }
    } else if (page < mem) {
        band(y, "MEMORY TRAFFIC", "MEAN BYTES / GUEST SEC", green);
        y += 34;
        key(12, 470, y, "R / W   TRANSACTIONS        END   HIGHEST STORE + 1");
        y += 27;
        const int first = per_page*(page-jobs);
        for (int i = first; i < std::min(nb,first+per_page); ++i, y += 50) {
            const auto &b = f.banks[i];
            tint(i, 50);
            text(Body, 12, 248, y, 26, b.id, white);
            auto bps = [&](uint64_t bytes) {
                return f.time_ns ? size_label(uint64_t(bytes * (1e9 / f.time_ns))) : "-";
            };
            num(248, 353, y, "R "+(b.read_end_known ? bps(b.read_bytes) : "-"), cyan);
            num(355, 468, y, "W "+bps(b.written_bytes), gold);
            text(Number, 12, 271, y+24, 25, "R "+count_label(b.reads)+"   W "+count_label(b.writes), faint);
            num(274, 468, y+24, "END "+std::to_string(b.write_end), green);
        }
    } else {
        band(y, "BOARD   /   " + std::to_string(nr), "CPU AND COPROCESSOR IDs", cyan);
        y += 35;
        key(12, 243, y, "INSTANCE");
        key(245, 322, y, "MHz");
        key(341, 468, y, "STATUS");
        y += 27;
        const int first = per_roster*(page-mem);
        for (int i = first; i < std::min(nr,first+per_roster); ++i, y+=27) {
            const auto &c = f.roster[i];
            const auto active = std::find_if(f.cpus.begin(), f.cpus.end(), [&](const auto &a){return a.id == c.id;});
            tint(i, 27);
            text(Body, 12, 239, y, 26, c.id, white);
            num(243, 313, y, fixed(c.hz/1e6, 2), faint);
            const auto status = c.disabled ? "DISABLED" : !c.implemented ? "UNSUPPORTED" :
                active == f.cpus.end() ? "INACTIVE" : !active->cycles ? "NO CYCLES" :
                active->command_driven ? "ON PARENT" : active->job.pending ? "AWAIT REPLY" : "SCHEDULED";
            text(Label, 337, 478, y, 26, status, !c.implemented ? gold : active == f.cpus.end() ? faint : green);
        }
    }
    box(0, 1036, 480, 44, strip);
    key(12, 115, 1045, "F2   PANEL", cyan);
    key(125, 315, 1045, "PGUP / DN   " + std::to_string(page+1) + " / " + std::to_string(pages_), white);
    text(Label, 305, 468, 1045, 25, "K = KiB   M = MiB", faint, DT_RIGHT);
}
