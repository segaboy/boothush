#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace boothush::board {

struct JsonValue {
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;
    using Storage = std::variant<std::nullptr_t, bool, int64_t, double, std::string, Array, Object>;

    Storage data = nullptr;

    JsonValue() = default;
    JsonValue(std::nullptr_t) : data(nullptr) {}
    JsonValue(bool v) : data(v) {}
    JsonValue(int v) : data(static_cast<int64_t>(v)) {}
    JsonValue(int64_t v) : data(v) {}
    JsonValue(uint64_t v) : data(static_cast<int64_t>(v)) {}
    JsonValue(double v) : data(v) {}
    JsonValue(const char *v) : data(std::string(v)) {}
    JsonValue(std::string v) : data(std::move(v)) {}
    JsonValue(Array v) : data(std::move(v)) {}
    JsonValue(Object v) : data(std::move(v)) {}

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(data); }
    bool is_bool() const { return std::holds_alternative<bool>(data); }
    bool is_int() const { return std::holds_alternative<int64_t>(data); }
    bool is_double() const { return std::holds_alternative<double>(data); }
    bool is_number() const { return is_int() || is_double(); }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_array() const { return std::holds_alternative<Array>(data); }
    bool is_object() const { return std::holds_alternative<Object>(data); }

    bool as_bool(bool def = false) const { return is_bool() ? std::get<bool>(data) : def; }
    int64_t as_int(int64_t def = 0) const {
        if (is_int()) return std::get<int64_t>(data);
        if (is_double()) {
            const double v = std::get<double>(data);
            // INT64_MAX rounds up to 2^63 as a double. Check the open upper
            // bound before converting so a malformed manifest cannot overflow.
            if (v >= -0x1p63 && v < 0x1p63 && std::trunc(v) == v)
                return static_cast<int64_t>(v);
        }
        return def;
    }
    uint64_t as_u64(uint64_t def = 0) const {
        int64_t v = as_int(-1);
        return v < 0 ? def : static_cast<uint64_t>(v);
    }
    double as_double(double def = 0.0) const {
        if (is_double()) return std::get<double>(data);
        if (is_int()) return static_cast<double>(std::get<int64_t>(data));
        return def;
    }
    const std::string &as_string() const {
        static const std::string empty;
        return is_string() ? std::get<std::string>(data) : empty;
    }
    const Array &as_array() const {
        static const Array empty;
        return is_array() ? std::get<Array>(data) : empty;
    }
    Array &as_array_mut() { return std::get<Array>(data); }
    const Object &as_object() const {
        static const Object empty;
        return is_object() ? std::get<Object>(data) : empty;
    }
    Object &as_object_mut() { return std::get<Object>(data); }

    bool has(const std::string &key) const {
        if (!is_object()) return false;
        const auto &o = std::get<Object>(data);
        return o.find(key) != o.end();
    }
    const JsonValue &at(const std::string &key) const {
        static const JsonValue null_val;
        if (!is_object()) return null_val;
        const auto &o = std::get<Object>(data);
        auto it = o.find(key);
        return it == o.end() ? null_val : it->second;
    }
    JsonValue &operator[](const std::string &key) {
        if (!is_object()) data = Object{};
        return std::get<Object>(data)[key];
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view input) : s_(input) {
        if (s_.size() >= 3 && static_cast<uint8_t>(s_[0]) == 0xEF &&
            static_cast<uint8_t>(s_[1]) == 0xBB && static_cast<uint8_t>(s_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    bool parse(JsonValue &out, std::string &error) {
        skip_ws();
        if (!parse_value(out, error)) return false;
        skip_ws();
        if (pos_ != s_.size()) {
            error = fail("trailing characters after JSON root");
            return false;
        }
        return true;
    }

private:
    std::string_view s_;
    size_t pos_ = 0;
    size_t line_ = 1;
    size_t col_ = 1;
    int depth_ = 0;

    std::string fail(const std::string &msg) const {
        std::ostringstream oss;
        oss << "JSON parse error at line " << line_ << ", col " << col_ << ": " << msg;
        return oss.str();
    }

    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    char get() {
        char c = s_[pos_++];
        if (c == '\n') {
            ++line_;
            col_ = 1;
        } else {
            ++col_;
        }
        return c;
    }

    void skip_ws() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') get();
            else break;
        }
    }

    bool parse_value(JsonValue &out, std::string &error) {
        if (++depth_ > 128) {
            error = fail("maximum nesting depth exceeded");
            return false;
        }
        skip_ws();
        if (pos_ >= s_.size()) {
            error = fail("unexpected end of input");
            return false;
        }
        bool ok = false;
        char c = peek();
        if (c == '{') ok = parse_object(out, error);
        else if (c == '[') ok = parse_array(out, error);
        else if (c == '"') {
            std::string str;
            ok = parse_string(str, error);
            if (ok) out = JsonValue(std::move(str));
        } else if (c == 't') ok = parse_literal("true", JsonValue(true), out, error);
        else if (c == 'f') ok = parse_literal("false", JsonValue(false), out, error);
        else if (c == 'n') ok = parse_literal("null", JsonValue(nullptr), out, error);
        else if (c == '-' || (c >= '0' && c <= '9')) ok = parse_number(out, error);
        else {
            error = fail(std::string("unexpected character '") + c + "'");
            ok = false;
        }
        --depth_;
        return ok;
    }

    bool parse_literal(std::string_view lit, JsonValue val, JsonValue &out, std::string &error) {
        for (char expected : lit) {
            if (pos_ >= s_.size() || get() != expected) {
                error = fail(std::string("expected ") + std::string(lit));
                return false;
            }
        }
        out = std::move(val);
        return true;
    }

    bool read_hex4(uint32_t &cp, std::string &error) {
        if (pos_ + 4 > s_.size()) {
            error = fail("incomplete \\u escape");
            return false;
        }
        cp = 0;
        for (int i = 0; i < 4; ++i) {
            char h = get();
            cp <<= 4;
            if (h >= '0' && h <= '9') cp |= static_cast<uint32_t>(h - '0');
            else if (h >= 'a' && h <= 'f') cp |= static_cast<uint32_t>(10 + h - 'a');
            else if (h >= 'A' && h <= 'F') cp |= static_cast<uint32_t>(10 + h - 'A');
            else {
                error = fail("invalid hex digit in \\u escape");
                return false;
            }
        }
        return true;
    }

    bool parse_string(std::string &out, std::string &error) {
        if (get() != '"') {
            error = fail("expected '\"'");
            return false;
        }
        out.clear();
        while (pos_ < s_.size()) {
            char c = get();
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) {
                error = fail("unescaped control character in string");
                return false;
            }
            if (c == '\\') {
                if (pos_ >= s_.size()) {
                    error = fail("unterminated escape sequence");
                    return false;
                }
                char e = get();
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp;
                    if (!read_hex4(cp, error)) return false;
                    if (cp >= 0xd800 && cp <= 0xdfff) {
                        // A supplementary scalar uses two UTF-16 escapes.
                        uint32_t low;
                        if (cp > 0xdbff || s_.substr(pos_, 2) != "\\u") {
                            error = fail("unpaired surrogate in \\u escape");
                            return false;
                        }
                        get();
                        get();
                        if (!read_hex4(low, error)) return false;
                        if (low < 0xdc00 || low > 0xdfff) {
                            error = fail("expected low surrogate in \\u escape");
                            return false;
                        }
                        cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
                    }
                    if (cp < 0x80) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else if (cp < 0x10000) {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default:
                    error = fail(std::string("invalid escape '\\") + e + "'");
                    return false;
                }
            } else {
                out.push_back(c);
            }
        }
        error = fail("unterminated string");
        return false;
    }

    bool parse_number(JsonValue &out, std::string &error) {
        size_t start = pos_;
        bool is_float = false;
        if (peek() == '-') get();
        if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(peek()))) {
            error = fail("invalid number");
            return false;
        }
        if (peek() == '0') {
            get();
        } else {
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(peek()))) get();
        }
        if (pos_ < s_.size() && peek() == '.') {
            is_float = true;
            get();
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(peek()))) {
                error = fail("expected digit after decimal point");
                return false;
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(peek()))) get();
        }
        if (pos_ < s_.size() && (peek() == 'e' || peek() == 'E')) {
            is_float = true;
            get();
            if (pos_ < s_.size() && (peek() == '+' || peek() == '-')) get();
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(peek()))) {
                error = fail("expected exponent digit");
                return false;
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(peek()))) get();
        }
        std::string token(s_.substr(start, pos_ - start));
        try {
            if (!is_float) {
                size_t idx = 0;
                int64_t v = std::stoll(token, &idx, 10);
                if (idx == token.size()) {
                    out = JsonValue(v);
                    return true;
                }
            }
            size_t idx = 0;
            double d = std::stod(token, &idx);
            if (idx != token.size() || !std::isfinite(d)) {
                error = fail("number out of range");
                return false;
            }
            out = JsonValue(d);
            return true;
        } catch (...) {
            error = fail("number parse overflow");
            return false;
        }
    }

    bool parse_array(JsonValue &out, std::string &error) {
        get(); // '['
        JsonValue::Array arr;
        skip_ws();
        if (peek() == ']') {
            get();
            out = JsonValue(std::move(arr));
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parse_value(elem, error)) return false;
            arr.push_back(std::move(elem));
            skip_ws();
            if (peek() == ']') {
                get();
                out = JsonValue(std::move(arr));
                return true;
            }
            if (peek() != ',') {
                error = fail("expected ',' or ']' in array");
                return false;
            }
            get();
        }
    }

    bool parse_object(JsonValue &out, std::string &error) {
        get(); // '{'
        JsonValue::Object obj;
        skip_ws();
        if (peek() == '}') {
            get();
            out = JsonValue(std::move(obj));
            return true;
        }
        while (true) {
            skip_ws();
            if (peek() != '"') {
                error = fail("expected string key in object");
                return false;
            }
            std::string key;
            if (!parse_string(key, error)) return false;
            skip_ws();
            if (peek() != ':') {
                error = fail("expected ':' after object key");
                return false;
            }
            get();
            JsonValue val;
            if (!parse_value(val, error)) return false;
            if (obj.find(key) != obj.end()) {
                error = fail("duplicate object key '" + key + "'");
                return false;
            }
            obj.emplace(std::move(key), std::move(val));
            skip_ws();
            if (peek() == '}') {
                get();
                out = JsonValue(std::move(obj));
                return true;
            }
            if (peek() != ',') {
                error = fail("expected ',' or '}' in object");
                return false;
            }
            get();
        }
    }
};

inline bool parse_json(std::string_view text, JsonValue &out, std::string &error) {
    JsonParser p(text);
    return p.parse(out, error);
}

inline void json_escape_into(const std::string &s, std::string &out) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

inline void json_serialize_impl(const JsonValue &v, std::string &out, bool pretty, int indent) {
    if (v.is_null()) {
        out += "null";
    } else if (v.is_bool()) {
        out += v.as_bool() ? "true" : "false";
    } else if (v.is_int()) {
        out += std::to_string(v.as_int());
    } else if (v.is_double()) {
        std::ostringstream oss;
        oss << std::setprecision(15) << v.as_double();
        std::string s = oss.str();
        if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
            s.find('E') == std::string::npos) {
            s += ".0";
        }
        out += s;
    } else if (v.is_string()) {
        json_escape_into(v.as_string(), out);
    } else if (v.is_array()) {
        const auto &a = v.as_array();
        out.push_back('[');
        if (!a.empty()) {
            for (size_t i = 0; i < a.size(); ++i) {
                if (i > 0) out.push_back(',');
                if (pretty) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>(indent + 2), ' ');
                }
                json_serialize_impl(a[i], out, pretty, indent + 2);
            }
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<size_t>(indent), ' ');
            }
        }
        out.push_back(']');
    } else if (v.is_object()) {
        const auto &o = v.as_object(); // std::map keeps keys strictly sorted!
        out.push_back('{');
        if (!o.empty()) {
            bool first = true;
            for (const auto &[k, val] : o) {
                if (!first) out.push_back(',');
                first = false;
                if (pretty) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>(indent + 2), ' ');
                }
                json_escape_into(k, out);
                out.push_back(':');
                if (pretty) out.push_back(' ');
                json_serialize_impl(val, out, pretty, indent + 2);
            }
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<size_t>(indent), ' ');
            }
        }
        out.push_back('}');
    }
}

inline std::string json_canonical(const JsonValue &v) {
    std::string out;
    json_serialize_impl(v, out, false, 0);
    return out;
}

inline std::string json_pretty(const JsonValue &v) {
    std::string out;
    json_serialize_impl(v, out, true, 0);
    out.push_back('\n');
    return out;
}

// Self-contained FIPS 180-4 SHA-256 (Windows + Linux portable).
class Sha256 {
public:
    Sha256() { reset(); }

    void reset() {
        h_ = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
              0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
        total_bytes_ = 0;
        buf_len_ = 0;
    }

    void update(const uint8_t *data, size_t len) {
        total_bytes_ += len;
        size_t i = 0;
        if (buf_len_ > 0) {
            while (i < len && buf_len_ < 64) buf_[buf_len_++] = data[i++];
            if (buf_len_ == 64) {
                transform(buf_.data());
                buf_len_ = 0;
            }
        }
        while (i + 64 <= len) {
            transform(data + i);
            i += 64;
        }
        while (i < len) buf_[buf_len_++] = data[i++];
    }

    void update(std::string_view sv) {
        update(reinterpret_cast<const uint8_t *>(sv.data()), sv.size());
    }

    std::array<uint8_t, 32> finish() {
        uint64_t bit_len = total_bytes_ * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (buf_len_ != 56) update(&zero, 1);
        uint8_t len_be[8];
        for (int i = 0; i < 8; ++i) len_be[i] = static_cast<uint8_t>((bit_len >> (56 - i * 8)) & 0xFF);
        update(len_be, 8);
        std::array<uint8_t, 32> digest{};
        for (size_t i = 0; i < 8; ++i) {
            digest[i * 4 + 0] = static_cast<uint8_t>((h_[i] >> 24) & 0xFF);
            digest[i * 4 + 1] = static_cast<uint8_t>((h_[i] >> 16) & 0xFF);
            digest[i * 4 + 2] = static_cast<uint8_t>((h_[i] >> 8) & 0xFF);
            digest[i * 4 + 3] = static_cast<uint8_t>(h_[i] & 0xFF);
        }
        return digest;
    }

    static std::string hex(const uint8_t *data, size_t len) {
        Sha256 s;
        s.update(data, len);
        auto d = s.finish();
        static constexpr char kHex[] = "0123456789abcdef";
        std::string out(64, '0');
        for (size_t i = 0; i < 32; ++i) {
            out[i * 2] = kHex[d[i] >> 4];
            out[i * 2 + 1] = kHex[d[i] & 0xF];
        }
        return out;
    }

    static std::string hex(std::string_view sv) {
        return hex(reinterpret_cast<const uint8_t *>(sv.data()), sv.size());
    }

private:
    std::array<uint32_t, 8> h_{};
    std::array<uint8_t, 64> buf_{};
    size_t buf_len_ = 0;
    uint64_t total_bytes_ = 0;

    static constexpr uint32_t rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

    void transform(const uint8_t block[64]) {
        static constexpr uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
        };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
        uint32_t e = h_[4], f = h_[5], g = h_[6], h = h_[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t temp1 = h + S1 + ch + k[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;
            h = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d;
        h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += h;
    }
};

} // namespace boothush::board
