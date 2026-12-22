#pragma once

#include "core/Result.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rme::project {

/// A single entry of a ZIP archive. On write, `compress` is a hint: the entry
/// is deflated only when that actually reduces its size (otherwise stored).
/// On read, `compress` reflects whether the entry was stored (false) or
/// deflated (true).
struct ZipEntry {
    std::string name;
    std::vector<uint8_t> data;
    bool compress = true;
};

inline constexpr size_t kMaxZipEntries = 1024;
inline constexpr uint64_t kMaxZipEntryUncompressedSize = 256ull * 1024 * 1024;
inline constexpr uint64_t kMaxZipTotalUncompressedSize = 1024ull * 1024 * 1024;

/// Builds a deterministic archive: fixed 1980-01-01 timestamps, UTF-8 names,
/// raw deflate (windowBits = -MAX_WBITS) or stored entries, and no data
/// descriptors. Fails with a clear diagnostic when the archive would exceed
/// the ZIP32 4 GiB limit, the entry/size limits, or contains duplicate or
/// unsafe (path traversal) names.
Result<std::vector<uint8_t>> buildZip(const std::vector<ZipEntry>& entries);

/// Parses and validates a ZIP archive from memory. The end-of-central-directory
/// record is located by scanning the last 64 KiB; entries are read from the
/// central directory and cross-checked against their local headers. Stored and
/// raw-deflated entries are supported; encrypted, multi-disk, ZIP64, overlapping
/// or out-of-bounds structures, duplicate/unsafe names, CRC mismatches and
/// declared/actual size mismatches are rejected.
Result<std::vector<ZipEntry>> readZip(const uint8_t* data, size_t size);
Result<std::vector<ZipEntry>> readZip(const std::vector<uint8_t>& bytes);

} // namespace rme::project
