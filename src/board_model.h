#pragma once

#include "board_json.h"

#include <cstdint>
#include <string>
#include <vector>

namespace boothush::board {

// Where the v21 board shows a stick and two triggers, behind the ARM60's
// buttons, its clock and the publish port of board.play_controls.
constexpr uint32_t play_axes_base = 0x0500000c, play_axes_offset = 12;

struct ResolveReport {
    bool ok = false;
    std::string error_code;
    std::string error_message;
    std::vector<std::string> dependency_chain;
    std::vector<std::string> remedies;
    std::vector<std::string> diagnostics;
    std::string lock_sha256;
    JsonValue lock_doc;
    JsonValue validation_summary;
};

// Returns true if the backend kind has an executable implementation in BootHush today.
bool backend_is_implemented(const std::string &backend_kind);

// Resolve a selection JSON file (and its referenced catalog) into a canonical lock document.
ResolveReport resolve_board_from_file(const std::string &selection_path);

// Accept a portable machine description or an already frozen board lock.
ResolveReport resolve_machine_file(const std::string &path);
ResolveReport resolve_machine_document(const JsonValue &doc, const std::string &path);

// Validate an existing lock JSON file, checking canonical SHA-256 integrity and all hardware invariants.
ResolveReport validate_board_lock_file(const std::string &lock_path);

// Validate an already-parsed lock document.
ResolveReport validate_board_lock(const JsonValue &lock_doc, bool verify_hash);

// Write string atomically or cleanly to path (refusing overwrite if allow_overwrite is false).
bool write_text_file(const std::string &path, const std::string &content, bool allow_overwrite, std::string &error);

// Read whole UTF-8 text file.
bool read_text_file(const std::string &path, std::string &out, std::string &error);

// Compute canonical SHA-256 of a lock document (hashing the document with lock_sha256 removed).
std::string compute_lock_sha256(const JsonValue &lock_doc);

} // namespace boothush::board
