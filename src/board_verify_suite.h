#pragma once

#include "board_model.h"
#include "board_path.h"
#include "custom_board.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace boothush::board::verify {

// Capture complete CLI results (including early errors) without replacing
// std::cout's process-wide streambuf or sharing a machine between workers.
inline thread_local std::ostream *sink = nullptr;
inline std::ostream &output() { return sink ? *sink : std::cout; }
struct Capture {
    std::ostringstream stream;
    std::ostream *previous = std::exchange(sink, &stream);
    ~Capture() { sink = previous; }
};

using Clock = std::chrono::steady_clock;
inline double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

inline void check_keys(const JsonValue &obj, std::initializer_list<std::string_view> keys) {
    if (!obj.is_object()) throw std::invalid_argument("expected a JSON object");
    for (const auto &[key, value] : obj.as_object())
        if (std::find(keys.begin(), keys.end(), key) == keys.end())
            throw std::invalid_argument("unknown suite field: " + key);
}

inline void validate(const JsonValue &suite) {
    check_keys(suite, {"schema_version", "jobs", "cases"});
    const auto &cases = suite.at("cases").as_array();
    if (suite.at("schema_version").as_string() != "boothush.verify_suite.v1" ||
        cases.empty() || cases.size() > 1024)
        throw std::invalid_argument("expected boothush.verify_suite.v1 with 1..1024 cases");
    if (suite.has("jobs") && (!suite.at("jobs").is_int() || suite.at("jobs").as_int() < 1 ||
                              suite.at("jobs").as_int() > 32))
        throw std::invalid_argument("jobs must be an integer in 1..32");

    // No files can be published or saved by a worker. In particular a
    // battery save from one case must never become another case's input.
    const std::set<std::string> forbidden{
        "--play-window", "--board-present", "--gamepad", "--battery", "--battery-file", "--save-file",
        "--evidence", "--dashboard-bmp", "--dashboard-frames", "--activity-json",
        "--video-rgb", "--snes-report", "--snes-summary-md", "--snes-diff-dir", "--snes-csv", "--snes-audio-csv"
    };
    std::set<std::string> names;
    for (const auto &item : cases) {
        check_keys(item, {"name", "argv", "expect", "exit_code", "tags"});
        const auto &name = item.at("name").as_string();
        if (name.empty() || !names.insert(name).second)
            throw std::invalid_argument("missing or duplicate case name: " + name);
        if (item.has("tags")) {
            if (!item.at("tags").is_array() || item.at("tags").as_array().size() > 32)
                throw std::invalid_argument(name + ": tags must be an array of at most 32 strings");
            for (const auto &tg : item.at("tags").as_array()) {
                if (!tg.is_string() || tg.as_string().empty() || tg.as_string().size() > 64)
                    throw std::invalid_argument(name + ": each tag must be a non-empty string up to 64 bytes");
            }
        }
        const auto &exp_status = item.at("expect").at("status");
        const bool ok_status = !exp_status.as_string().empty() ||
            (exp_status.is_object() && !exp_status.as_object().empty() &&
             std::all_of(exp_status.as_object().begin(), exp_status.as_object().end(),
                         [](const auto &kv) { return !kv.first.empty() && kv.first[0] == '$'; }));
        if (!ok_status)
            throw std::invalid_argument(name + ": expect.status is required");
        if (item.has("exit_code") && (!item.at("exit_code").is_int() ||
                                      item.at("exit_code").as_u64(3) > 2))
            throw std::invalid_argument(name + ": expected exit_code 0, 1 or 2");
        const auto &args = item.at("argv").as_array();
        if (args.empty() || args.size() > 512)
            throw std::invalid_argument(name + ": expected 1..512 argv strings");
        for (const auto &arg : args) {
            if (!arg.is_string() || arg.as_string().find('\0') != std::string::npos)
                throw std::invalid_argument(name + ": argv must contain strings without NULs");
            if (forbidden.contains(arg.as_string()) || arg.as_string() == "-")
                throw std::invalid_argument(name + ": unavailable in a headless suite: " + arg.as_string());
        }
    }
}

inline bool is_matcher_object(const JsonValue &expected) {
    if (!expected.is_object() || expected.as_object().empty()) return false;
    for (const auto &[key, _] : expected.as_object()) {
        if (key.empty() || key[0] != '$') return false;
    }
    return true;
}

inline std::string mismatch(const JsonValue &actual, const JsonValue &expected, const std::string &path);

inline std::string mismatch_matcher(const JsonValue &actual, const JsonValue &expected, const std::string &path) {
    for (const auto &[op, rhs] : expected.as_object()) {
        if (op == "$gte" || op == "$lte" || op == "$gt" || op == "$lt") {
            if (!actual.is_number() || !rhs.is_number())
                return path + ": " + op + " requires numeric actual and expected values";
            const double a = actual.as_double(), b = rhs.as_double();
            const bool ok = (op == "$gte") ? (a >= b) : (op == "$lte") ? (a <= b)
                          : (op == "$gt")  ? (a > b)  : (a < b);
            if (!ok) return path + ": expected " + op + " " + json_canonical(rhs) + ", got " + json_canonical(actual);
        } else if (op == "$between") {
            if (!actual.is_number() || !rhs.is_array() || rhs.as_array().size() != 2 ||
                !rhs.as_array()[0].is_number() || !rhs.as_array()[1].is_number())
                return path + ": $between requires numeric actual and [lo, hi] numeric array";
            const double a = actual.as_double();
            const double lo = rhs.as_array()[0].as_double(), hi = rhs.as_array()[1].as_double();
            if (a < lo || a > hi)
                return path + ": expected value in [" + json_canonical(rhs.as_array()[0]) + ", " +
                       json_canonical(rhs.as_array()[1]) + "], got " + json_canonical(actual);
        } else if (op == "$approx") {
            if (!actual.is_number() || !rhs.is_array() || rhs.as_array().size() != 2 ||
                !rhs.as_array()[0].is_number() || !rhs.as_array()[1].is_number() ||
                rhs.as_array()[1].as_double() < 0.0)
                return path + ": $approx requires numeric actual and [target, non_neg_tol] array";
            const double a = actual.as_double();
            const double target = rhs.as_array()[0].as_double(), tol = rhs.as_array()[1].as_double();
            if (std::abs(a - target) > tol)
                return path + ": expected value within " + json_canonical(rhs.as_array()[1]) + " of " +
                       json_canonical(rhs.as_array()[0]) + ", got " + json_canonical(actual);
        } else if (op == "$ne") {
            if (json_canonical(actual) == json_canonical(rhs))
                return path + ": expected value != " + json_canonical(rhs);
        } else if (op == "$contains" || op == "$not_contains" || op == "$prefix" || op == "$not_prefix" || op == "$suffix" || op == "$not_suffix") {
            if (!actual.is_string() || !rhs.is_string())
                return path + ": " + op + " requires string actual and expected values";
            const auto &s = actual.as_string(), &sub = rhs.as_string();
            const bool ok = (op == "$contains")     ? (s.find(sub) != std::string::npos)
                          : (op == "$not_contains") ? (s.find(sub) == std::string::npos)
                          : (op == "$prefix")       ? s.starts_with(sub)
                          : (op == "$not_prefix")   ? !s.starts_with(sub)
                          : (op == "$suffix")       ? s.ends_with(sub)
                                                    : !s.ends_with(sub);
            if (!ok) return path + ": expected string matching " + op + " " + json_canonical(rhs) +
                            ", got " + json_canonical(actual);
        } else if (op == "$starts_with_any" || op == "$ends_with_any") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().empty())
                return path + ": " + op + " requires string actual and non-empty string array";
            const auto &s = actual.as_string();
            bool ok = false;
            for (const auto &cand : rhs.as_array()) {
                if (!cand.is_string()) return path + ": " + op + " elements must be strings";
                if (op == "$starts_with_any" ? s.starts_with(cand.as_string()) : s.ends_with(cand.as_string())) {
                    ok = true; break;
                }
            }
            if (!ok) return path + ": expected string matching " + op + " " + json_canonical(rhs) +
                            ", got " + json_canonical(actual);
        } else if (op == "$contains_any") {
            if (!rhs.is_array() || rhs.as_array().empty())
                return path + ": $contains_any requires a non-empty array";
            if (actual.is_string()) {
                const auto &s = actual.as_string();
                bool ok = false;
                for (const auto &sub : rhs.as_array()) {
                    if (!sub.is_string()) return path + ": $contains_any on string requires string elements";
                    if (s.find(sub.as_string()) != std::string::npos) { ok = true; break; }
                }
                if (!ok) return path + ": expected string containing any of " + json_canonical(rhs) + ", got " + json_canonical(actual);
            } else if (actual.is_array()) {
                const auto &arr = actual.as_array();
                bool ok = false;
                for (const auto &want : rhs.as_array()) {
                    const auto needle = json_canonical(want);
                    for (const auto &el : arr) {
                        if (json_canonical(el) == needle) { ok = true; break; }
                    }
                    if (ok) break;
                }
                if (!ok) return path + ": expected array containing any of " + json_canonical(rhs);
            } else {
                return path + ": $contains_any requires a string or array actual value";
            }
        } else if (op == "$contains_all") {
            if (!rhs.is_array() || rhs.as_array().empty())
                return path + ": $contains_all requires a non-empty array";
            if (actual.is_string()) {
                const auto &s = actual.as_string();
                for (const auto &sub : rhs.as_array()) {
                    if (!sub.is_string()) return path + ": $contains_all on string requires string elements";
                    if (s.find(sub.as_string()) == std::string::npos)
                        return path + ": expected string containing " + json_canonical(sub) + ", got " + json_canonical(actual);
                }
            } else if (actual.is_array()) {
                const auto &arr = actual.as_array();
                for (const auto &want : rhs.as_array()) {
                    const auto needle = json_canonical(want);
                    bool found = false;
                    for (const auto &el : arr) {
                        if (json_canonical(el) == needle) { found = true; break; }
                    }
                    if (!found) return path + ": expected array containing " + needle;
                }
            } else {
                return path + ": $contains_all requires a string or array actual value";
            }
        } else if (op == "$hex_mask") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 3 ||
                !rhs.as_array()[0].is_int() || !rhs.as_array()[1].is_int() || !rhs.as_array()[2].is_int())
                return path + ": $hex_mask requires hex string actual and [byte_offset, mask, expected] int array";
            const int64_t off = rhs.as_array()[0].as_int();
            const int64_t mask = rhs.as_array()[1].as_int();
            const int64_t want = rhs.as_array()[2].as_int();
            const auto &hex = actual.as_string();
            if (off < 0 || mask < 0 || mask > 255 || want < 0 || want > 255 ||
                (hex.size() & 1u) != 0 || static_cast<size_t>(off) * 2 + 2 > hex.size())
                return path + ": $hex_mask offset/bounds out of range for hex string";
            auto hex_nib = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex_nib(hex[static_cast<size_t>(off) * 2]);
            const int lo = hex_nib(hex[static_cast<size_t>(off) * 2 + 1]);
            if (hi < 0 || lo < 0) return path + ": $hex_mask encountered non-hex character";
            const int byte_val = (hi << 4) | lo;
            if ((byte_val & static_cast<int>(mask)) != static_cast<int>(want))
                return path + ": byte[" + std::to_string(off) + "]=0x" + hex.substr(static_cast<size_t>(off) * 2, 2) +
                       " & " + std::to_string(mask) + " != " + std::to_string(want);
        } else if (op == "$hex_bits_set" || op == "$hex_bits_clear") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 2 ||
                !rhs.as_array()[0].is_int() || !rhs.as_array()[1].is_int())
                return path + ": " + op + " requires hex string actual and [byte_offset, bitmask] int array";
            const int64_t off = rhs.as_array()[0].as_int();
            const int64_t mask = rhs.as_array()[1].as_int();
            const auto &hex = actual.as_string();
            if (off < 0 || mask < 0 || mask > 255 ||
                (hex.size() & 1u) != 0 || static_cast<size_t>(off) * 2 + 2 > hex.size())
                return path + ": " + op + " offset/mask out of range for hex string";
            auto hex_nib = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex_nib(hex[static_cast<size_t>(off) * 2]);
            const int lo = hex_nib(hex[static_cast<size_t>(off) * 2 + 1]);
            if (hi < 0 || lo < 0) return path + ": " + op + " encountered non-hex character";
            const int byte_val = (hi << 4) | lo;
            const int want = (op == "$hex_bits_set") ? static_cast<int>(mask) : 0;
            if ((byte_val & static_cast<int>(mask)) != want)
                return path + ": " + op + " byte[" + std::to_string(off) + "]=0x" +
                       hex.substr(static_cast<size_t>(off) * 2, 2) + " failed mask " + std::to_string(mask);
        } else if (op == "$glob" || op == "$not_glob") {
            if (!actual.is_string() || !rhs.is_string())
                return path + ": " + op + " requires string actual and pattern values";
            const auto &text = actual.as_string();
            const auto &pat = rhs.as_string();
            size_t ti = 0, pi = 0, star_pi = std::string::npos, star_ti = 0;
            bool ok = true;
            while (ti < text.size()) {
                if (pi < pat.size() && (pat[pi] == '?' || pat[pi] == text[ti])) {
                    ++ti; ++pi;
                } else if (pi < pat.size() && pat[pi] == '*') {
                    star_pi = pi++; star_ti = ti;
                } else if (star_pi != std::string::npos) {
                    pi = star_pi + 1; ti = ++star_ti;
                } else {
                    ok = false; break;
                }
            }
            while (ok && pi < pat.size() && pat[pi] == '*') ++pi;
            const bool matched = ok && pi == pat.size();
            if (op == "$glob" ? !matched : matched)
                return path + ": expected string matching " + op + " " + json_canonical(rhs) +
                       ", got " + json_canonical(actual);
        } else if (op == "$has_keys" || op == "$not_has_keys") {
            if (!actual.is_object() || !rhs.is_array() || rhs.as_array().empty())
                return path + ": " + op + " requires object actual and non-empty string key array";
            for (const auto &kv : rhs.as_array()) {
                if (!kv.is_string()) return path + ": " + op + " elements must be strings";
                if (op == "$has_keys" && !actual.has(kv.as_string()))
                    return path + ": missing required key '" + kv.as_string() + "'";
                if (op == "$not_has_keys" && actual.has(kv.as_string()))
                    return path + ": forbidden key '" + kv.as_string() + "' present";
            }
        } else if (op == "$hex_len") {
            if (!actual.is_string()) return path + ": $hex_len requires a hex string actual value";
            size_t nibs = 0;
            for (char c : actual.as_string()) {
                if (c == ' ' || c == '_') continue;
                if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) ++nibs;
                else return path + ": $hex_len encountered non-hex character";
            }
            if ((nibs & 1u) != 0) return path + ": $hex_len requires an even-length hex string";
            auto err = mismatch(JsonValue(static_cast<uint64_t>(nibs / 2)), rhs, path + ".$hex_len");
            if (!err.empty()) return err;
        } else if (op == "$casefold_eq" || op == "$casefold_contains" || op == "$casefold_prefix" || op == "$casefold_suffix") {
            if (!actual.is_string() || !rhs.is_string())
                return path + ": " + op + " requires string actual and expected values";
            auto ascii_lower = [](char c) -> char { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
            std::string la, lb;
            la.reserve(actual.as_string().size());
            lb.reserve(rhs.as_string().size());
            for (char c : actual.as_string()) la.push_back(ascii_lower(c));
            for (char c : rhs.as_string()) lb.push_back(ascii_lower(c));
            const bool ok = (op == "$casefold_eq")       ? (la == lb)
                          : (op == "$casefold_contains") ? (la.find(lb) != std::string::npos)
                          : (op == "$casefold_prefix")   ? la.starts_with(lb)
                                                         : la.ends_with(lb);
            if (!ok) return path + ": expected " + op + " " + json_canonical(rhs) + ", got " + json_canonical(actual);
        } else if (op == "$casefold_in" || op == "$casefold_not_in") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().empty())
                return path + ": " + op + " requires string actual and non-empty string array";
            auto ascii_lower = [](char c) -> char { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
            std::string la;
            la.reserve(actual.as_string().size());
            for (char c : actual.as_string()) la.push_back(ascii_lower(c));
            bool found = false;
            for (const auto &cand : rhs.as_array()) {
                if (!cand.is_string()) return path + ": " + op + " elements must be strings";
                std::string lb;
                lb.reserve(cand.as_string().size());
                for (char c : cand.as_string()) lb.push_back(ascii_lower(c));
                if (la == lb) { found = true; break; }
            }
            if (op == "$casefold_in" && !found) return path + ": expected $casefold_in " + json_canonical(rhs) + ", got " + json_canonical(actual);
            if (op == "$casefold_not_in" && found) return path + ": expected $casefold_not_in " + json_canonical(rhs) + ", got " + json_canonical(actual);
        } else if (op == "$hex_eq" || op == "$hex_ne" || op == "$hex_contains" || op == "$hex_not_contains" || op == "$hex_prefix" || op == "$hex_not_prefix" || op == "$hex_suffix" || op == "$hex_not_suffix") {
            if (!actual.is_string() || !rhs.is_string())
                return path + ": " + op + " requires hex string actual and expected values";
            auto norm_hex = [](const std::string &in, std::string &out) -> bool {
                out.clear();
                out.reserve(in.size());
                for (char c : in) {
                    if (c == ' ' || c == '_') continue;
                    if (c >= '0' && c <= '9') out.push_back(c);
                    else if (c >= 'a' && c <= 'f') out.push_back(c);
                    else if (c >= 'A' && c <= 'F') out.push_back(static_cast<char>(c - 'A' + 'a'));
                    else return false;
                }
                return (out.size() & 1u) == 0;
            };
            std::string na, ne;
            if (!norm_hex(actual.as_string(), na) || !norm_hex(rhs.as_string(), ne))
                return path + ": " + op + " requires even-length hexadecimal strings";
            if (op == "$hex_eq") {
                if (na != ne)
                    return path + ": expected hex " + ne + ", got " + na;
            } else if (op == "$hex_ne") {
                if (na == ne)
                    return path + ": expected hex != " + ne + ", got " + na;
            } else if (op == "$hex_prefix" || op == "$hex_not_prefix") {
                if (ne.empty()) return path + ": " + op + " requires a non-empty hex pattern";
                const bool hit = na.starts_with(ne);
                if (op == "$hex_prefix" && !hit)
                    return path + ": expected hex starting with " + ne + ", got " + na;
                if (op == "$hex_not_prefix" && hit)
                    return path + ": expected hex not starting with " + ne + ", got " + na;
            } else if (op == "$hex_suffix" || op == "$hex_not_suffix") {
                if (ne.empty()) return path + ": " + op + " requires a non-empty hex pattern";
                const bool hit = na.ends_with(ne);
                if (op == "$hex_suffix" && !hit)
                    return path + ": expected hex ending with " + ne + ", got " + na;
                if (op == "$hex_not_suffix" && hit)
                    return path + ": expected hex not ending with " + ne + ", got " + na;
            } else {
                if (ne.empty()) return path + ": " + op + " requires a non-empty hex pattern";
                bool found = false;
                for (size_t pos = 0; pos + ne.size() <= na.size(); pos += 2) {
                    if (na.compare(pos, ne.size(), ne) == 0) { found = true; break; }
                }
                if (op == "$hex_contains" && !found)
                    return path + ": expected byte-aligned hex containing " + ne + ", got " + na;
                if (op == "$hex_not_contains" && found)
                    return path + ": expected byte-aligned hex not containing " + ne + ", got " + na;
            }
        } else if (op == "$hex_u8") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 2 || !rhs.as_array()[0].is_int())
                return path + ": $hex_u8 requires hex string actual and [byte_offset, expected_or_matcher] array";
            const int64_t off = rhs.as_array()[0].as_int();
            const auto &hex = actual.as_string();
            if (off < 0 || (hex.size() & 1u) != 0 || static_cast<size_t>(off) * 2 + 2 > hex.size())
                return path + ": $hex_u8 offset out of range for hex string";
            auto hex_nib = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex_nib(hex[static_cast<size_t>(off) * 2]);
            const int lo = hex_nib(hex[static_cast<size_t>(off) * 2 + 1]);
            if (hi < 0 || lo < 0) return path + ": $hex_u8 encountered non-hex character";
            const uint64_t byte_val = static_cast<uint64_t>((hi << 4) | lo);
            auto err = mismatch(JsonValue(byte_val), rhs.as_array()[1], path + ".$hex_u8[" + std::to_string(off) + "]");
            if (!err.empty()) return err;
        } else if (op == "$hex_u16_be" || op == "$hex_u16_le" || op == "$hex_i16_be" || op == "$hex_i16_le") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 2 || !rhs.as_array()[0].is_int())
                return path + ": " + op + " requires hex string actual and [byte_offset, expected_or_matcher] array";
            const int64_t off = rhs.as_array()[0].as_int();
            const auto &hex = actual.as_string();
            if (off < 0 || (hex.size() & 1u) != 0 || static_cast<size_t>(off) * 2 + 4 > hex.size())
                return path + ": " + op + " offset out of range for hex string";
            auto hex_nib = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const size_t base = static_cast<size_t>(off) * 2;
            const int n0 = hex_nib(hex[base]), n1 = hex_nib(hex[base + 1]),
                      n2 = hex_nib(hex[base + 2]), n3 = hex_nib(hex[base + 3]);
            if (n0 < 0 || n1 < 0 || n2 < 0 || n3 < 0)
                return path + ": " + op + " encountered non-hex character";
            const uint64_t b0 = static_cast<uint64_t>((n0 << 4) | n1);
            const uint64_t b1 = static_cast<uint64_t>((n2 << 4) | n3);
            const bool is_be = (op == "$hex_u16_be" || op == "$hex_i16_be");
            const uint16_t raw = static_cast<uint16_t>(is_be ? ((b0 << 8) | b1) : ((b1 << 8) | b0));
            const JsonValue decoded = (op[5] == 'i') ? JsonValue(int64_t(static_cast<int16_t>(raw))) : JsonValue(uint64_t(raw));
            auto err = mismatch(decoded, rhs.as_array()[1], path + "." + op + "[" + std::to_string(off) + "]");
            if (!err.empty()) return err;
        } else if (op == "$hex_u32_be" || op == "$hex_u32_le" || op == "$hex_i32_be" || op == "$hex_i32_le") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 2 || !rhs.as_array()[0].is_int())
                return path + ": " + op + " requires hex string actual and [byte_offset, expected_or_matcher] array";
            const int64_t off = rhs.as_array()[0].as_int();
            const auto &hex = actual.as_string();
            if (off < 0 || (hex.size() & 1u) != 0 || static_cast<size_t>(off) * 2 + 8 > hex.size())
                return path + ": " + op + " offset out of range for hex string";
            auto hex_nib = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const size_t base = static_cast<size_t>(off) * 2;
            uint64_t bytes[4]{};
            for (size_t k = 0; k < 4; ++k) {
                const int hi = hex_nib(hex[base + k * 2]), lo = hex_nib(hex[base + k * 2 + 1]);
                if (hi < 0 || lo < 0) return path + ": " + op + " encountered non-hex character";
                bytes[k] = static_cast<uint64_t>((hi << 4) | lo);
            }
            const bool is_be = (op == "$hex_u32_be" || op == "$hex_i32_be");
            const uint32_t raw = static_cast<uint32_t>(is_be
                ? ((bytes[0] << 24) | (bytes[1] << 16) | (bytes[2] << 8) | bytes[3])
                : ((bytes[3] << 24) | (bytes[2] << 16) | (bytes[1] << 8) | bytes[0]));
            const JsonValue decoded = (op[5] == 'i') ? JsonValue(int64_t(static_cast<int32_t>(raw))) : JsonValue(uint64_t(raw));
            auto err = mismatch(decoded, rhs.as_array()[1], path + "." + op + "[" + std::to_string(off) + "]");
            if (!err.empty()) return err;
        } else if (op == "$hex_ascii") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 3 ||
                !rhs.as_array()[0].is_int() || !rhs.as_array()[1].is_int())
                return path + ": $hex_ascii requires hex string actual and [byte_offset, byte_len, expected_or_matcher] array";
            const int64_t off = rhs.as_array()[0].as_int();
            const int64_t len = rhs.as_array()[1].as_int();
            const auto &hex = actual.as_string();
            if (off < 0 || len < 0 || len > 4096 || (hex.size() & 1u) != 0 ||
                static_cast<size_t>(off + len) * 2 > hex.size())
                return path + ": $hex_ascii offset/length out of range for hex string";
            auto hex_nib = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            std::string decoded;
            decoded.reserve(static_cast<size_t>(len));
            const size_t base = static_cast<size_t>(off) * 2;
            for (size_t k = 0; k < static_cast<size_t>(len); ++k) {
                const int hi = hex_nib(hex[base + k * 2]), lo = hex_nib(hex[base + k * 2 + 1]);
                if (hi < 0 || lo < 0) return path + ": $hex_ascii encountered non-hex character";
                decoded.push_back(static_cast<char>((hi << 4) | lo));
            }
            auto err = mismatch(JsonValue(decoded), rhs.as_array()[2], path + ".$hex_ascii[" + std::to_string(off) + "]");
            if (!err.empty()) return err;
        } else if (op == "$hex_slice") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 3 ||
                !rhs.as_array()[0].is_int() || !rhs.as_array()[1].is_int())
                return path + ": $hex_slice requires hex string actual and [byte_offset, byte_len, expected_or_matcher] array";
            const int64_t off = rhs.as_array()[0].as_int();
            const int64_t len = rhs.as_array()[1].as_int();
            std::string na;
            na.reserve(actual.as_string().size());
            for (char c : actual.as_string()) {
                if (c == ' ' || c == '_') continue;
                if (c >= '0' && c <= '9') na.push_back(c);
                else if (c >= 'a' && c <= 'f') na.push_back(c);
                else if (c >= 'A' && c <= 'F') na.push_back(static_cast<char>(c - 'A' + 'a'));
                else return path + ": $hex_slice encountered non-hex character";
            }
            if (off < 0 || len < 0 || len > 4096 || (na.size() & 1u) != 0 ||
                static_cast<size_t>(off + len) * 2 > na.size())
                return path + ": $hex_slice offset/length out of range for hex string";
            const std::string sliced = na.substr(static_cast<size_t>(off) * 2, static_cast<size_t>(len) * 2);
            auto err = mismatch(JsonValue(sliced), rhs.as_array()[2],
                                path + ".$hex_slice[" + std::to_string(off) + ":" + std::to_string(len) + "]");
            if (!err.empty()) return err;
        } else if (op == "$hex_popcount") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 3 ||
                !rhs.as_array()[0].is_int() || !rhs.as_array()[1].is_int())
                return path + ": $hex_popcount requires hex string actual and [byte_offset, byte_len, expected_or_matcher] array";
            const int64_t off = rhs.as_array()[0].as_int();
            const int64_t len = rhs.as_array()[1].as_int();
            std::string na;
            na.reserve(actual.as_string().size());
            for (char c : actual.as_string()) {
                if (c == ' ' || c == '_') continue;
                if (c >= '0' && c <= '9') na.push_back(c);
                else if (c >= 'a' && c <= 'f') na.push_back(c);
                else if (c >= 'A' && c <= 'F') na.push_back(static_cast<char>(c - 'A' + 'a'));
                else return path + ": $hex_popcount encountered non-hex character";
            }
            if (off < 0 || len < 0 || len > 4096 || (na.size() & 1u) != 0 ||
                static_cast<size_t>(off + len) * 2 > na.size())
                return path + ": $hex_popcount offset/length out of range for hex string";
            static constexpr uint8_t kNibBits[16] = {0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};
            uint64_t bits = 0;
            const size_t start_nib = static_cast<size_t>(off) * 2;
            const size_t end_nib = start_nib + static_cast<size_t>(len) * 2;
            for (size_t k = start_nib; k < end_nib; ++k) {
                const char c = na[k];
                const int nib = (c <= '9') ? (c - '0') : (c - 'a' + 10);
                bits += kNibBits[nib];
            }
            auto err = mismatch(JsonValue(bits), rhs.as_array()[2],
                                path + ".$hex_popcount[" + std::to_string(off) + ":" + std::to_string(len) + "]");
            if (!err.empty()) return err;
        } else if (op == "$hex_sum_u8") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 3 ||
                !rhs.as_array()[0].is_int() || !rhs.as_array()[1].is_int())
                return path + ": $hex_sum_u8 requires hex string actual and [byte_offset, byte_len, expected_or_matcher] array";
            const int64_t off = rhs.as_array()[0].as_int();
            const int64_t len = rhs.as_array()[1].as_int();
            std::string na;
            na.reserve(actual.as_string().size());
            for (char c : actual.as_string()) {
                if (c == ' ' || c == '_') continue;
                if (c >= '0' && c <= '9') na.push_back(c);
                else if (c >= 'a' && c <= 'f') na.push_back(c);
                else if (c >= 'A' && c <= 'F') na.push_back(static_cast<char>(c - 'A' + 'a'));
                else return path + ": $hex_sum_u8 encountered non-hex character";
            }
            if (off < 0 || len < 0 || len > 4096 || (na.size() & 1u) != 0 ||
                static_cast<size_t>(off + len) * 2 > na.size())
                return path + ": $hex_sum_u8 offset/length out of range for hex string";
            uint64_t sum = 0;
            const size_t base = static_cast<size_t>(off) * 2;
            for (size_t k = 0; k < static_cast<size_t>(len); ++k) {
                const char c0 = na[base + k * 2], c1 = na[base + k * 2 + 1];
                const uint64_t hi = static_cast<uint64_t>((c0 <= '9') ? (c0 - '0') : (c0 - 'a' + 10));
                const uint64_t lo = static_cast<uint64_t>((c1 <= '9') ? (c1 - '0') : (c1 - 'a' + 10));
                sum += (hi << 4) | lo;
            }
            auto err = mismatch(JsonValue(sum), rhs.as_array()[2],
                                path + ".$hex_sum_u8[" + std::to_string(off) + ":" + std::to_string(len) + "]");
            if (!err.empty()) return err;
        } else if (op == "$hex_xor_u8") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 3 ||
                !rhs.as_array()[0].is_int() || !rhs.as_array()[1].is_int())
                return path + ": $hex_xor_u8 requires hex string actual and [byte_offset, byte_len, expected_or_matcher] array";
            const int64_t off = rhs.as_array()[0].as_int();
            const int64_t len = rhs.as_array()[1].as_int();
            std::string na;
            na.reserve(actual.as_string().size());
            for (char c : actual.as_string()) {
                if (c == ' ' || c == '_') continue;
                if (c >= '0' && c <= '9') na.push_back(c);
                else if (c >= 'a' && c <= 'f') na.push_back(c);
                else if (c >= 'A' && c <= 'F') na.push_back(static_cast<char>(c - 'A' + 'a'));
                else return path + ": $hex_xor_u8 encountered non-hex character";
            }
            if (off < 0 || len < 0 || len > 4096 || (na.size() & 1u) != 0 ||
                static_cast<size_t>(off + len) * 2 > na.size())
                return path + ": $hex_xor_u8 offset/length out of range for hex string";
            uint64_t xval = 0;
            const size_t base = static_cast<size_t>(off) * 2;
            for (size_t k = 0; k < static_cast<size_t>(len); ++k) {
                const char c0 = na[base + k * 2], c1 = na[base + k * 2 + 1];
                const uint64_t hi = static_cast<uint64_t>((c0 <= '9') ? (c0 - '0') : (c0 - 'a' + 10));
                const uint64_t lo = static_cast<uint64_t>((c1 <= '9') ? (c1 - '0') : (c1 - 'a' + 10));
                xval ^= (hi << 4) | lo;
            }
            auto err = mismatch(JsonValue(xval), rhs.as_array()[2],
                                path + ".$hex_xor_u8[" + std::to_string(off) + ":" + std::to_string(len) + "]");
            if (!err.empty()) return err;
        } else if (op == "$hex_any" || op == "$hex_not_any" || op == "$hex_contains_any" || op == "$hex_not_contains_any") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().empty())
                return path + ": " + op + " requires hex string actual and non-empty hex pattern array";
            auto norm_hex = [](const std::string &in, std::string &out) -> bool {
                out.clear(); out.reserve(in.size());
                for (char c : in) {
                    if (c == ' ' || c == '_') continue;
                    if (c >= '0' && c <= '9') out.push_back(c);
                    else if (c >= 'a' && c <= 'f') out.push_back(c);
                    else if (c >= 'A' && c <= 'F') out.push_back(static_cast<char>(c - 'A' + 'a'));
                    else return false;
                }
                return (out.size() & 1u) == 0;
            };
            std::string na;
            if (!norm_hex(actual.as_string(), na))
                return path + ": " + op + " requires valid even-length hex string";
            bool any_hit = false;
            for (const auto &pat_v : rhs.as_array()) {
                if (!pat_v.is_string()) return path + ": " + op + " elements must be hex strings";
                std::string ne;
                if (!norm_hex(pat_v.as_string(), ne) || ((op == "$hex_contains_any" || op == "$hex_not_contains_any") && ne.empty()))
                    return path + ": " + op + " requires valid even-length hex patterns";
                if (op == "$hex_any" || op == "$hex_not_any") {
                    if (na == ne) {
                        if (op == "$hex_not_any")
                            return path + ": $hex_not_any matched forbidden hex value " + json_canonical(pat_v);
                        any_hit = true;
                        break;
                    }
                } else {
                    for (size_t pos = 0; pos + ne.size() <= na.size(); pos += 2) {
                        if (na.compare(pos, ne.size(), ne) == 0) {
                            if (op == "$hex_not_contains_any")
                                return path + ": $hex_not_contains_any matched forbidden pattern " + json_canonical(pat_v);
                            any_hit = true;
                            break;
                        }
                    }
                    if (any_hit) break;
                }
            }
            if ((op == "$hex_any" || op == "$hex_contains_any") && !any_hit)
                return path + ": expected " + op + " matching " + json_canonical(rhs) + ", got " + na;
        } else if (op == "$hex_count") {
            if (!actual.is_string() || !rhs.is_array() || rhs.as_array().size() != 2 || !rhs.as_array()[0].is_string())
                return path + ": $hex_count requires hex string actual and [hex_pattern, expected_count_or_matcher] array";
            auto norm_hex = [](const std::string &in, std::string &out) -> bool {
                out.clear(); out.reserve(in.size());
                for (char c : in) {
                    if (c == ' ' || c == '_') continue;
                    if (c >= '0' && c <= '9') out.push_back(c);
                    else if (c >= 'a' && c <= 'f') out.push_back(c);
                    else if (c >= 'A' && c <= 'F') out.push_back(static_cast<char>(c - 'A' + 'a'));
                    else return false;
                }
                return (out.size() & 1u) == 0;
            };
            std::string na, ne;
            if (!norm_hex(actual.as_string(), na) || !norm_hex(rhs.as_array()[0].as_string(), ne) || ne.empty())
                return path + ": $hex_count requires valid even-length hex strings with non-empty pattern";
            uint64_t hits = 0;
            for (size_t pos = 0; pos + ne.size() <= na.size(); ) {
                if (na.compare(pos, ne.size(), ne) == 0) { ++hits; pos += ne.size(); }
                else pos += 2;
            }
            auto err = mismatch(JsonValue(hits), rhs.as_array()[1], path + ".$hex_count");
            if (!err.empty()) return err;
        } else if (op == "$keys_len") {
            if (!actual.is_object()) return path + ": $keys_len requires an object actual value";
            auto err = mismatch(JsonValue(static_cast<uint64_t>(actual.as_object().size())), rhs, path + ".$keys_len");
            if (!err.empty()) return err;
        } else if (op == "$len" || op == "$min_len" || op == "$max_len") {
            if (!rhs.is_int() || rhs.as_int() < 0)
                return path + ": " + op + " requires a non-negative integer";
            size_t got = 0;
            if (actual.is_array()) got = actual.as_array().size();
            else if (actual.is_string()) got = actual.as_string().size();
            else return path + ": " + op + " requires an array or string actual value";
            const int64_t g = static_cast<int64_t>(got), w = rhs.as_int();
            const bool ok = (op == "$len") ? (g == w) : (op == "$min_len") ? (g >= w) : (g <= w);
            if (!ok) return path + ": expected " + op + " " + std::to_string(w) + ", got " + std::to_string(got);
        } else if (op == "$len_between") {
            if (!rhs.is_array() || rhs.as_array().size() != 2 ||
                !rhs.as_array()[0].is_int() || !rhs.as_array()[1].is_int())
                return path + ": $len_between requires [lo, hi] non-negative int array";
            size_t got = 0;
            if (actual.is_array()) got = actual.as_array().size();
            else if (actual.is_string()) got = actual.as_string().size();
            else return path + ": $len_between requires an array or string actual value";
            const int64_t g = static_cast<int64_t>(got);
            const int64_t lo = rhs.as_array()[0].as_int(), hi = rhs.as_array()[1].as_int();
            if (lo < 0 || hi < lo) return path + ": $len_between requires 0 <= lo <= hi";
            if (g < lo || g > hi)
                return path + ": expected length in [" + std::to_string(lo) + ", " + std::to_string(hi) + "], got " + std::to_string(got);
        } else if (op == "$sum") {
            if (!actual.is_array()) return path + ": $sum requires a numeric array actual value";
            double total = 0.0;
            for (const auto &el : actual.as_array()) {
                if (!el.is_number()) return path + ": $sum requires all-numeric array elements";
                total += el.as_double();
            }
            auto err = mismatch(JsonValue(total), rhs, path + ".$sum");
            if (!err.empty()) return err;
        } else if (op == "$mean") {
            if (!actual.is_array() || actual.as_array().empty())
                return path + ": $mean requires a non-empty numeric array actual value";
            double total = 0.0;
            for (const auto &el : actual.as_array()) {
                if (!el.is_number()) return path + ": $mean requires all-numeric array elements";
                total += el.as_double();
            }
            auto err = mismatch(JsonValue(total / double(actual.as_array().size())), rhs, path + ".$mean");
            if (!err.empty()) return err;
        } else if (op == "$median" || op == "$p10" || op == "$p25" || op == "$p75" || op == "$p90" || op == "$p95") {
            if (!actual.is_array() || actual.as_array().empty())
                return path + ": " + op + " requires a non-empty numeric array actual value";
            std::vector<double> vals;
            vals.reserve(actual.as_array().size());
            for (const auto &el : actual.as_array()) {
                if (!el.is_number()) return path + ": " + op + " requires all-numeric array elements";
                vals.push_back(el.as_double());
            }
            std::sort(vals.begin(), vals.end());
            const size_t n = vals.size();
            const double q = (op == "$p10") ? 0.10 : (op == "$p25") ? 0.25 : (op == "$p75") ? 0.75 : (op == "$p90") ? 0.90 : 0.95;
            const double stat = (op == "$median")
                ? ((n & 1u) ? vals[n / 2] : 0.5 * (vals[n / 2 - 1] + vals[n / 2]))
                : vals[std::min(n - 1, static_cast<size_t>(std::floor(q * double(n - 1))))];
            auto err = mismatch(JsonValue(stat), rhs, path + "." + op);
            if (!err.empty()) return err;
        } else if (op == "$span") {
            if (!actual.is_array() || actual.as_array().empty())
                return path + ": $span requires a non-empty numeric array actual value";
            const auto &arr = actual.as_array();
            if (!arr[0].is_number()) return path + ": $span requires all-numeric array elements";
            double lo = arr[0].as_double(), hi = lo;
            for (size_t i = 1; i < arr.size(); ++i) {
                if (!arr[i].is_number()) return path + ": $span requires all-numeric array elements";
                const double v = arr[i].as_double();
                if (v < lo) lo = v;
                if (v > hi) hi = v;
            }
            auto err = mismatch(JsonValue(hi - lo), rhs, path + ".$span");
            if (!err.empty()) return err;
        } else if (op == "$stddev" || op == "$variance") {
            if (!actual.is_array() || actual.as_array().empty())
                return path + ": " + op + " requires a non-empty numeric array actual value";
            const auto &arr = actual.as_array();
            double sum = 0.0;
            for (const auto &el : arr) {
                if (!el.is_number()) return path + ": " + op + " requires all-numeric array elements";
                sum += el.as_double();
            }
            const double mu = sum / double(arr.size());
            double var = 0.0;
            for (const auto &el : arr) {
                const double d = el.as_double() - mu;
                var += d * d;
            }
            const double pop_var = var / double(arr.size());
            auto err = mismatch(JsonValue(op == "$variance" ? pop_var : std::sqrt(pop_var)), rhs, path + "." + op);
            if (!err.empty()) return err;
        } else if (op == "$min" || op == "$max") {
            if (!actual.is_array() || actual.as_array().empty())
                return path + ": " + op + " requires a non-empty numeric array actual value";
            const auto &arr = actual.as_array();
            if (!arr[0].is_number()) return path + ": " + op + " requires all-numeric array elements";
            double best = arr[0].as_double();
            for (size_t i = 1; i < arr.size(); ++i) {
                if (!arr[i].is_number()) return path + ": " + op + " requires all-numeric array elements";
                const double v = arr[i].as_double();
                if (op == "$min" ? (v < best) : (v > best)) best = v;
            }
            auto err = mismatch(JsonValue(best), rhs, path + "." + op);
            if (!err.empty()) return err;
        } else if (op == "$is_empty") {
            if (!rhs.is_bool()) return path + ": $is_empty requires a boolean";
            bool emp = false;
            if (actual.is_array()) emp = actual.as_array().empty();
            else if (actual.is_string()) emp = actual.as_string().empty();
            else if (actual.is_object()) emp = actual.as_object().empty();
            else return path + ": $is_empty requires an array, string, or object actual value";
            if (emp != rhs.as_bool())
                return path + ": expected $is_empty=" + std::string(rhs.as_bool() ? "true" : "false") +
                       ", got " + std::string(emp ? "empty" : "non-empty");
        } else if (op == "$exists") {
            if (!rhs.is_bool()) return path + ": $exists requires a boolean";
            if (!rhs.as_bool()) return path + ": expected field to be absent";
        } else if (op == "$type") {
            if (!rhs.is_string()) return path + ": $type requires a type name string";
            const auto &want = rhs.as_string();
            bool ok = false;
            if (want == "null") ok = actual.is_null();
            else if (want == "bool") ok = actual.is_bool();
            else if (want == "int") ok = actual.is_int();
            else if (want == "number") ok = actual.is_number();
            else if (want == "string") ok = actual.is_string();
            else if (want == "array") ok = actual.is_array();
            else if (want == "object") ok = actual.is_object();
            else return path + ": unknown $type '" + want + "'";
            if (!ok) return path + ": expected JSON type " + want + ", got " + json_canonical(actual);
        } else if (op == "$every") {
            if (!actual.is_array()) return path + ": $every requires an array actual value";
            const auto &arr = actual.as_array();
            for (size_t i = 0; i < arr.size(); ++i) {
                auto err = mismatch(arr[i], rhs, path + "[" + std::to_string(i) + "]");
                if (!err.empty()) return err;
            }
        } else if (op == "$some") {
            if (!actual.is_array()) return path + ": $some requires an array actual value";
            const auto &arr = actual.as_array();
            bool matched = false;
            for (size_t i = 0; i < arr.size(); ++i) {
                if (mismatch(arr[i], rhs, path + "[" + std::to_string(i) + "]").empty()) {
                    matched = true;
                    break;
                }
            }
            if (!matched) return path + ": no element matched $some " + json_canonical(rhs);
        } else if (op == "$none") {
            if (!actual.is_array()) return path + ": $none requires an array actual value";
            const auto &arr = actual.as_array();
            for (size_t i = 0; i < arr.size(); ++i) {
                if (mismatch(arr[i], rhs, path + "[" + std::to_string(i) + "]").empty())
                    return path + "[" + std::to_string(i) + "]: element unexpectedly matched $none " + json_canonical(rhs);
            }
        } else if (op == "$count") {
            if (!actual.is_array() || !rhs.is_array() || rhs.as_array().size() != 2)
                return path + ": $count requires array actual and [element_matcher, expected_count_or_matcher] array";
            uint64_t hits = 0;
            const auto &arr = actual.as_array();
            for (size_t i = 0; i < arr.size(); ++i) {
                if (mismatch(arr[i], rhs.as_array()[0], path + "[" + std::to_string(i) + "]").empty()) ++hits;
            }
            auto err = mismatch(JsonValue(hits), rhs.as_array()[1], path + ".$count");
            if (!err.empty()) return err;
        } else if (op == "$not") {
            if (mismatch(actual, rhs, path).empty())
                return path + ": expected value not to match " + json_canonical(rhs);
        } else if (op == "$any") {
            if (!rhs.is_array() || rhs.as_array().empty())
                return path + ": $any requires a non-empty array of matchers";
            bool matched = false;
            for (const auto &cand : rhs.as_array()) {
                if (mismatch(actual, cand, path).empty()) { matched = true; break; }
            }
            if (!matched) return path + ": value matched none of $any " + json_canonical(rhs);
        } else if (op == "$all") {
            if (!rhs.is_array() || rhs.as_array().empty())
                return path + ": $all requires a non-empty array of matchers";
            for (const auto &cand : rhs.as_array()) {
                auto err = mismatch(actual, cand, path);
                if (!err.empty()) return err;
            }
        } else if (op == "$in" || op == "$not_in") {
            if (!rhs.is_array()) return path + ": " + op + " requires an array of values";
            const auto needle = json_canonical(actual);
            bool found = false;
            for (const auto &cand : rhs.as_array()) {
                if (json_canonical(cand) == needle) { found = true; break; }
            }
            if (op == "$in" && !found)
                return path + ": expected value in " + json_canonical(rhs) + ", got " + needle;
            if (op == "$not_in" && found)
                return path + ": expected value not in " + json_canonical(rhs) + ", got " + needle;
        } else if (op == "$divisible_by") {
            if (!actual.is_int() || !rhs.is_int() || rhs.as_int() == 0)
                return path + ": $divisible_by requires integer actual and nonzero integer divisor";
            if ((actual.as_int() % rhs.as_int()) != 0)
                return path + ": expected " + json_canonical(actual) + " divisible by " + json_canonical(rhs);
        } else if (op == "$unique") {
            if (!actual.is_array() || !rhs.is_bool())
                return path + ": $unique requires an array actual value and boolean";
            if (rhs.as_bool()) {
                std::set<std::string> seen;
                for (size_t i = 0; i < actual.as_array().size(); ++i) {
                    const auto key = json_canonical(actual.as_array()[i]);
                    if (!seen.insert(key).second)
                        return path + "[" + std::to_string(i) + "]: duplicate element " + key + " violates $unique";
                }
            }
        } else if (op == "$sorted") {
            if (!actual.is_array() || !rhs.is_string() ||
                (rhs.as_string() != "asc" && rhs.as_string() != "desc"))
                return path + ": $sorted requires an array actual value and \"asc\" or \"desc\"";
            const bool asc = (rhs.as_string() == "asc");
            const auto &arr = actual.as_array();
            if (arr.size() >= 2) {
                const bool all_num = std::all_of(arr.begin(), arr.end(), [](const JsonValue &v) { return v.is_number(); });
                const bool all_str = !all_num && std::all_of(arr.begin(), arr.end(), [](const JsonValue &v) { return v.is_string(); });
                if (!all_num && !all_str)
                    return path + ": $sorted requires all-numeric or all-string elements";
                for (size_t i = 1; i < arr.size(); ++i) {
                    const bool ok = all_num
                        ? (asc ? (arr[i - 1].as_double() <= arr[i].as_double()) : (arr[i - 1].as_double() >= arr[i].as_double()))
                        : (asc ? (arr[i - 1].as_string() <= arr[i].as_string()) : (arr[i - 1].as_string() >= arr[i].as_string()));
                    if (!ok)
                        return path + "[" + std::to_string(i) + "]: array not sorted " + rhs.as_string();
                }
            }
        } else {
            return path + ": unknown matcher operator " + op;
        }
    }
    return {};
}

// Only listed object fields are assertions. Objects whose keys all start
// with '$' act as tolerance/predicate matchers ($gte, $lte, $gt, $lt, $ne,
// $contains, $in). Arrays describe the exact set of observations, in order.
// A missing field never matches even JSON null.
inline std::string mismatch(const JsonValue &actual, const JsonValue &expected, const std::string &path) {
    if (is_matcher_object(expected)) {
        return mismatch_matcher(actual, expected, path);
    }
    if (expected.is_object() && actual.is_object()) {
        for (const auto &[key, value] : expected.as_object()) {
            const auto field = path + "." + key;
            if (!actual.has(key)) {
                if (is_matcher_object(value) && value.has("$exists")) {
                    const auto &ex = value.at("$exists");
                    if (!ex.is_bool()) return field + ": $exists requires a boolean";
                    if (!ex.as_bool()) {
                        if (value.as_object().size() > 1)
                            return field + ": $exists:false cannot be combined with value matchers";
                        continue;
                    }
                    return field + ": expected field to exist";
                }
                return field + " is missing";
            }
            auto error = mismatch(actual.at(key), value, field);
            if (!error.empty()) return error;
        }
        return {};
    }
    if (expected.is_array() && actual.is_array()) {
        const auto &a = actual.as_array(), &e = expected.as_array();
        if (a.size() != e.size())
            return path + ": expected " + std::to_string(e.size()) + " entries, got " + std::to_string(a.size());
        for (size_t i = 0; i < a.size(); ++i) {
            auto error = mismatch(a[i], e[i], path + "[" + std::to_string(i) + "]");
            if (!error.empty()) return error;
        }
        return {};
    }
    if (actual.data.index() != expected.data.index()) return path + ": wrong JSON type";
    if (json_canonical(actual) == json_canonical(expected)) return {};
    return path + ": expected " + json_canonical(expected) + ", got " + json_canonical(actual);
}

inline JsonValue run_case(const JsonValue &item, uint64_t repeat = 1, uint64_t case_max_ms = 0, uint64_t retries = 0) {
    const auto start = Clock::now();
    JsonValue result;
    result["name"] = item.at("name");
    JsonValue::Array errors;
    bool deterministic = true;
    uint64_t attempts = 0;
    try {
        std::vector<const char *> argv{"boothush", "--machine", "custom"};
        for (const auto &arg : item.at("argv").as_array()) argv.push_back(arg.as_string().c_str());
        const auto wanted = item.at("exit_code").as_int(0);
        const uint64_t max_attempts = (repeat == 1) ? (1 + retries) : 1;
        for (uint64_t att = 0; att < max_attempts; ++att) {
            ++attempts;
            errors.clear();
            int first_code = 0;
            std::string first_canonical;
            for (uint64_t r = 0; r < repeat; ++r) {
                Capture capture;
                const int code = boothush_custom_board_cli(static_cast<int>(argv.size()), argv.data());
                std::string error;
                JsonValue manifest;
                const bool parsed = parse_json(capture.stream.str(), manifest, error);
                if (r == 0) {
                    first_code = code;
                    result["exit_code"] = code;
                    if (code != wanted)
                        errors.emplace_back("expected exit code " + std::to_string(wanted) + ", got " + std::to_string(code));
                    if (!parsed) {
                        errors.emplace_back("invalid board JSON: " + error);
                        break;
                    }
                    result["status"] = manifest.at("status");
                    first_canonical = json_canonical(manifest);
                    error = mismatch(manifest, item.at("expect"), "manifest");
                    if (!error.empty()) errors.emplace_back(std::move(error));
                    if (!errors.empty() && manifest.has("error")) errors.push_back(manifest.at("error"));
                } else {
                    if (code != first_code) {
                        deterministic = false;
                        errors.emplace_back("non-deterministic exit code on repeat " + std::to_string(r + 1) +
                                            "/" + std::to_string(repeat) + ": got " + std::to_string(code) +
                                            ", first was " + std::to_string(first_code));
                        break;
                    }
                    if (!parsed || json_canonical(manifest) != first_canonical) {
                        deterministic = false;
                        errors.emplace_back("non-deterministic manifest on repeat " + std::to_string(r + 1) +
                                            "/" + std::to_string(repeat));
                        break;
                    }
                }
            }
            if (errors.empty()) break;
        }
    } catch (const std::exception &e) {
        errors.emplace_back(e.what());
    }
    const double case_ms = elapsed_ms(start);
    if (case_max_ms && case_ms > static_cast<double>(case_max_ms)) {
        std::ostringstream ss;
        ss << std::fixed << std::setprecision(2) << "elapsed_ms " << case_ms << " > case_max_ms " << case_max_ms;
        errors.emplace_back(ss.str());
    }
    if (repeat > 1) {
        result["repeats"] = repeat;
        result["deterministic"] = deterministic;
    }
    if (retries > 0) {
        result["attempts"] = attempts;
        if (attempts > 1 && errors.empty()) result["flaky"] = true;
    }
    result["elapsed_ms"] = case_ms;
    result["passed"] = errors.empty();
    result["errors"] = std::move(errors);
    return result;
}

inline std::string xml_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
        case '&':  out += "&amp;"; break;
        case '<':  out += "&lt;"; break;
        case '>':  out += "&gt;"; break;
        case '"':  out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        default:   out.push_back(c); break;
        }
    }
    return out;
}

inline std::string format_junit_xml(const JsonValue &report, const std::string &suite_name = "boothush.verify_suite") {
    const auto &cases = report.at("cases").as_array();
    const uint64_t total = cases.size();
    const uint64_t failures = report.at("failed").as_u64(0);
    const uint64_t skipped = report.at("skipped").as_u64(0);
    const double total_sec = report.at("elapsed_ms").as_double(0.0) / 1000.0;
    std::ostringstream xml;
    xml << std::fixed << std::setprecision(6);
    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    xml << "<testsuite name=\"" << xml_escape(suite_name) << "\" tests=\"" << total
        << "\" failures=\"" << failures << "\" skipped=\"" << skipped
        << "\" time=\"" << total_sec << "\">\n";
    for (const auto &c : cases) {
        const double sec = c.at("elapsed_ms").as_double(0.0) / 1000.0;
        xml << "  <testcase name=\"" << xml_escape(c.at("name").as_string()) << "\"";
        if (c.has("tags") && c.at("tags").is_array() && !c.at("tags").as_array().empty()) {
            xml << " classname=\"" << xml_escape(c.at("tags").as_array()[0].as_string()) << "\"";
        }
        xml << " time=\"" << sec << "\"";
        if (c.at("skipped").as_bool(false)) {
            xml << "><skipped/></testcase>\n";
        } else if (!c.at("passed").as_bool(false)) {
            std::string joined;
            for (const auto &e : c.at("errors").as_array()) {
                if (!joined.empty()) joined += "; ";
                joined += e.is_string() ? e.as_string() : json_canonical(e);
            }
            xml << "><failure message=\"" << xml_escape(joined.empty() ? "failed" : joined)
                << "\"/></testcase>\n";
        } else {
            xml << "/>\n";
        }
    }
    xml << "</testsuite>\n";
    return xml.str();
}

inline std::string format_summary_md(const JsonValue &report) {
    std::ostringstream md;
    md << std::fixed << std::setprecision(2);
    md << "# BootHush Verification Summary\n\n";
    md << "- **Status**: `" << report.at("status").as_string() << "`\n";
    md << "- **Passed**: " << report.at("passed").as_u64(0)
       << " | **Failed**: " << report.at("failed").as_u64(0)
       << " | **Skipped**: " << report.at("skipped").as_u64(0);
    if (report.has("summary") && report.at("summary").is_object() && report.at("summary").has("pass_rate")) {
        md << " | **Pass Rate**: " << (report.at("summary").at("pass_rate").as_double(1.0) * 100.0) << "%";
    }
    md << "\n";
    md << "- **Elapsed**: " << report.at("elapsed_ms").as_double(0.0) << " ms";
    if (report.has("summary") && report.at("summary").is_object()) {
        const auto &sm = report.at("summary");
        md << " (speedup `" << sm.at("speedup").as_double(1.0) << "x`";
        if (sm.has("mean_ms") && sm.has("p95_ms")) {
            md << ", mean `" << sm.at("mean_ms").as_double(0.0)
               << " ms`, p95 `" << sm.at("p95_ms").as_double(0.0) << " ms`";
            if (sm.has("stddev_ms")) {
                md << ", stddev `" << sm.at("stddev_ms").as_double(0.0) << " ms`";
            }
            if (sm.has("iqr_ms")) {
                md << ", iqr `" << sm.at("iqr_ms").as_double(0.0) << " ms`";
            }
        }
        md << ")";
    }
    md << "\n";
    if (report.has("budget") && report.at("budget").is_object()) {
        const auto &b = report.at("budget");
        if (b.has("max_elapsed_ms")) {
            md << "- **Wall Budget**: " << b.at("actual_elapsed_ms").as_double(0.0)
               << " / " << b.at("max_elapsed_ms").as_u64(0) << " ms (`"
               << (b.at("actual_elapsed_ms").as_double(0.0) <= double(b.at("max_elapsed_ms").as_u64(0)) ? "ok" : "exceeded") << "`)\n";
        }
        if (b.has("max_total_case_ms")) {
            md << "- **CPU Work Budget**: " << b.at("actual_total_case_ms").as_double(0.0)
               << " / " << b.at("max_total_case_ms").as_u64(0) << " ms (`"
               << (b.at("actual_total_case_ms").as_double(0.0) <= double(b.at("max_total_case_ms").as_u64(0)) ? "ok" : "exceeded") << "`)\n";
        }
        if (b.has("max_case_p95_ms")) {
            md << "- **Case p95 Budget**: " << b.at("actual_case_p95_ms").as_double(0.0)
               << " / " << b.at("max_case_p95_ms").as_u64(0) << " ms (`"
               << (b.at("actual_case_p95_ms").as_double(0.0) <= double(b.at("max_case_p95_ms").as_u64(0)) ? "ok" : "exceeded") << "`)\n";
        }
        if (b.has("max_mean_case_ms")) {
            md << "- **Case Mean Budget**: " << b.at("actual_mean_case_ms").as_double(0.0)
               << " / " << b.at("max_mean_case_ms").as_u64(0) << " ms (`"
               << (b.at("actual_mean_case_ms").as_double(0.0) <= double(b.at("max_mean_case_ms").as_u64(0)) ? "ok" : "exceeded") << "`)\n";
        }
        if (b.has("max_case_median_ms")) {
            md << "- **Case Median Budget**: " << b.at("actual_case_median_ms").as_double(0.0)
               << " / " << b.at("max_case_median_ms").as_u64(0) << " ms (`"
               << (b.at("actual_case_median_ms").as_double(0.0) <= double(b.at("max_case_median_ms").as_u64(0)) ? "ok" : "exceeded") << "`)\n";
        }
        if (b.has("max_case_stddev_ms")) {
            md << "- **Case Stddev Budget**: " << b.at("actual_case_stddev_ms").as_double(0.0)
               << " / " << b.at("max_case_stddev_ms").as_double(0.0) << " ms (`"
               << (b.at("actual_case_stddev_ms").as_double(0.0) <= b.at("max_case_stddev_ms").as_double(0.0) + 1e-9 ? "ok" : "exceeded") << "`)\n";
        }
        if (b.has("max_case_iqr_ms")) {
            md << "- **Case IQR Budget**: " << b.at("actual_case_iqr_ms").as_double(0.0)
               << " / " << b.at("max_case_iqr_ms").as_double(0.0) << " ms (`"
               << (b.at("actual_case_iqr_ms").as_double(0.0) <= b.at("max_case_iqr_ms").as_double(0.0) + 1e-9 ? "ok" : "exceeded") << "`)\n";
        }
        if (b.has("min_speedup")) {
            md << "- **Parallel Speedup Budget**: " << b.at("actual_speedup").as_double(0.0)
               << "x / >= " << b.at("min_speedup").as_double(0.0) << "x (`"
               << (b.at("actual_speedup").as_double(0.0) >= b.at("min_speedup").as_double(0.0) - 1e-9 ? "ok" : "below target") << "`)\n";
        }
    }
    if (report.has("baseline") && report.at("baseline").is_object()) {
        const auto &bl = report.at("baseline");
        md << "- **Baseline Diff**: regressions=" << bl.at("regressions").as_array().size()
           << ", fixed=" << bl.at("fixed").as_array().size()
           << ", slowdowns=" << bl.at("slowdowns").as_array().size() << "\n";
    }
    if (report.has("summary") && report.at("summary").is_object() &&
        report.at("summary").has("by_tag") && report.at("summary").at("by_tag").is_object()) {
        md << "\n| Tag | Passed | Failed | Skipped | Total (ms) |\n";
        md << "| --- | ---: | ---: | ---: | ---: |\n";
        for (const auto &[tg, stats] : report.at("summary").at("by_tag").as_object()) {
            md << "| `" << tg << "` | " << stats.at("passed").as_u64(0)
               << " | " << stats.at("failed").as_u64(0)
               << " | " << stats.at("skipped").as_u64(0)
               << " | " << stats.at("total_ms").as_double(0.0) << " |\n";
        }
    }
    if (report.has("summary") && report.at("summary").is_object() &&
        report.at("summary").has("slowest_cases") && report.at("summary").at("slowest_cases").is_array() &&
        !report.at("summary").at("slowest_cases").as_array().empty()) {
        md << "\n## Slowest Cases\n\n";
        md << "| Rank | Case | Elapsed (ms) |\n";
        md << "| ---: | --- | ---: |\n";
        size_t rank = 1;
        for (const auto &sc : report.at("summary").at("slowest_cases").as_array()) {
            md << "| " << rank++ << " | `" << sc.at("name").as_string() << "` | "
               << sc.at("elapsed_ms").as_double(0.0) << " |\n";
        }
    }
    md << "\n| Case | Status | Elapsed (ms) | Notes |\n";
    md << "| --- | --- | ---: | --- |\n";
    for (const auto &c : report.at("cases").as_array()) {
        const std::string st = c.at("skipped").as_bool(false) ? "SKIP"
                             : (c.at("passed").as_bool(false) ? "PASS" : "FAIL");
        std::string notes;
        if (c.has("errors") && c.at("errors").is_array()) {
            for (const auto &e : c.at("errors").as_array()) {
                if (!notes.empty()) notes += "; ";
                notes += e.is_string() ? e.as_string() : json_canonical(e);
            }
        }
        for (char &ch : notes) if (ch == '|' || ch == '\n' || ch == '\r') ch = ' ';
        md << "| `" << c.at("name").as_string() << "` | " << st << " | "
           << c.at("elapsed_ms").as_double(0.0) << " | " << notes << " |\n";
    }
    return md.str();
}

inline std::string format_csv(const JsonValue &report) {
    std::ostringstream csv;
    csv << std::fixed << std::setprecision(4);
    csv << "name,status,passed,skipped,exit_code,elapsed_ms,tags\n";
    auto csv_clean = [](std::string s) {
        for (char &ch : s) if (ch == ',' || ch == '"' || ch == '\n' || ch == '\r') ch = '_';
        return s;
    };
    for (const auto &c : report.at("cases").as_array()) {
        std::string tags_joined;
        if (c.has("tags") && c.at("tags").is_array()) {
            for (const auto &t : c.at("tags").as_array()) {
                if (!tags_joined.empty()) tags_joined += ';';
                tags_joined += csv_clean(t.as_string());
            }
        }
        csv << csv_clean(c.at("name").as_string()) << ','
            << csv_clean(c.at("status").as_string()) << ','
            << (c.at("passed").as_bool(false) ? 1 : 0) << ','
            << (c.at("skipped").as_bool(false) ? 1 : 0) << ','
            << c.at("exit_code").as_int(0) << ','
            << c.at("elapsed_ms").as_double(0.0) << ','
            << tags_joined << '\n';
    }
    return csv.str();
}

inline int run(int argc, const char *const *argv) {
    static constexpr const char *kUsage =
        "usage: --verify-suite FILE [--jobs N] [--filter SUBSTR] [--name-glob PAT] [--exclude SUBSTR] [--exclude-glob PAT] [--tag TAG] [--tag-any TAG] [--exclude-tag TAG] [--only-failed REPORT.json] [--sort-cases name|reverse|baseline-slowest|baseline-fastest | --shuffle SEED] [--shard K/N] [--offset N] [--limit N] [--repeat N | --retries N [--fail-on-flaky | --max-flaky N]] [--fail-fast | --max-failures N] [--min-passed N] [--min-executed N] [--min-pass-rate R] [--max-skipped N] [--max-elapsed-ms MS] [--max-total-case-ms MS] [--max-case-p95-ms MS] [--max-mean-case-ms MS] [--max-case-median-ms MS] [--max-case-stddev-ms MS] [--max-case-iqr-ms MS] [--min-speedup R] [--case-max-ms MS] [--slowest N] [--list] [--baseline FILE [--max-slowdown R] [--max-baseline-slowdowns N] [--max-baseline-elapsed-ratio R] [--max-baseline-elapsed-delta-ms MS] [--fail-on-regressions]] [--report FILE] [--junit FILE [--junit-suite-name NAME]] [--summary-md FILE] [--csv FILE]";
    if (argc < 3 || std::string_view(argv[1]) != "--verify-suite")
        throw std::invalid_argument(kUsage);
    const std::string suite_file = argv[2];
    bool jobs_override = false, repeat_override = false, retries_override = false, max_flaky_override = false, max_fail_override = false, min_passed_override = false, min_executed_override = false, min_pass_rate_override = false, max_skipped_override = false, offset_override = false, limit_override = false, shard_override = false, shuffle_override = false, budget_override = false, total_case_budget_override = false, p95_budget_override = false, mean_budget_override = false, median_budget_override = false, stddev_budget_override = false, iqr_budget_override = false, case_budget_override = false, slowest_override = false, max_base_slowdowns_override = false, max_base_delta_override = false;
    uint64_t jobs_val = 0, repeat_val = 1, retries_val = 0, max_flaky = 0, max_failures = 0, min_passed = 0, min_executed = 0, max_skipped = 0, offset_val = 0, limit_val = 0, shard_idx = 0, shard_total = 0, shuffle_seed = 0, max_elapsed_ms = 0, max_total_case_ms = 0, max_case_p95_ms = 0, max_mean_case_ms = 0, max_case_median_ms = 0, case_max_ms = 0, slowest_n = 0, max_baseline_slowdowns = 0, max_baseline_elapsed_delta_ms = 0;
    double max_slowdown = 0.0, max_baseline_elapsed_ratio = 0.0, min_speedup = 0.0, min_pass_rate = 0.0, max_case_stddev_ms = 0.0, max_case_iqr_ms = 0.0;
    std::string filter_substr, name_glob, exclude_substr, exclude_glob, only_failed_path, sort_cases;
    std::vector<std::string> required_tags, any_tags, excluded_tags;
    bool fail_fast = false, fail_on_flaky = false, fail_on_regressions = false, list_only = false;
    std::string baseline_path, report_path, junit_path, junit_suite_name, summary_md_path, csv_path;
    for (int i = 3; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--jobs" && i + 1 < argc && !jobs_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), jobs_val);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || jobs_val < 1 || jobs_val > 32)
                throw std::invalid_argument("--jobs must be an integer in 1..32");
            jobs_override = true;
        } else if (arg == "--repeat" && i + 1 < argc && !repeat_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), repeat_val);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || repeat_val < 1 || repeat_val > 16)
                throw std::invalid_argument("--repeat must be an integer in 1..16");
            repeat_override = true;
        } else if (arg == "--retries" && i + 1 < argc && !retries_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), retries_val);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || retries_val < 1 || retries_val > 3)
                throw std::invalid_argument("--retries must be an integer in 1..3");
            retries_override = true;
        } else if (arg == "--max-flaky" && i + 1 < argc && !max_flaky_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), max_flaky);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || max_flaky > 1024)
                throw std::invalid_argument("--max-flaky must be an integer in 0..1024");
            max_flaky_override = true;
        } else if (arg == "--max-failures" && i + 1 < argc && !max_fail_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), max_failures);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || max_failures < 1 || max_failures > 1024)
                throw std::invalid_argument("--max-failures must be an integer in 1..1024");
            max_fail_override = true;
        } else if (arg == "--min-passed" && i + 1 < argc && !min_passed_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), min_passed);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || min_passed < 1 || min_passed > 1024)
                throw std::invalid_argument("--min-passed must be an integer in 1..1024");
            min_passed_override = true;
        } else if (arg == "--min-executed" && i + 1 < argc && !min_executed_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), min_executed);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || min_executed < 1 || min_executed > 1024)
                throw std::invalid_argument("--min-executed must be an integer in 1..1024");
            min_executed_override = true;
        } else if (arg == "--min-pass-rate" && i + 1 < argc && !min_pass_rate_override) {
            const std::string s(argv[++i]);
            try {
                size_t pos = 0;
                min_pass_rate = std::stod(s, &pos);
                if (pos != s.size() || !std::isfinite(min_pass_rate) || min_pass_rate < 0.0 || min_pass_rate > 1.0)
                    throw std::invalid_argument("");
            } catch (...) {
                throw std::invalid_argument("--min-pass-rate must be a finite number in 0.0..1.0");
            }
            min_pass_rate_override = true;
        } else if (arg == "--max-skipped" && i + 1 < argc && !max_skipped_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), max_skipped);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || max_skipped > 1024)
                throw std::invalid_argument("--max-skipped must be an integer in 0..1024");
            max_skipped_override = true;
        } else if (arg == "--offset" && i + 1 < argc && !offset_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), offset_val);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || offset_val > 1024)
                throw std::invalid_argument("--offset must be an integer in 0..1024");
            offset_override = true;
        } else if (arg == "--limit" && i + 1 < argc && !limit_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), limit_val);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || limit_val < 1 || limit_val > 1024)
                throw std::invalid_argument("--limit must be an integer in 1..1024");
            limit_override = true;
        } else if (arg == "--max-elapsed-ms" && i + 1 < argc && !budget_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), max_elapsed_ms);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || max_elapsed_ms < 1 || max_elapsed_ms > 3600000)
                throw std::invalid_argument("--max-elapsed-ms must be an integer in 1..3600000");
            budget_override = true;
        } else if (arg == "--max-total-case-ms" && i + 1 < argc && !total_case_budget_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), max_total_case_ms);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || max_total_case_ms < 1 || max_total_case_ms > 3600000)
                throw std::invalid_argument("--max-total-case-ms must be an integer in 1..3600000");
            total_case_budget_override = true;
        } else if (arg == "--max-case-p95-ms" && i + 1 < argc && !p95_budget_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), max_case_p95_ms);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || max_case_p95_ms < 1 || max_case_p95_ms > 3600000)
                throw std::invalid_argument("--max-case-p95-ms must be an integer in 1..3600000");
            p95_budget_override = true;
        } else if (arg == "--max-mean-case-ms" && i + 1 < argc && !mean_budget_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), max_mean_case_ms);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || max_mean_case_ms < 1 || max_mean_case_ms > 3600000)
                throw std::invalid_argument("--max-mean-case-ms must be an integer in 1..3600000");
            mean_budget_override = true;
        } else if (arg == "--max-case-median-ms" && i + 1 < argc && !median_budget_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), max_case_median_ms);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || max_case_median_ms < 1 || max_case_median_ms > 3600000)
                throw std::invalid_argument("--max-case-median-ms must be an integer in 1..3600000");
            median_budget_override = true;
        } else if (arg == "--max-case-stddev-ms" && i + 1 < argc && !stddev_budget_override) {
            const std::string s(argv[++i]);
            try {
                size_t pos = 0;
                max_case_stddev_ms = std::stod(s, &pos);
                if (pos != s.size() || !std::isfinite(max_case_stddev_ms) || max_case_stddev_ms < 0.0 || max_case_stddev_ms > 3600000.0)
                    throw std::invalid_argument("");
            } catch (...) {
                throw std::invalid_argument("--max-case-stddev-ms must be a finite number in 0.0..3600000.0");
            }
            stddev_budget_override = true;
        } else if (arg == "--max-case-iqr-ms" && i + 1 < argc && !iqr_budget_override) {
            const std::string s(argv[++i]);
            try {
                size_t pos = 0;
                max_case_iqr_ms = std::stod(s, &pos);
                if (pos != s.size() || !std::isfinite(max_case_iqr_ms) || max_case_iqr_ms < 0.0 || max_case_iqr_ms > 3600000.0)
                    throw std::invalid_argument("");
            } catch (...) {
                throw std::invalid_argument("--max-case-iqr-ms must be a finite number in 0.0..3600000.0");
            }
            iqr_budget_override = true;
        } else if (arg == "--min-speedup" && i + 1 < argc && min_speedup == 0.0) {
            const std::string s(argv[++i]);
            try {
                size_t pos = 0;
                min_speedup = std::stod(s, &pos);
                if (pos != s.size() || !std::isfinite(min_speedup) || min_speedup < 0.1 || min_speedup > 64.0)
                    throw std::invalid_argument("");
            } catch (...) {
                throw std::invalid_argument("--min-speedup must be a finite number in 0.1..64.0");
            }
        } else if (arg == "--case-max-ms" && i + 1 < argc && !case_budget_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), case_max_ms);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || case_max_ms < 1 || case_max_ms > 3600000)
                throw std::invalid_argument("--case-max-ms must be an integer in 1..3600000");
            case_budget_override = true;
        } else if (arg == "--filter" && i + 1 < argc && filter_substr.empty()) {
            filter_substr = argv[++i];
            if (filter_substr.empty()) throw std::invalid_argument("--filter requires a nonempty substring");
        } else if (arg == "--name-glob" && i + 1 < argc && name_glob.empty()) {
            name_glob = argv[++i];
            if (name_glob.empty() || std::string_view(name_glob).starts_with("--"))
                throw std::invalid_argument("--name-glob requires a nonempty wildcard pattern");
        } else if (arg == "--exclude" && i + 1 < argc && exclude_substr.empty()) {
            exclude_substr = argv[++i];
            if (exclude_substr.empty()) throw std::invalid_argument("--exclude requires a nonempty substring");
        } else if (arg == "--exclude-glob" && i + 1 < argc && exclude_glob.empty()) {
            exclude_glob = argv[++i];
            if (exclude_glob.empty() || std::string_view(exclude_glob).starts_with("--"))
                throw std::invalid_argument("--exclude-glob requires a nonempty wildcard pattern");
        } else if (arg == "--tag" && i + 1 < argc) {
            std::string t = argv[++i];
            if (t.empty() || std::string_view(t).starts_with("--") || required_tags.size() >= 16)
                throw std::invalid_argument("--tag requires a nonempty tag name (at most 16)");
            required_tags.push_back(std::move(t));
        } else if (arg == "--tag-any" && i + 1 < argc) {
            std::string t = argv[++i];
            if (t.empty() || std::string_view(t).starts_with("--") || any_tags.size() >= 16)
                throw std::invalid_argument("--tag-any requires a nonempty tag name (at most 16)");
            any_tags.push_back(std::move(t));
        } else if (arg == "--exclude-tag" && i + 1 < argc) {
            std::string t = argv[++i];
            if (t.empty() || std::string_view(t).starts_with("--") || excluded_tags.size() >= 16)
                throw std::invalid_argument("--exclude-tag requires a nonempty tag name (at most 16)");
            excluded_tags.push_back(std::move(t));
        } else if (arg == "--only-failed" && i + 1 < argc && only_failed_path.empty()) {
            only_failed_path = argv[++i];
            if (only_failed_path.empty() || std::string_view(only_failed_path).starts_with("--"))
                throw std::invalid_argument("--only-failed requires a nonempty path");
        } else if (arg == "--slowest" && i + 1 < argc && !slowest_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), slowest_n);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || slowest_n < 1 || slowest_n > 64)
                throw std::invalid_argument("--slowest must be an integer in 1..64");
            slowest_override = true;
        } else if (arg == "--shuffle" && i + 1 < argc && !shuffle_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), shuffle_seed);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size())
                throw std::invalid_argument("--shuffle requires a non-negative integer seed");
            shuffle_override = true;
        } else if (arg == "--sort-cases" && i + 1 < argc && sort_cases.empty()) {
            sort_cases = argv[++i];
            if (sort_cases != "name" && sort_cases != "reverse" && sort_cases != "baseline-slowest" && sort_cases != "baseline-fastest")
                throw std::invalid_argument("--sort-cases must be 'name', 'reverse', 'baseline-slowest', or 'baseline-fastest'");
        } else if (arg == "--shard" && i + 1 < argc && !shard_override) {
            const std::string_view s(argv[++i]);
            const auto slash = s.find('/');
            if (slash == std::string_view::npos || slash == 0 || slash + 1 >= s.size())
                throw std::invalid_argument("--shard requires K/N with 1 <= K <= N <= 64");
            auto p1 = std::from_chars(s.data(), s.data() + slash, shard_idx);
            auto p2 = std::from_chars(s.data() + slash + 1, s.data() + s.size(), shard_total);
            if (p1.ec != std::errc{} || p1.ptr != s.data() + slash ||
                p2.ec != std::errc{} || p2.ptr != s.data() + s.size() ||
                shard_idx < 1 || shard_total < 1 || shard_total > 64 || shard_idx > shard_total)
                throw std::invalid_argument("--shard requires K/N with 1 <= K <= N <= 64");
            shard_override = true;
        } else if (arg == "--fail-fast" && !fail_fast) {
            fail_fast = true;
        } else if (arg == "--fail-on-flaky" && !fail_on_flaky) {
            fail_on_flaky = true;
        } else if (arg == "--fail-on-regressions" && !fail_on_regressions) {
            fail_on_regressions = true;
        } else if (arg == "--list" && !list_only) {
            list_only = true;
        } else if (arg == "--baseline" && i + 1 < argc && baseline_path.empty()) {
            baseline_path = argv[++i];
            if (baseline_path.empty() || std::string_view(baseline_path).starts_with("--"))
                throw std::invalid_argument("--baseline requires a nonempty path");
        } else if (arg == "--max-slowdown" && i + 1 < argc && max_slowdown == 0.0) {
            const std::string s(argv[++i]);
            try {
                size_t pos = 0;
                max_slowdown = std::stod(s, &pos);
                if (pos != s.size() || !std::isfinite(max_slowdown) || max_slowdown < 1.0 || max_slowdown > 100.0)
                    throw std::invalid_argument("");
            } catch (...) {
                throw std::invalid_argument("--max-slowdown must be a finite number in 1.0..100.0");
            }
        } else if (arg == "--max-baseline-slowdowns" && i + 1 < argc && !max_base_slowdowns_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), max_baseline_slowdowns);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || max_baseline_slowdowns > 1024)
                throw std::invalid_argument("--max-baseline-slowdowns must be an integer in 0..1024");
            max_base_slowdowns_override = true;
        } else if (arg == "--max-baseline-elapsed-ratio" && i + 1 < argc && max_baseline_elapsed_ratio == 0.0) {
            const std::string s(argv[++i]);
            try {
                size_t pos = 0;
                max_baseline_elapsed_ratio = std::stod(s, &pos);
                if (pos != s.size() || !std::isfinite(max_baseline_elapsed_ratio) || max_baseline_elapsed_ratio < 0.5 || max_baseline_elapsed_ratio > 100.0)
                    throw std::invalid_argument("");
            } catch (...) {
                throw std::invalid_argument("--max-baseline-elapsed-ratio must be a finite number in 0.5..100.0");
            }
        } else if (arg == "--max-baseline-elapsed-delta-ms" && i + 1 < argc && !max_base_delta_override) {
            const std::string_view s(argv[++i]);
            auto parsed = std::from_chars(s.data(), s.data() + s.size(), max_baseline_elapsed_delta_ms);
            if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || max_baseline_elapsed_delta_ms > 3600000)
                throw std::invalid_argument("--max-baseline-elapsed-delta-ms must be an integer in 0..3600000");
            max_base_delta_override = true;
        } else if (arg == "--report" && i + 1 < argc && report_path.empty()) {
            report_path = argv[++i];
            if (report_path.empty() || std::string_view(report_path).starts_with("--"))
                throw std::invalid_argument("--report requires a nonempty path");
        } else if (arg == "--junit" && i + 1 < argc && junit_path.empty()) {
            junit_path = argv[++i];
            if (junit_path.empty() || std::string_view(junit_path).starts_with("--"))
                throw std::invalid_argument("--junit requires a nonempty path");
        } else if (arg == "--junit-suite-name" && i + 1 < argc && junit_suite_name.empty()) {
            junit_suite_name = argv[++i];
            if (junit_suite_name.empty() || junit_suite_name.size() > 128 || std::string_view(junit_suite_name).starts_with("--"))
                throw std::invalid_argument("--junit-suite-name requires a nonempty name up to 128 bytes");
        } else if (arg == "--summary-md" && i + 1 < argc && summary_md_path.empty()) {
            summary_md_path = argv[++i];
            if (summary_md_path.empty() || std::string_view(summary_md_path).starts_with("--"))
                throw std::invalid_argument("--summary-md requires a nonempty path");
        } else if (arg == "--csv" && i + 1 < argc && csv_path.empty()) {
            csv_path = argv[++i];
            if (csv_path.empty() || std::string_view(csv_path).starts_with("--"))
                throw std::invalid_argument("--csv requires a nonempty path");
        } else {
            throw std::invalid_argument(kUsage);
        }
    }
    if (fail_fast && max_fail_override)
        throw std::invalid_argument("choose --fail-fast or --max-failures, not both");
    if (shuffle_override && !sort_cases.empty())
        throw std::invalid_argument("choose --sort-cases or --shuffle, not both");
    if (repeat_override && retries_override)
        throw std::invalid_argument("choose --repeat or --retries, not both");
    if (fail_on_flaky && !retries_override)
        throw std::invalid_argument("--fail-on-flaky requires --retries");
    if (max_flaky_override && !retries_override)
        throw std::invalid_argument("--max-flaky requires --retries");
    if (fail_on_flaky && max_flaky_override)
        throw std::invalid_argument("choose --fail-on-flaky or --max-flaky, not both");
    if (fail_fast) max_failures = 1;
    if (max_slowdown > 0.0 && baseline_path.empty())
        throw std::invalid_argument("--max-slowdown requires --baseline");
    if (max_base_slowdowns_override && baseline_path.empty())
        throw std::invalid_argument("--max-baseline-slowdowns requires --baseline");
    if (max_baseline_elapsed_ratio > 0.0 && baseline_path.empty())
        throw std::invalid_argument("--max-baseline-elapsed-ratio requires --baseline");
    if (max_base_delta_override && baseline_path.empty())
        throw std::invalid_argument("--max-baseline-elapsed-delta-ms requires --baseline");
    if (fail_on_regressions && baseline_path.empty())
        throw std::invalid_argument("--fail-on-regressions requires --baseline");
    if (!junit_suite_name.empty() && junit_path.empty())
        throw std::invalid_argument("--junit-suite-name requires --junit");
    if ((sort_cases == "baseline-slowest" || sort_cases == "baseline-fastest") && baseline_path.empty())
        throw std::invalid_argument("--sort-cases " + sort_cases + " requires --baseline");
    if (list_only && (max_failures > 0 || min_passed_override || min_executed_override || min_pass_rate_override || max_skipped_override || repeat_override || retries_override || fail_on_flaky || max_flaky_override || fail_on_regressions || max_base_slowdowns_override || max_baseline_elapsed_ratio > 0.0 || max_base_delta_override || budget_override || total_case_budget_override || p95_budget_override || mean_budget_override || median_budget_override || stddev_budget_override || iqr_budget_override || min_speedup > 0.0 || case_budget_override || slowest_override || !junit_path.empty() || !junit_suite_name.empty() || !summary_md_path.empty() || !csv_path.empty() || !baseline_path.empty()))
        throw std::invalid_argument("--list cannot be combined with --fail-fast, --max-failures, --min-passed, --min-executed, --min-pass-rate, --max-skipped, --max-elapsed-ms, --max-total-case-ms, --max-case-p95-ms, --max-mean-case-ms, --max-case-median-ms, --max-case-stddev-ms, --max-case-iqr-ms, --min-speedup, --case-max-ms, --slowest, --repeat, --retries, --fail-on-flaky, --max-flaky, --fail-on-regressions, --max-baseline-slowdowns, --max-baseline-elapsed-ratio, --max-baseline-elapsed-delta-ms, --baseline, --junit, --summary-md or --csv");
    for (const auto &out_file : {report_path, junit_path, summary_md_path, csv_path}) {
        if (!out_file.empty()) {
            std::error_code ec;
            if (std::filesystem::exists(board_path_utf8(out_file), ec))
                throw std::invalid_argument("refusing to overwrite existing output: " + out_file);
        }
    }
    const auto start = Clock::now();
    std::string text, error;
    JsonValue suite, baseline_doc;
    if (!read_text_file(suite_file, text, error) || !parse_json(text, suite, error))
        throw std::invalid_argument(error);
    validate(suite);
    if (!baseline_path.empty()) {
        std::string btext;
        if (!read_text_file(baseline_path, btext, error) || !parse_json(btext, baseline_doc, error))
            throw std::invalid_argument("invalid --baseline report: " + error);
        if (!baseline_doc.is_object() ||
            baseline_doc.at("schema_version").as_string() != "boothush.verify_report.v1" ||
            !baseline_doc.at("cases").is_array())
            throw std::invalid_argument("--baseline must be a boothush.verify_report.v1 JSON report");
    }
    std::set<std::string> prev_failed_names;
    if (!only_failed_path.empty()) {
        std::string ftext;
        JsonValue fdoc;
        if (!read_text_file(only_failed_path, ftext, error) || !parse_json(ftext, fdoc, error))
            throw std::invalid_argument("invalid --only-failed report: " + error);
        if (!fdoc.is_object() ||
            fdoc.at("schema_version").as_string() != "boothush.verify_report.v1" ||
            !fdoc.at("cases").is_array())
            throw std::invalid_argument("--only-failed must be a boothush.verify_report.v1 JSON report");
        for (const auto &fc : fdoc.at("cases").as_array()) {
            if (!fc.is_object() || fc.at("name").as_string().empty()) continue;
            if (!fc.at("passed").as_bool(false) && !fc.at("skipped").as_bool(false))
                prev_failed_names.insert(fc.at("name").as_string());
        }
    }
    const auto &all_cases = suite.at("cases").as_array();
    std::vector<const JsonValue *> selected;
    selected.reserve(all_cases.size());
    auto glob_match = [](const std::string &text, const std::string &pat) -> bool {
        size_t ti = 0, pi = 0, star_pi = std::string::npos, star_ti = 0;
        while (ti < text.size()) {
            if (pi < pat.size() && (pat[pi] == '?' || pat[pi] == text[ti])) { ++ti; ++pi; }
            else if (pi < pat.size() && pat[pi] == '*') { star_pi = pi++; star_ti = ti; }
            else if (star_pi != std::string::npos) { pi = star_pi + 1; ti = ++star_ti; }
            else return false;
        }
        while (pi < pat.size() && pat[pi] == '*') ++pi;
        return pi == pat.size();
    };
    for (const auto &c : all_cases) {
        const auto &cname = c.at("name").as_string();
        if (!only_failed_path.empty() && !prev_failed_names.contains(cname)) continue;
        if (!filter_substr.empty() && cname.find(filter_substr) == std::string::npos) continue;
        if (!name_glob.empty() && !glob_match(cname, name_glob)) continue;
        if (!exclude_substr.empty() && cname.find(exclude_substr) != std::string::npos) continue;
        if (!exclude_glob.empty() && glob_match(cname, exclude_glob)) continue;
        if (!required_tags.empty()) {
            if (!c.has("tags")) continue;
            const auto &ctags = c.at("tags").as_array();
            bool has_all = true;
            for (const auto &rt : required_tags) {
                if (std::none_of(ctags.begin(), ctags.end(),
                                 [&](const JsonValue &v) { return v.as_string() == rt; })) {
                    has_all = false;
                    break;
                }
            }
            if (!has_all) continue;
        }
        if (!any_tags.empty()) {
            if (!c.has("tags")) continue;
            const auto &ctags = c.at("tags").as_array();
            bool has_any = false;
            for (const auto &at : any_tags) {
                if (std::any_of(ctags.begin(), ctags.end(),
                                [&](const JsonValue &v) { return v.as_string() == at; })) {
                    has_any = true;
                    break;
                }
            }
            if (!has_any) continue;
        }
        if (!excluded_tags.empty() && c.has("tags")) {
            const auto &ctags = c.at("tags").as_array();
            bool has_excl = false;
            for (const auto &et : excluded_tags) {
                if (std::any_of(ctags.begin(), ctags.end(),
                                [&](const JsonValue &v) { return v.as_string() == et; })) {
                    has_excl = true;
                    break;
                }
            }
            if (has_excl) continue;
        }
        selected.push_back(&c);
    }
    if (!sort_cases.empty() && selected.size() > 1) {
        if (sort_cases == "baseline-slowest" || sort_cases == "baseline-fastest") {
            const bool slowest_first = (sort_cases == "baseline-slowest");
            std::map<std::string, double> base_ms;
            for (const auto &bc : baseline_doc.at("cases").as_array()) {
                if (bc.is_object() && !bc.at("name").as_string().empty())
                    base_ms[bc.at("name").as_string()] = bc.at("elapsed_ms").as_double(-1.0);
            }
            std::sort(selected.begin(), selected.end(), [&base_ms, slowest_first](const JsonValue *a, const JsonValue *b) {
                const auto &na = a->at("name").as_string();
                const auto &nb = b->at("name").as_string();
                const auto ia = base_ms.find(na), ib = base_ms.find(nb);
                const bool ha = (ia != base_ms.end()), hb = (ib != base_ms.end());
                if (ha != hb) return ha; // known baseline cases before unseen cases
                if (ha && ia->second != ib->second)
                    return slowest_first ? (ia->second > ib->second) : (ia->second < ib->second);
                return na < nb;
            });
        } else {
            const bool rev = (sort_cases == "reverse");
            std::sort(selected.begin(), selected.end(), [rev](const JsonValue *a, const JsonValue *b) {
                const auto &na = a->at("name").as_string();
                const auto &nb = b->at("name").as_string();
                return rev ? (na > nb) : (na < nb);
            });
        }
    }
    if (shuffle_override && selected.size() > 1) {
        uint64_t st = shuffle_seed + 0x9e3779b97f4a7c15ULL;
        auto next_u64 = [&]() -> uint64_t {
            st += 0x9e3779b97f4a7c15ULL;
            uint64_t z = st;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
            return z ^ (z >> 31);
        };
        for (size_t i = selected.size() - 1; i > 0; --i) {
            const size_t j = static_cast<size_t>(next_u64() % (i + 1));
            std::swap(selected[i], selected[j]);
        }
    }
    if (shard_override) {
        std::vector<const JsonValue *> sharded;
        for (size_t i = 0; i < selected.size(); ++i) {
            if ((i % shard_total) == (shard_idx - 1)) sharded.push_back(selected[i]);
        }
        selected = std::move(sharded);
    }
    if (offset_override) {
        if (offset_val >= selected.size()) selected.clear();
        else selected.erase(selected.begin(), selected.begin() + static_cast<std::ptrdiff_t>(offset_val));
    }
    if (limit_override && selected.size() > limit_val) {
        selected.resize(static_cast<size_t>(limit_val));
    }
    if (selected.empty() && only_failed_path.empty())
        throw std::invalid_argument("no suite cases matched selection");
    if (list_only) {
        JsonValue::Array names;
        names.reserve(selected.size());
        std::map<std::string, uint64_t> tag_counts;
        for (const auto *c : selected) {
            names.push_back(c->at("name"));
            if (c->has("tags") && c->at("tags").is_array()) {
                for (const auto &tv : c->at("tags").as_array()) ++tag_counts[tv.as_string()];
            }
        }
        JsonValue listing;
        listing["schema_version"] = "boothush.verify_list.v1";
        listing["status"] = "ok";
        listing["count"] = static_cast<uint64_t>(names.size());
        if (!tag_counts.empty()) {
            JsonValue tc(JsonValue::Object{});
            for (const auto &[tg, cnt] : tag_counts) tc[tg] = cnt;
            listing["tags_count"] = std::move(tc);
        }
        if (!only_failed_path.empty()) listing["only_failed"] = only_failed_path;
        if (!filter_substr.empty()) listing["filter"] = filter_substr;
        if (!name_glob.empty()) listing["name_glob"] = name_glob;
        if (!exclude_substr.empty()) listing["exclude"] = exclude_substr;
        if (!exclude_glob.empty()) listing["exclude_glob"] = exclude_glob;
        if (!required_tags.empty()) {
            JsonValue::Array ta;
            for (const auto &rt : required_tags) ta.emplace_back(rt);
            listing["tags"] = std::move(ta);
        }
        if (!any_tags.empty()) {
            JsonValue::Array ata;
            for (const auto &at : any_tags) ata.emplace_back(at);
            listing["tags_any"] = std::move(ata);
        }
        if (!excluded_tags.empty()) {
            JsonValue::Array eta;
            for (const auto &et : excluded_tags) eta.emplace_back(et);
            listing["exclude_tags"] = std::move(eta);
        }
        if (!sort_cases.empty()) listing["sort_cases"] = sort_cases;
        if (shuffle_override) listing["shuffle_seed"] = shuffle_seed;
        if (shard_override) {
            JsonValue::Array sh;
            sh.emplace_back(shard_idx);
            sh.emplace_back(shard_total);
            listing["shard"] = std::move(sh);
        }
        if (offset_override) listing["offset"] = offset_val;
        if (limit_override) listing["limit"] = limit_val;
        listing["cases"] = std::move(names);
        const std::string body = json_canonical(listing) + "\n";
        if (!report_path.empty() && !write_text_file(report_path, body, false, error))
            throw std::runtime_error(error);
        output() << body;
        return 0;
    }
    auto jobs = jobs_override
        ? jobs_val
        : suite.at("jobs").as_u64(std::clamp(std::thread::hardware_concurrency(), 1u, 4u));
    jobs = std::min<uint64_t>(jobs, selected.size());
    JsonValue::Array results(selected.size());
    std::atomic<size_t> next{0};
    std::atomic<uint64_t> fail_count{0};
    {
        std::vector<std::jthread> workers;
        for (size_t j = 0; j < jobs; ++j) {
            workers.emplace_back([&] {
                for (;;) {
                    if (max_failures && fail_count.load(std::memory_order_acquire) >= max_failures) break;
                    const size_t index = next.fetch_add(1, std::memory_order_relaxed);
                    if (index >= selected.size()) break;
                    if (max_failures && fail_count.load(std::memory_order_acquire) >= max_failures) break;
                    auto res = run_case(*selected[index], repeat_val, case_max_ms, retries_val);
                    if (max_failures && !res.at("passed").as_bool()) fail_count.fetch_add(1, std::memory_order_release);
                    results[index] = std::move(res);
                }
            });
        }
    } // All workers have joined. Emit only the ordered suite report.
    uint64_t passed = 0, skipped = 0, flaky_cases = 0;
    struct TagStats { uint64_t passed = 0, failed = 0, skipped = 0; double total_ms = 0.0; };
    std::map<std::string, TagStats> by_tag;
    for (size_t i = 0; i < results.size(); ++i) {
        if (results[i].is_null()) {
            JsonValue sk;
            sk["name"] = selected[i]->at("name");
            sk["status"] = "skipped";
            sk["passed"] = false;
            sk["skipped"] = true;
            sk["elapsed_ms"] = 0.0;
            sk["errors"] = JsonValue::Array{};
            results[i] = std::move(sk);
            ++skipped;
        } else {
            passed += results[i].at("passed").as_bool();
            if (results[i].at("flaky").as_bool(false)) ++flaky_cases;
        }
        if (selected[i]->has("tags") && selected[i]->at("tags").is_array() && !selected[i]->at("tags").as_array().empty()) {
            results[i]["tags"] = selected[i]->at("tags");
            const bool is_sk = results[i].at("skipped").as_bool(false);
            const bool is_ok = results[i].at("passed").as_bool(false);
            const double ems = results[i].at("elapsed_ms").as_double(0.0);
            for (const auto &tv : selected[i]->at("tags").as_array()) {
                auto &ts = by_tag[tv.as_string()];
                if (is_sk) ++ts.skipped;
                else if (is_ok) ++ts.passed;
                else ++ts.failed;
                ts.total_ms += ems;
            }
        }
    }
    const uint64_t failed = results.size() - passed - skipped;
    const double total_elapsed_ms = elapsed_ms(start);
    std::vector<double> run_times;
    double total_case_ms = 0.0, slowest_ms = -1.0;
    std::string slowest_case;
    for (const auto &r : results) {
        if (r.at("skipped").as_bool(false)) continue;
        const double t = r.at("elapsed_ms").as_double(0.0);
        run_times.push_back(t);
        total_case_ms += t;
        if (t > slowest_ms) {
            slowest_ms = t;
            slowest_case = r.at("name").as_string();
        }
    }
    JsonValue summary;
    const double pass_rate = run_times.empty() ? 1.0 : (double(passed) / double(run_times.size()));
    summary["executed"] = static_cast<uint64_t>(run_times.size());
    summary["pass_rate"] = pass_rate;
    summary["total_case_ms"] = total_case_ms;
    summary["speedup"] = total_elapsed_ms > 0.0 ? (total_case_ms / total_elapsed_ms) : 1.0;
    if (!run_times.empty()) {
        std::sort(run_times.begin(), run_times.end());
        const size_t p25_idx = std::min(run_times.size() - 1,
            static_cast<size_t>(std::floor(0.25 * double(run_times.size() - 1))));
        const size_t p75_idx = std::min(run_times.size() - 1,
            static_cast<size_t>(std::floor(0.75 * double(run_times.size() - 1))));
        const size_t p95_idx = std::min(run_times.size() - 1,
            static_cast<size_t>(std::ceil(0.95 * double(run_times.size()))) - 1);
        const double mean_ms = total_case_ms / double(run_times.size());
        double var_ms = 0.0;
        for (double t : run_times) {
            const double d = t - mean_ms;
            var_ms += d * d;
        }
        const double stddev_ms = std::sqrt(var_ms / double(run_times.size()));
        const double p25_ms = run_times[p25_idx];
        const double p75_ms = run_times[p75_idx];
        summary["min_ms"] = run_times.front();
        summary["p25_ms"] = p25_ms;
        summary["mean_ms"] = mean_ms;
        summary["stddev_ms"] = stddev_ms;
        summary["median_ms"] = run_times[run_times.size() / 2];
        summary["p75_ms"] = p75_ms;
        summary["iqr_ms"] = p75_ms - p25_ms;
        summary["p95_ms"] = run_times[p95_idx];
        summary["max_ms"] = run_times.back();
        summary["slowest_case"] = slowest_case;
        if (slowest_override) {
            std::vector<std::pair<double, std::string>> ranked;
            for (const auto &r : results) {
                if (r.at("skipped").as_bool(false)) continue;
                ranked.emplace_back(r.at("elapsed_ms").as_double(0.0), r.at("name").as_string());
            }
            std::sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) {
                return a.first != b.first ? a.first > b.first : a.second < b.second;
            });
            JsonValue::Array top;
            const size_t lim = std::min<size_t>(ranked.size(), static_cast<size_t>(slowest_n));
            for (size_t i = 0; i < lim; ++i) {
                JsonValue entry;
                entry["name"] = ranked[i].second;
                entry["elapsed_ms"] = ranked[i].first;
                top.push_back(std::move(entry));
            }
            summary["slowest_cases"] = std::move(top);
        }
    }
    if (!by_tag.empty()) {
        JsonValue bt(JsonValue::Object{});
        for (const auto &[tg, ts] : by_tag) {
            JsonValue item;
            item["passed"] = ts.passed;
            item["failed"] = ts.failed;
            item["skipped"] = ts.skipped;
            item["total_ms"] = ts.total_ms;
            bt[tg] = std::move(item);
        }
        summary["by_tag"] = std::move(bt);
    }
    if (retries_val > 0) summary["flaky_cases"] = flaky_cases;
    JsonValue report;
    report["schema_version"] = "boothush.verify_report.v1";
    report["status"] = failed ? "failed" : "passed";
    report["jobs"] = jobs;
    report["passed"] = passed;
    report["failed"] = failed;
    if (skipped) report["skipped"] = skipped;
    if (repeat_val > 1) report["repeat"] = repeat_val;
    if (retries_val > 0) report["retries"] = retries_val;
    if (fail_on_flaky) report["fail_on_flaky"] = true;
    if (max_flaky_override) report["max_flaky"] = max_flaky;
    if (min_passed_override) report["min_passed"] = min_passed;
    if (min_executed_override) report["min_executed"] = min_executed;
    if (min_pass_rate_override) report["min_pass_rate"] = min_pass_rate;
    if (max_skipped_override) report["max_skipped"] = max_skipped;
    if (offset_override) report["offset"] = offset_val;
    if (limit_override) report["limit"] = limit_val;
    if (case_budget_override) report["case_max_ms"] = case_max_ms;
    if (!only_failed_path.empty()) report["only_failed"] = only_failed_path;
    if (!filter_substr.empty()) report["filter"] = filter_substr;
    if (!name_glob.empty()) report["name_glob"] = name_glob;
    if (!exclude_substr.empty()) report["exclude"] = exclude_substr;
    if (!exclude_glob.empty()) report["exclude_glob"] = exclude_glob;
    if (!required_tags.empty()) {
        JsonValue::Array ta;
        for (const auto &rt : required_tags) ta.emplace_back(rt);
        report["tags"] = std::move(ta);
    }
    if (!any_tags.empty()) {
        JsonValue::Array ata;
        for (const auto &at : any_tags) ata.emplace_back(at);
        report["tags_any"] = std::move(ata);
    }
    if (!excluded_tags.empty()) {
        JsonValue::Array eta;
        for (const auto &et : excluded_tags) eta.emplace_back(et);
        report["exclude_tags"] = std::move(eta);
    }
    if (!sort_cases.empty()) report["sort_cases"] = sort_cases;
    if (shuffle_override) report["shuffle_seed"] = shuffle_seed;
    if (shard_override) {
        JsonValue::Array sh;
        sh.emplace_back(shard_idx);
        sh.emplace_back(shard_total);
        report["shard"] = std::move(sh);
    }
    report["elapsed_ms"] = total_elapsed_ms;
    report["summary"] = std::move(summary);
    bool perf_failed = false, regressions_failed = false;
    if (!baseline_path.empty()) {
        struct BaseCase { bool passed = false, skipped = false; double ms = 0.0; };
        std::map<std::string, BaseCase> base_map;
        for (const auto &bc : baseline_doc.at("cases").as_array()) {
            if (!bc.is_object() || bc.at("name").as_string().empty()) continue;
            base_map[bc.at("name").as_string()] = {
                bc.at("passed").as_bool(false),
                bc.at("skipped").as_bool(false),
                bc.at("elapsed_ms").as_double(0.0)
            };
        }
        const double slow_thresh = max_slowdown > 0.0 ? max_slowdown : 2.0;
        std::set<std::string> seen_now;
        JsonValue::Array regressions, fixed, added, removed, slowdowns;
        for (const auto &r : results) {
            const auto &cname = r.at("name").as_string();
            seen_now.insert(cname);
            const bool cur_pass = r.at("passed").as_bool(false);
            const bool cur_skip = r.at("skipped").as_bool(false);
            const double cur_ms = r.at("elapsed_ms").as_double(0.0);
            auto it = base_map.find(cname);
            if (it == base_map.end()) {
                added.emplace_back(cname);
            } else {
                const auto &bc = it->second;
                if (bc.passed && !cur_pass && !cur_skip) regressions.emplace_back(cname);
                else if (!bc.passed && !bc.skipped && cur_pass) fixed.emplace_back(cname);
                if (!bc.skipped && !cur_skip && bc.ms >= 25.0 && cur_ms > bc.ms * slow_thresh) {
                    JsonValue sd;
                    sd["name"] = cname;
                    sd["baseline_ms"] = bc.ms;
                    sd["current_ms"] = cur_ms;
                    sd["ratio"] = cur_ms / bc.ms;
                    slowdowns.push_back(std::move(sd));
                }
            }
        }
        for (const auto &[bname, _] : base_map) {
            if (!seen_now.contains(bname)) removed.emplace_back(bname);
        }
        const double base_elapsed = baseline_doc.at("elapsed_ms").as_double(0.0);
        const double elapsed_delta = total_elapsed_ms - base_elapsed;
        const double elapsed_ratio = base_elapsed > 0.0 ? (total_elapsed_ms / base_elapsed) : 1.0;
        const bool wall_perf_failed = (max_baseline_elapsed_ratio > 0.0 && base_elapsed > 0.0 && elapsed_ratio > max_baseline_elapsed_ratio + 1e-9);
        const bool wall_delta_failed = (max_base_delta_override && elapsed_delta > static_cast<double>(max_baseline_elapsed_delta_ms) + 1e-9);
        const bool slowdowns_count_failed = (max_base_slowdowns_override && slowdowns.size() > max_baseline_slowdowns);
        if ((max_slowdown > 0.0 && !slowdowns.empty()) || wall_perf_failed || wall_delta_failed || slowdowns_count_failed) perf_failed = true;
        if (fail_on_regressions && !regressions.empty()) regressions_failed = true;
        JsonValue diff;
        diff["path"] = baseline_path;
        diff["regressions"] = std::move(regressions);
        diff["fixed"] = std::move(fixed);
        diff["added"] = std::move(added);
        diff["removed"] = std::move(removed);
        diff["elapsed_delta_ms"] = elapsed_delta;
        diff["elapsed_ratio"] = elapsed_ratio;
        if (max_slowdown > 0.0) {
            diff["max_slowdown"] = max_slowdown;
            diff["perf_passed"] = slowdowns.empty();
        }
        if (max_base_slowdowns_override) {
            diff["max_baseline_slowdowns"] = max_baseline_slowdowns;
            diff["slowdowns_count_passed"] = !slowdowns_count_failed;
        }
        if (max_baseline_elapsed_ratio > 0.0) {
            diff["max_baseline_elapsed_ratio"] = max_baseline_elapsed_ratio;
            diff["wall_perf_passed"] = !wall_perf_failed;
        }
        if (max_base_delta_override) {
            diff["max_baseline_elapsed_delta_ms"] = max_baseline_elapsed_delta_ms;
            diff["wall_delta_passed"] = !wall_delta_failed;
        }
        if (fail_on_regressions) {
            diff["fail_on_regressions"] = true;
            diff["regressions_passed"] = !regressions_failed;
        }
        diff["slowdowns"] = std::move(slowdowns);
        report["baseline"] = std::move(diff);
    }
    bool budget_failed = false;
    if (budget_override || total_case_budget_override || p95_budget_override || mean_budget_override || median_budget_override || stddev_budget_override || iqr_budget_override || min_speedup > 0.0) {
        const double actual_p95_ms = (!run_times.empty() && report.at("summary").has("p95_ms"))
            ? report.at("summary").at("p95_ms").as_double(0.0) : 0.0;
        const double actual_mean_ms = (!run_times.empty() && report.at("summary").has("mean_ms"))
            ? report.at("summary").at("mean_ms").as_double(0.0) : 0.0;
        const double actual_median_ms = (!run_times.empty() && report.at("summary").has("median_ms"))
            ? report.at("summary").at("median_ms").as_double(0.0) : 0.0;
        const double actual_stddev_ms = (!run_times.empty() && report.at("summary").has("stddev_ms"))
            ? report.at("summary").at("stddev_ms").as_double(0.0) : 0.0;
        const double actual_iqr_ms = (!run_times.empty() && report.at("summary").has("iqr_ms"))
            ? report.at("summary").at("iqr_ms").as_double(0.0) : 0.0;
        const double actual_speedup = report.at("summary").at("speedup").as_double(1.0);
        const bool wall_failed = budget_override && total_elapsed_ms > static_cast<double>(max_elapsed_ms);
        const bool cpu_failed = total_case_budget_override && total_case_ms > static_cast<double>(max_total_case_ms);
        const bool p95_failed = p95_budget_override && actual_p95_ms > static_cast<double>(max_case_p95_ms);
        const bool mean_failed = mean_budget_override && actual_mean_ms > static_cast<double>(max_mean_case_ms);
        const bool median_failed = median_budget_override && actual_median_ms > static_cast<double>(max_case_median_ms);
        const bool stddev_failed = stddev_budget_override && actual_stddev_ms > max_case_stddev_ms + 1e-9;
        const bool iqr_failed = iqr_budget_override && actual_iqr_ms > max_case_iqr_ms + 1e-9;
        const bool speedup_failed = min_speedup > 0.0 && actual_speedup < min_speedup - 1e-9;
        budget_failed = wall_failed || cpu_failed || p95_failed || mean_failed || median_failed || stddev_failed || iqr_failed || speedup_failed;
        JsonValue b;
        if (budget_override) {
            b["max_elapsed_ms"] = max_elapsed_ms;
            b["actual_elapsed_ms"] = total_elapsed_ms;
        }
        if (total_case_budget_override) {
            b["max_total_case_ms"] = max_total_case_ms;
            b["actual_total_case_ms"] = total_case_ms;
        }
        if (p95_budget_override) {
            b["max_case_p95_ms"] = max_case_p95_ms;
            b["actual_case_p95_ms"] = actual_p95_ms;
        }
        if (mean_budget_override) {
            b["max_mean_case_ms"] = max_mean_case_ms;
            b["actual_mean_case_ms"] = actual_mean_ms;
        }
        if (median_budget_override) {
            b["max_case_median_ms"] = max_case_median_ms;
            b["actual_case_median_ms"] = actual_median_ms;
        }
        if (stddev_budget_override) {
            b["max_case_stddev_ms"] = max_case_stddev_ms;
            b["actual_case_stddev_ms"] = actual_stddev_ms;
            b["case_stddev_passed"] = !stddev_failed;
        }
        if (iqr_budget_override) {
            b["max_case_iqr_ms"] = max_case_iqr_ms;
            b["actual_case_iqr_ms"] = actual_iqr_ms;
            b["case_iqr_passed"] = !iqr_failed;
        }
        if (min_speedup > 0.0) {
            b["min_speedup"] = min_speedup;
            b["actual_speedup"] = actual_speedup;
        }
        b["passed"] = !budget_failed;
        report["budget"] = std::move(b);
    }
    const bool flaky_failed = (fail_on_flaky && flaky_cases > 0) || (max_flaky_override && flaky_cases > max_flaky);
    const bool min_passed_failed = min_passed_override && passed < min_passed;
    const bool min_executed_failed = min_executed_override && static_cast<uint64_t>(run_times.size()) < min_executed;
    const bool min_pass_rate_failed = min_pass_rate_override && (run_times.empty() ? (min_pass_rate > 0.0) : (pass_rate < min_pass_rate - 1e-9));
    if (min_pass_rate_override) report["pass_rate_passed"] = !min_pass_rate_failed;
    const bool max_skipped_failed = max_skipped_override && skipped > max_skipped;
    if (perf_failed || regressions_failed || budget_failed || flaky_failed || min_passed_failed || min_executed_failed || min_pass_rate_failed || max_skipped_failed) report["status"] = "failed";
    report["cases"] = std::move(results);
    const std::string body = json_canonical(report) + "\n";
    if (!report_path.empty() && !write_text_file(report_path, body, false, error))
        throw std::runtime_error(error);
    if (!junit_path.empty() && !write_text_file(junit_path, format_junit_xml(report, junit_suite_name.empty() ? "boothush.verify_suite" : junit_suite_name), false, error))
        throw std::runtime_error(error);
    if (!summary_md_path.empty() && !write_text_file(summary_md_path, format_summary_md(report), false, error))
        throw std::runtime_error(error);
    if (!csv_path.empty() && !write_text_file(csv_path, format_csv(report), false, error))
        throw std::runtime_error(error);
    output() << body;
    return (failed || perf_failed || regressions_failed || budget_failed || flaky_failed || min_passed_failed || min_executed_failed || min_pass_rate_failed || max_skipped_failed) ? 1 : 0;
}

} // namespace boothush::board::verify
