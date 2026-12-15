/* SPDX-License-Identifier: GPL-2.0-only
 * Original, freestanding reader for tideworks_map.py's BSP29 entity subset.
 * Keep lump accesses byte-wide on ARM60, including unaligned quoted fields.
 */
typedef const volatile unsigned char *Cursor;

static Cursor space(Cursor p, Cursor end)
{
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
    return p;
}

/* Return the opening character of a string and advance past the closing
 * quote. There are no escaped characters or multiline strings in this map. */
static Cursor quoted(Cursor *cursor, Cursor end)
{
    Cursor p = space(*cursor, end);
    if (p == end || *p != '"') return 0;
    Cursor start = ++p;
    while (p < end && *p != '"') {
        if (*p < 32 || *p > 126 || *p == '\\') return 0;
        ++p;
    }
    if (p == end) return 0;
    *cursor = p + 1;
    return start;
}

/* Only called on validated strings ending in a quote. */
static int matches(Cursor p, const char *name)
{
    while (*name) {
        if (*p++ != (unsigned char)*name++) return 0;
    }
    return *p == '"';
}

static int center(Cursor *cursor)
{
    Cursor p = *cursor;
    unsigned value = 0;
    while (*p >= '0' && *p <= '9') {
        value = value * 10 + (*p++ - '0');
        if (value > 3712) return 0;
    }
    if (value < 384 || (value & 255) != 128 || *p != ' ') return 0;
    do { ++p; } while (*p == ' ');
    *cursor = p;
    return (int)value;
}

int load_entities(const char *text, unsigned size, int *xy)
{
    static const char *const names[] = {
        "info_player_start", "tide_skimmer", "tide_key", "tide_medkit",
        "tide_door", "tide_exit", "worldspawn"
    };
    if (!text || !xy || !size || size > 65536) return 0;
    Cursor p = (Cursor)text, end = p + size - 1;
    if (*end) return 0;
    unsigned seen = 0;
    int points[12];
    for (unsigned i = 0; i < 7; ++i) {
        p = space(p, end);
        if (p == end || *p++ != '{') return 0;
        Cursor name = 0, origin = 0, message = 0;
        for (;;) {
            p = space(p, end);
            if (p == end) return 0;
            if (*p == '}') { ++p; break; }
            Cursor key = quoted(&p, end);
            Cursor value = quoted(&p, end);
            if (!key || !value) return 0;
            if (!name && matches(key, "classname")) name = value;
            else if (!origin && matches(key, "origin")) origin = value;
            else if (!message && matches(key, "message")) message = value;
            else return 0;
        }
        if (!name) return 0;
        unsigned id = 0;
        while (id < 7 && !matches(name, names[id])) ++id;
        if (id == 7 || (seen & (1u << id))) return 0;
        seen |= 1u << id;
        if (id == 6) {
            if (i != 0 || origin) return 0;
        } else {
            if (!origin || message) return 0;
            int x = center(&origin);
            int y = center(&origin);
            if (!x || !y || !matches(origin, "0")) return 0;
            points[2*id] = x;
            points[2*id+1] = y;
        }
    }
    if (seen != 127 || space(p, end) != end) return 0;
    for (unsigned i = 0; i < 12; ++i) xy[i] = points[i];
    return 1;
}
