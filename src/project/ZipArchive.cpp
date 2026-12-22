#include "project/ZipArchive.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace rme::project {

namespace {

constexpr uint32_t kLocalHeaderSig = 0x04034b50u;
constexpr uint32_t kCentralHeaderSig = 0x02014b50u;
constexpr uint32_t kEocdSig = 0x06054b50u;
constexpr uint32_t kZip64EocdLocatorSig = 0x07064b50u;
constexpr uint32_t kMaxZip32Value = 0xFFFFFFFFu;

constexpr uint16_t kDosTime = 0;      // 00:00:00
constexpr uint16_t kDosDate = 0x0021; // 1980-01-01
constexpr uint16_t kFlagsUtf8 = 0x0800;
constexpr uint16_t kVersionNeeded = 20;
constexpr uint16_t kVersionMadeBy = (3u << 8) | 20u; // UNIX, ZIP 2.0

constexpr uint16_t kMethodStore = 0;
constexpr uint16_t kMethodDeflate = 8;

void appendU16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void appendU32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

uint16_t readU16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t readU32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool isValidUtf8(std::string_view s) {
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        size_t need = 0;
        uint32_t cp = 0;
        if ((c & 0xE0u) == 0xC0u) {
            need = 1;
            cp = c & 0x1Fu;
            if (cp < 2u) return false; // overlong
        } else if ((c & 0xF0u) == 0xE0u) {
            need = 2;
            cp = c & 0x0Fu;
        } else if ((c & 0xF8u) == 0xF0u) {
            need = 3;
            cp = c & 0x07u;
        } else {
            return false;
        }
        if (i + need >= n) return false;
        for (size_t k = 1; k <= need; ++k) {
            const unsigned char cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0u) != 0x80u) return false;
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        if (need == 2 && cp < 0x800u) return false;
        if (need == 3 && cp < 0x10000u) return false;
        if (cp > 0x10FFFFu) return false;
        if (cp >= 0xD800u && cp <= 0xDFFFu) return false;
        i += need + 1;
    }
    return true;
}

/// Allows relative, forward-slash separated names only. Rejects absolute
/// paths, drive letters, backslashes, control characters, empty segments and
/// "." / ".." segments (zip-slip).
bool isSafeEntryName(std::string_view name) {
    if (name.empty() || name.size() > 0xFFFFu) return false;
    if (!isValidUtf8(name)) return false;
    if (name.front() == '/') return false;
    size_t start = 0;
    for (size_t i = 0; i <= name.size(); ++i) {
        if (i != name.size() && name[i] != '/') continue;
        const size_t len = i - start;
        if (len == 0) return false;
        const std::string_view seg = name.substr(start, len);
        if (seg == "." || seg == "..") return false;
        for (char ch : seg) {
            const unsigned char c = static_cast<unsigned char>(ch);
            if (c < 0x20u || c == 0x7Fu || c == '\\' || c == ':') return false;
        }
        if (i == name.size()) break;
        start = i + 1;
    }
    return true;
}

uint32_t crc32Of(const uint8_t* data, size_t size) {
    uLong crc = crc32(0L, Z_NULL, 0);
    size_t offset = 0;
    while (offset < size) {
        const size_t chunk = std::min<size_t>(size - offset, size_t{1} << 30);
        crc = crc32(crc, data + offset, static_cast<uInt>(chunk));
        offset += chunk;
    }
    return static_cast<uint32_t>(crc);
}

struct DeflateGuard {
    z_stream* zs;
    ~DeflateGuard() { deflateEnd(zs); }
};

struct InflateGuard {
    z_stream* zs;
    ~InflateGuard() { inflateEnd(zs); }
};

bool deflateRaw(const uint8_t* data, size_t size, std::vector<uint8_t>& out, std::string& error) {
    if (size > static_cast<size_t>(std::numeric_limits<uInt>::max())) {
        error = "entry is too large for raw deflate";
        return false;
    }
    z_stream zs{};
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        error = "zlib deflateInit2 failed";
        return false;
    }
    DeflateGuard guard{&zs};
    const uLong bound = deflateBound(&zs, static_cast<uLong>(size));
    if (bound == 0 || bound > static_cast<uLong>(kMaxZipEntryUncompressedSize + (size_t{1} << 20))) {
        error = "unexpected deflate output bound";
        return false;
    }
    out.resize(static_cast<size_t>(bound));
    zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data));
    zs.avail_in = static_cast<uInt>(size);
    zs.next_out = reinterpret_cast<Bytef*>(out.data());
    zs.avail_out = static_cast<uInt>(out.size());
    const int ret = deflate(&zs, Z_FINISH);
    if (ret != Z_STREAM_END) {
        error = "zlib deflate failed (code " + std::to_string(ret) + ")";
        return false;
    }
    out.resize(static_cast<size_t>(zs.total_out));
    return true;
}

bool inflateRaw(const uint8_t* comp, size_t compSize, uint64_t expectedSize, std::vector<uint8_t>& out,
                std::string& error) {
    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
        error = "zlib inflateInit2 failed";
        return false;
    }
    InflateGuard guard{&zs};
    out.clear();
    out.reserve(static_cast<size_t>(std::min<uint64_t>(expectedSize, uint64_t{1} << 20)));
    std::array<uint8_t, 65536> buf{};
    size_t fed = 0;
    for (;;) {
        if (zs.avail_in == 0 && fed < compSize) {
            const size_t chunk = std::min<size_t>(compSize - fed, size_t{1} << 20);
            zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(comp + fed));
            zs.avail_in = static_cast<uInt>(chunk);
            fed += chunk;
        }
        zs.next_out = reinterpret_cast<Bytef*>(buf.data());
        zs.avail_out = static_cast<uInt>(buf.size());
        const int ret = inflate(&zs, Z_NO_FLUSH);
        const size_t produced = buf.size() - static_cast<size_t>(zs.avail_out);
        if (produced > 0) {
            if (out.size() > expectedSize || produced > expectedSize - out.size()) {
                error = "decompressed data exceeds declared uncompressed size";
                return false;
            }
            out.insert(out.end(), buf.data(), buf.data() + produced);
        }
        if (ret == Z_STREAM_END) {
            if (out.size() != expectedSize) {
                error = "uncompressed size mismatch";
                return false;
            }
            if (fed - static_cast<size_t>(zs.avail_in) != compSize) {
                error = "compressed stream has trailing data";
                return false;
            }
            return true;
        }
        if (ret == Z_OK) {
            if (produced == 0 && zs.avail_in == 0 && fed == compSize) {
                error = "truncated deflate stream";
                return false;
            }
            continue;
        }
        if (ret == Z_BUF_ERROR) {
            if (fed == compSize && zs.avail_in == 0) {
                error = "truncated deflate stream";
                return false;
            }
            if (produced == 0) {
                error = "deflate stream made no progress";
                return false;
            }
            continue;
        }
        error = "deflate decompression failed (zlib code " + std::to_string(ret) + ")";
        return false;
    }
}

struct CentralRecord {
    std::string name;
    uint16_t flags = 0;
    uint16_t method = 0;
    uint32_t crc = 0;
    uint32_t compSize = 0;
    uint32_t uncompSize = 0;
    uint32_t localOffset = 0;
    uint64_t dataOffset = 0;
};

struct ByteRange {
    uint64_t start = 0;
    uint64_t end = 0;
    size_t index = 0;
};

Result<std::vector<ZipEntry>> zipFailure(const std::string& message) {
    return Result<std::vector<ZipEntry>>::failure(message);
}

} // namespace

Result<std::vector<uint8_t>> buildZip(const std::vector<ZipEntry>& entries) {
    using OutResult = Result<std::vector<uint8_t>>;
    try {
        if (entries.size() > kMaxZipEntries) {
            return OutResult::failure("too many ZIP entries: " + std::to_string(entries.size()) +
                                      " (limit " + std::to_string(kMaxZipEntries) + ")");
        }
        if (entries.size() > 0xFFFFu) {
            return OutResult::failure("too many ZIP entries for ZIP32");
        }

        std::unordered_set<std::string> seenNames;
        seenNames.reserve(entries.size());
        uint64_t totalUncompressed = 0;
        for (size_t i = 0; i < entries.size(); ++i) {
            const ZipEntry& e = entries[i];
            if (!isSafeEntryName(e.name)) {
                return OutResult::failure("invalid or unsafe ZIP entry name at index " + std::to_string(i));
            }
            if (!seenNames.insert(e.name).second) {
                return OutResult::failure("duplicate ZIP entry name '" + e.name + "'");
            }
            if (static_cast<uint64_t>(e.data.size()) > kMaxZipEntryUncompressedSize) {
                return OutResult::failure("ZIP entry '" + e.name + "' exceeds the 256 MiB entry size limit");
            }
            if (static_cast<uint64_t>(e.data.size()) > kMaxZipTotalUncompressedSize - totalUncompressed) {
                return OutResult::failure("total uncompressed ZIP data exceeds the 1 GiB limit");
            }
            totalUncompressed += static_cast<uint64_t>(e.data.size());
        }

        std::vector<uint8_t> out;
        std::vector<CentralRecord> central;
        central.reserve(entries.size());

        for (const ZipEntry& e : entries) {
            std::vector<uint8_t> compressed;
            uint16_t method = kMethodStore;
            const uint8_t* payload = e.data.data();
            size_t payloadSize = e.data.size();

            if (e.compress && !e.data.empty()) {
                std::string err;
                if (!deflateRaw(e.data.data(), e.data.size(), compressed, err)) {
                    return OutResult::failure("failed to compress ZIP entry '" + e.name + "': " + err);
                }
                if (compressed.size() < e.data.size()) {
                    method = kMethodDeflate;
                    payload = compressed.data();
                    payloadSize = compressed.size();
                }
            }

            const uint64_t needed =
                static_cast<uint64_t>(out.size()) + 30u + e.name.size() + static_cast<uint64_t>(payloadSize);
            if (needed > kMaxZip32Value) {
                return OutResult::failure("ZIP archive exceeds the 4 GiB ZIP32 limit");
            }
            const uint32_t offset = static_cast<uint32_t>(out.size());
            const uint32_t crc = crc32Of(e.data.data(), e.data.size());

            appendU32(out, kLocalHeaderSig);
            appendU16(out, kVersionNeeded);
            appendU16(out, kFlagsUtf8);
            appendU16(out, method);
            appendU16(out, kDosTime);
            appendU16(out, kDosDate);
            appendU32(out, crc);
            appendU32(out, static_cast<uint32_t>(payloadSize));
            appendU32(out, static_cast<uint32_t>(e.data.size()));
            appendU16(out, static_cast<uint16_t>(e.name.size()));
            appendU16(out, 0); // extra field length
            out.insert(out.end(), e.name.begin(), e.name.end());
            if (payloadSize > 0) {
                out.insert(out.end(), payload, payload + payloadSize);
            }

            CentralRecord rec;
            rec.name = e.name;
            rec.flags = kFlagsUtf8;
            rec.method = method;
            rec.crc = crc;
            rec.compSize = static_cast<uint32_t>(payloadSize);
            rec.uncompSize = static_cast<uint32_t>(e.data.size());
            rec.localOffset = offset;
            central.push_back(std::move(rec));
        }

        const uint64_t cdOffset = out.size();
        if (cdOffset > kMaxZip32Value) {
            return OutResult::failure("ZIP archive exceeds the 4 GiB ZIP32 limit");
        }
        for (const CentralRecord& rec : central) {
            const uint64_t needed =
                static_cast<uint64_t>(out.size()) + 46u + rec.name.size();
            if (needed > kMaxZip32Value) {
                return OutResult::failure("ZIP archive exceeds the 4 GiB ZIP32 limit");
            }
            appendU32(out, kCentralHeaderSig);
            appendU16(out, kVersionMadeBy);
            appendU16(out, kVersionNeeded);
            appendU16(out, rec.flags);
            appendU16(out, rec.method);
            appendU16(out, kDosTime);
            appendU16(out, kDosDate);
            appendU32(out, rec.crc);
            appendU32(out, rec.compSize);
            appendU32(out, rec.uncompSize);
            appendU16(out, static_cast<uint16_t>(rec.name.size()));
            appendU16(out, 0); // extra length
            appendU16(out, 0); // comment length
            appendU16(out, 0); // disk number start
            appendU16(out, 0); // internal attributes
            appendU32(out, 0); // external attributes
            appendU32(out, rec.localOffset);
            out.insert(out.end(), rec.name.begin(), rec.name.end());
        }

        const uint64_t cdSize = static_cast<uint64_t>(out.size()) - cdOffset;
        if (cdSize > kMaxZip32Value || static_cast<uint64_t>(out.size()) + 22u > kMaxZip32Value) {
            return OutResult::failure("ZIP archive exceeds the 4 GiB ZIP32 limit");
        }
        appendU32(out, kEocdSig);
        appendU16(out, 0); // this disk
        appendU16(out, 0); // central directory disk
        appendU16(out, static_cast<uint16_t>(central.size()));
        appendU16(out, static_cast<uint16_t>(central.size()));
        appendU32(out, static_cast<uint32_t>(cdSize));
        appendU32(out, static_cast<uint32_t>(cdOffset));
        appendU16(out, 0); // comment length

        return OutResult::success(std::move(out));
    } catch (const std::bad_alloc&) {
        return OutResult::failure("out of memory while building ZIP archive");
    } catch (const std::exception& e) {
        return OutResult::failure(std::string("failed to build ZIP archive: ") + e.what());
    } catch (...) {
        return OutResult::failure("failed to build ZIP archive: unknown error");
    }
}

Result<std::vector<ZipEntry>> readZip(const uint8_t* data, size_t size) {
    try {
        if (!data) {
            if (size == 0) return zipFailure("invalid ZIP archive: empty data (missing end of central directory)");
            return zipFailure("invalid ZIP archive: null data pointer");
        }
        if (size < 22) {
            return zipFailure("invalid ZIP archive: too small (" + std::to_string(size) +
                              " bytes; minimum is 22)");
        }

        // Locate the EOCD record scanning backwards through the last 64 KiB.
        size_t eocdPos = std::numeric_limits<size_t>::max();
        const size_t window = 22u + 65535u;
        const size_t minPos = size > window ? size - window : 0;
        for (size_t pos = size - 22 + 1; pos-- > minPos;) {
            if (readU32(data + pos) != kEocdSig) continue;
            const uint16_t commentLen = readU16(data + pos + 20);
            if (static_cast<uint64_t>(pos) + 22u + commentLen == static_cast<uint64_t>(size)) {
                eocdPos = pos;
                break;
            }
        }
        if (eocdPos == std::numeric_limits<size_t>::max()) {
            return zipFailure("invalid ZIP archive: end of central directory record not found");
        }

        // Reject ZIP64 locator immediately following/preceding EOCD if present.
        if (eocdPos >= 20 && readU32(data + eocdPos - 20) == kZip64EocdLocatorSig) {
            return zipFailure("ZIP64 archives are not supported");
        }

        const uint8_t* eocd = data + eocdPos;
        const uint16_t diskNumber = readU16(eocd + 4);
        const uint16_t cdDisk = readU16(eocd + 6);
        const uint16_t entriesOnDisk = readU16(eocd + 8);
        const uint16_t entriesTotal = readU16(eocd + 10);
        const uint32_t cdSize = readU32(eocd + 12);
        const uint32_t cdOffset = readU32(eocd + 16);

        if (diskNumber != 0 || cdDisk != 0 || entriesOnDisk != entriesTotal) {
            return zipFailure("multi-disk ZIP archives are not supported");
        }
        if (entriesTotal == 0xFFFFu || cdSize == kMaxZip32Value || cdOffset == kMaxZip32Value) {
            return zipFailure("ZIP64 archives are not supported");
        }
        if (entriesTotal > kMaxZipEntries) {
            return zipFailure("ZIP archive has too many entries: " + std::to_string(entriesTotal) +
                              " (limit " + std::to_string(kMaxZipEntries) + ")");
        }
        if (static_cast<uint64_t>(cdOffset) > eocdPos ||
            static_cast<uint64_t>(cdOffset) + cdSize > static_cast<uint64_t>(eocdPos)) {
            return zipFailure("invalid ZIP archive: central directory is out of bounds");
        }

        const uint64_t cdEnd = static_cast<uint64_t>(cdOffset) + cdSize;
        std::vector<CentralRecord> records;
        records.reserve(entriesTotal);
        std::unordered_set<std::string> names;
        names.reserve(entriesTotal);

        size_t pos = cdOffset;
        uint64_t totalUncompressed = 0;
        for (uint32_t index = 0; index < entriesTotal; ++index) {
            if (cdEnd - pos < 46u) {
                return zipFailure("invalid ZIP archive: truncated central directory entry " + std::to_string(index));
            }
            const uint8_t* p = data + pos;
            if (readU32(p) != kCentralHeaderSig) {
                return zipFailure("invalid ZIP archive: bad central directory signature at entry " +
                                  std::to_string(index));
            }
            const uint16_t flags = readU16(p + 8);
            const uint16_t method = readU16(p + 10);
            const uint32_t crc = readU32(p + 16);
            const uint32_t compSize = readU32(p + 20);
            const uint32_t uncompSize = readU32(p + 24);
            const uint16_t nameLen = readU16(p + 28);
            const uint16_t extraLen = readU16(p + 30);
            const uint16_t commentLen = readU16(p + 32);
            const uint16_t diskStart = readU16(p + 34);
            const uint32_t localOffset = readU32(p + 42);

            const uint64_t recordLen = 46ull + nameLen + extraLen + commentLen;
            if (recordLen > cdEnd - pos) {
                return zipFailure("invalid ZIP archive: central directory entry " + std::to_string(index) +
                                  " extends past the central directory");
            }
            if (diskStart == 0xFFFFu || compSize == kMaxZip32Value || uncompSize == kMaxZip32Value ||
                localOffset == kMaxZip32Value) {
                return zipFailure("ZIP64 archives are not supported");
            }
            if (nameLen == 0) {
                return zipFailure("invalid ZIP archive: entry " + std::to_string(index) + " has an empty name");
            }
            std::string name(reinterpret_cast<const char*>(p + 46), nameLen);
            if (!isSafeEntryName(name)) {
                return zipFailure("invalid or unsafe ZIP entry name '" + name + "'");
            }
            if (!names.insert(name).second) {
                return zipFailure("duplicate ZIP entry name '" + name + "'");
            }
            if (diskStart != 0) {
                return zipFailure("multi-disk ZIP entry '" + name + "' is not supported");
            }
            if ((flags & 0x0001u) != 0) {
                return zipFailure("encrypted ZIP entry '" + name + "' is not supported");
            }
            if ((flags & ~kFlagsUtf8) != 0) {
                return zipFailure("unsupported ZIP flags 0x" + std::to_string(flags) + " on entry '" + name + "'");
            }
            if (method != kMethodStore && method != kMethodDeflate) {
                return zipFailure("unsupported compression method " + std::to_string(method) + " on ZIP entry '" +
                                  name + "'");
            }
            if (static_cast<uint64_t>(uncompSize) > kMaxZipEntryUncompressedSize) {
                return zipFailure("ZIP entry '" + name + "' exceeds the 256 MiB entry size limit");
            }
            if (static_cast<uint64_t>(uncompSize) > kMaxZipTotalUncompressedSize - totalUncompressed) {
                return zipFailure("total uncompressed ZIP data exceeds the 1 GiB limit");
            }
            totalUncompressed += static_cast<uint64_t>(uncompSize);
            if (method == kMethodStore && compSize != uncompSize) {
                return zipFailure("stored ZIP entry '" + name + "' has mismatched compressed/uncompressed sizes");
            }

            CentralRecord rec;
            rec.name = std::move(name);
            rec.flags = flags;
            rec.method = method;
            rec.crc = crc;
            rec.compSize = compSize;
            rec.uncompSize = uncompSize;
            rec.localOffset = localOffset;
            records.push_back(std::move(rec));
            pos += static_cast<size_t>(recordLen);
        }
        if (pos != cdEnd) {
            return zipFailure("invalid ZIP archive: central directory size does not match entry count");
        }

        std::vector<ByteRange> ranges;
        ranges.reserve(records.size());
        for (size_t i = 0; i < records.size(); ++i) {
            CentralRecord& rec = records[i];
            const uint64_t lo = rec.localOffset;
            if (lo + 30u > cdOffset) {
                return zipFailure("invalid ZIP archive: local header for entry '" + rec.name + "' is out of bounds");
            }
            const uint8_t* lp = data + static_cast<size_t>(lo);
            if (readU32(lp) != kLocalHeaderSig) {
                return zipFailure("invalid ZIP archive: bad local header signature for entry '" + rec.name + "'");
            }
            const uint16_t lflags = readU16(lp + 6);
            const uint16_t lmethod = readU16(lp + 8);
            const uint32_t lcrc = readU32(lp + 14);
            const uint32_t lcomp = readU32(lp + 18);
            const uint32_t luncomp = readU32(lp + 22);
            const uint16_t lnameLen = readU16(lp + 26);
            const uint16_t lextraLen = readU16(lp + 28);
            if (lflags != rec.flags || lmethod != rec.method) {
                return zipFailure("invalid ZIP archive: local header of entry '" + rec.name +
                                  "' does not match the central directory");
            }
            if (lcrc != rec.crc || lcomp != rec.compSize || luncomp != rec.uncompSize) {
                return zipFailure("invalid ZIP archive: local header sizes/CRC of entry '" + rec.name +
                                  "' do not match the central directory");
            }
            if (lnameLen != rec.name.size()) {
                return zipFailure("invalid ZIP archive: local header name length mismatch for entry '" +
                                  rec.name + "'");
            }
            const uint64_t nameEnd = lo + 30u + lnameLen;
            if (nameEnd > cdOffset) {
                return zipFailure("invalid ZIP archive: local header for entry '" + rec.name + "' is out of bounds");
            }
            if (std::memcmp(data + lo + 30u, rec.name.data(), lnameLen) != 0) {
                return zipFailure("invalid ZIP archive: local header name mismatch for entry '" + rec.name + "'");
            }
            const uint64_t dataStart = nameEnd + lextraLen;
            const uint64_t dataEnd = dataStart + rec.compSize;
            if (dataStart > cdOffset || dataEnd > cdOffset) {
                return zipFailure("invalid ZIP archive: data for entry '" + rec.name + "' is out of bounds");
            }
            rec.dataOffset = dataStart;
            ranges.push_back({lo, dataEnd, i});
        }

        std::sort(ranges.begin(), ranges.end(), [](const ByteRange& a, const ByteRange& b) {
            return a.start < b.start || (a.start == b.start && a.end < b.end);
        });
        for (size_t i = 1; i < ranges.size(); ++i) {
            if (ranges[i].start < ranges[i - 1].end) {
                return zipFailure("invalid ZIP archive: entries '" + records[ranges[i - 1].index].name + "' and '" +
                                  records[ranges[i].index].name + "' overlap");
            }
        }

        std::vector<ZipEntry> result;
        result.reserve(records.size());
        for (const CentralRecord& rec : records) {
            ZipEntry entry;
            entry.name = rec.name;
            entry.compress = rec.method == kMethodDeflate;
            const uint8_t* compData = data + static_cast<size_t>(rec.dataOffset);
            if (rec.method == kMethodStore) {
                entry.data.assign(compData, compData + rec.compSize);
            } else {
                std::string err;
                if (!inflateRaw(compData, rec.compSize, rec.uncompSize, entry.data, err)) {
                    return zipFailure("failed to decompress ZIP entry '" + rec.name + "': " + err);
                }
            }
            if (crc32Of(entry.data.data(), entry.data.size()) != rec.crc) {
                return zipFailure("CRC32 mismatch for ZIP entry '" + rec.name + "'");
            }
            result.push_back(std::move(entry));
        }
        return Result<std::vector<ZipEntry>>::success(std::move(result));
    } catch (const std::bad_alloc&) {
        return zipFailure("out of memory while reading ZIP archive");
    } catch (const std::exception& e) {
        return zipFailure(std::string("failed to read ZIP archive: ") + e.what());
    } catch (...) {
        return zipFailure("failed to read ZIP archive: unknown error");
    }
}

Result<std::vector<ZipEntry>> readZip(const std::vector<uint8_t>& bytes) {
    return readZip(bytes.data(), bytes.size());
}

} // namespace rme::project
