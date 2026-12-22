#pragma once

#include "board_model.h"
#include "custom_board.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <iostream>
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
        "--video-rgb", "--snes-report"
    };
    std::set<std::string> names;
    for (const auto &item : cases) {
        check_keys(item, {"name", "argv", "expect", "exit_code"});
        const auto &name = item.at("name").as_string();
        if (name.empty() || !names.insert(name).second)
            throw std::invalid_argument("missing or duplicate case name: " + name);
        if (item.at("expect").at("status").as_string().empty())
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

// Only listed object fields are assertions. Arrays describe the exact set
// of observations, in order. A missing field never matches even JSON null.
inline std::string mismatch(const JsonValue &actual, const JsonValue &expected, const std::string &path) {
    if (expected.is_object() && actual.is_object()) {
        for (const auto &[key, value] : expected.as_object()) {
            const auto field = path + "." + key;
            if (!actual.has(key)) return field + " is missing";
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

inline JsonValue run_case(const JsonValue &item) {
    const auto start = Clock::now();
    JsonValue result;
    result["name"] = item.at("name");
    JsonValue::Array errors;
    try {
        std::vector<const char *> argv{"boothush", "--machine", "custom"};
        for (const auto &arg : item.at("argv").as_array()) argv.push_back(arg.as_string().c_str());
        Capture capture;
        const int code = boothush_custom_board_cli(static_cast<int>(argv.size()), argv.data());
        result["exit_code"] = code;
        const auto wanted = item.at("exit_code").as_int(0);
        if (code != wanted)
            errors.emplace_back("expected exit code " + std::to_string(wanted) + ", got " + std::to_string(code));
        std::string error;
        JsonValue manifest;
        if (!parse_json(capture.stream.str(), manifest, error)) {
            errors.emplace_back("invalid board JSON: " + error);
        } else {
            result["status"] = manifest.at("status");
            error = mismatch(manifest, item.at("expect"), "manifest");
            if (!error.empty()) errors.emplace_back(std::move(error));
            if (!errors.empty() && manifest.has("error")) errors.push_back(manifest.at("error"));
        }
    } catch (const std::exception &e) {
        errors.emplace_back(e.what());
    }
    result["elapsed_ms"] = elapsed_ms(start);
    result["passed"] = errors.empty();
    result["errors"] = std::move(errors);
    return result;
}

inline int run(int argc, const char *const *argv) {
    if ((argc != 3 && argc != 5) || std::string_view(argv[1]) != "--verify-suite" ||
        (argc == 5 && std::string_view(argv[3]) != "--jobs"))
        throw std::invalid_argument("usage: --verify-suite FILE [--jobs N]");
    const auto start = Clock::now();
    std::string text, error;
    JsonValue suite;
    if (!read_text_file(argv[2], text, error) || !parse_json(text, suite, error))
        throw std::invalid_argument(error);
    validate(suite);
    const auto &cases = suite.at("cases").as_array();
    auto jobs = suite.at("jobs").as_u64(std::clamp(std::thread::hardware_concurrency(), 1u, 4u));
    if (argc == 5) {
        const std::string_view s(argv[4]);
        auto parsed = std::from_chars(s.data(), s.data() + s.size(), jobs);
        if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || jobs < 1 || jobs > 32)
            throw std::invalid_argument("--jobs must be an integer in 1..32");
    }
    jobs = std::min<uint64_t>(jobs, cases.size());
    JsonValue::Array results(cases.size());
    std::atomic<size_t> next{0};
    {
        std::vector<std::jthread> workers;
        for (size_t j = 0; j < jobs; ++j) {
            workers.emplace_back([&] {
                for (;;) {
                    const size_t index = next.fetch_add(1, std::memory_order_relaxed);
                    if (index >= cases.size()) break;
                    results[index] = run_case(cases[index]);
                }
            });
        }
    } // All workers have joined. Emit only the ordered suite report.
    uint64_t passed = 0;
    for (const auto &result : results) passed += result.at("passed").as_bool();
    const uint64_t failed = results.size() - passed;
    JsonValue report;
    report["schema_version"] = "boothush.verify_report.v1";
    report["status"] = failed ? "failed" : "passed";
    report["jobs"] = jobs;
    report["passed"] = passed;
    report["failed"] = failed;
    report["elapsed_ms"] = elapsed_ms(start);
    report["cases"] = std::move(results);
    output() << json_canonical(report) << '\n';
    return failed ? 1 : 0;
}

} // namespace boothush::board::verify
