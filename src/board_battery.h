#pragma once

#include "board_json.h"
#include "board_memory.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace boothush::board {

// One optional persistent window into already allocated physical RAM.
// A save has a canonical header so no size or offset comes from the disk.
class BoardBattery {
    using Path = std::filesystem::path;
    Path path;
    MemoryBank *bank = nullptr;
    size_t offset = 0, length = 0;
    std::string header, original;

    bool read_save(std::string &payload, std::string &err) const {
        namespace fs = std::filesystem;
        payload.clear();
        std::error_code ec;
        err = "battery path must be a private regular file with no links";
        for (Path p = path; ; p = p.parent_path()) {
            const auto status = fs::symlink_status(p, ec);
            const bool missing = status.type() == fs::file_type::not_found;
            if (missing && p == path) {
                ec.clear();
            } else {
                if (ec || (p == path ? !fs::is_regular_file(status) : !fs::is_directory(status))) return false;
#ifdef _WIN32
                const auto attrs = GetFileAttributesW(p.c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
#endif
            }
            if (p == p.root_path()) break;
        }
        if (!fs::exists(path, ec)) return !ec;
        if (fs::hard_link_count(path, ec) != 1 || ec) return false;
        err = "invalid battery header, size or payload checksum";
        const size_t size = header.size() + 65 + length;
        if (fs::file_size(path, ec) != size || ec) return false;
        std::string bytes(size, '\0');
        std::ifstream in(path, std::ios::binary);
        if (!in.read(bytes.data(), size) || in.peek() != EOF) return false;
        payload = bytes.substr(size - length);
        return bytes.compare(0, size - length, header + Sha256::hex(payload) + "\n") == 0;
    }

    static bool write_new(const Path &tmp, const std::string &bytes) {
        // Exclusive creation prevents following or truncating a stale temporary.
#ifdef _WIN32
        HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        DWORD n = 0;
        bool ok = WriteFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) &&
                  n == bytes.size() && FlushFileBuffers(f);
        ok = CloseHandle(f) && ok;
#else
        const int f = ::open(tmp.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (f < 0) return false;
        bool ok = ::write(f, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()) && ::fsync(f) == 0;
        ok = ::close(f) == 0 && ok;
#endif
        if (!ok) {
            std::error_code ignored;
            std::filesystem::remove(tmp, ignored);
        }
        return ok;
    }

public:
    static constexpr size_t max_bytes = 1024 * 1024;

    bool mounted() const { return bank != nullptr; }

    bool load(const Path &file, MemoryBank &ram, size_t start, size_t count,
              const JsonValue::Array &segments, std::string &err) {
        err = "battery requires a writable RAM range of 1..1048576 bytes";
        if (ram.read_only || !count || count > max_bytes || start > ram.data.size() ||
            count > ram.data.size() - start) return false;
        for (const auto &image : segments) {
            if (image.at("target_id").as_string() != ram.instance_id) continue;
            const uint64_t base = image.at("offset").as_u64();
            if (base < start + count && start < base + image.at("length").as_u64()) {
                err = "battery range overlaps a loaded guest image";
                return false;
            }
        }
        path = std::filesystem::absolute(file);
#ifdef _WIN32
        if (path.relative_path().native().find(L':') != std::wstring::npos) {
            err = "battery file cannot be an alternate data stream";
            return false;
        }
#endif
        offset = start;
        length = count;
        header = "BHBAT01\n" + ram.instance_id + "\n" + std::to_string(offset) + "\n" + std::to_string(length) + "\n";
        if (!read_save(original, err)) return false;
        bank = &ram;
        if (!original.empty()) {
            std::copy(original.begin(), original.end(), bank->data.begin() + offset);
            if (bank->activity.capacity) bank->activity.mark(offset, length, true);
        }
        err.clear();
        return true;
    }

    // Can run again after each guest commit. A file changed by anyone else
    // since the last successful save is never replaced.
    bool save(std::string &err) {
        std::string current;
        if (!read_save(current, err)) return false;
        if (current != original) {
            err = "battery file changed during run";
            return false;
        }
        const std::string payload(reinterpret_cast<const char *>(bank->data.data() + offset), length);
        if (payload == original) return true;
        Path tmp = path;
        tmp += ".tmp";
        err = "cannot write or atomically replace battery file";
        if (!write_new(tmp, header + Sha256::hex(payload) + "\n" + payload)) return false;
        std::error_code ec;
        std::filesystem::rename(tmp, path, ec);
        if (!ec) {
            original = payload;
            return true;
        }
        std::filesystem::remove(tmp, ec);
        return false;
    }
};

} // namespace boothush::board
