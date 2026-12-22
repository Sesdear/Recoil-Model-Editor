#include "formats/s3o/S3OFormat.h"

#include "core/Geometry.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rme::s3o {

namespace {

constexpr size_t kMaxReadFileSize = 512ull * 1024ull * 1024ull;
constexpr size_t kMaxPieces = 100000;
constexpr uint32_t kMaxDepth = 256;
constexpr int32_t kInt32Max = std::numeric_limits<int32_t>::max();

bool isFiniteMat4(const Mat4& m) {
    for (glm::length_t c = 0; c < 4; ++c) {
        for (glm::length_t r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

int32_t readI32LE(const uint8_t* p) {
    return std::bit_cast<int32_t>(readU32LE(p));
}

float readF32LE(const uint8_t* p) {
    return std::bit_cast<float>(readU32LE(p));
}

void writeU32LE(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void writeI32LE(uint8_t* p, int32_t v) {
    writeU32LE(p, std::bit_cast<uint32_t>(v));
}

void writeF32LE(uint8_t* p, float v) {
    writeU32LE(p, std::bit_cast<uint32_t>(v));
}

std::string resultErrorText(const std::vector<Diagnostic>& diagnostics, const std::string& fallback) {
    for (auto it = diagnostics.rbegin(); it != diagnostics.rend(); ++it) {
        if (it->severity == Severity::Error) return it->message;
    }
    return fallback;
}

struct ParseContext {
    std::vector<Diagnostic> diagnostics;
    std::unordered_set<int32_t> visitedPieceOffsets;
    size_t pieceCount = 0;
    size_t vertexByteBudget = 0;
    size_t indexByteBudget = 0;
    size_t stringByteBudget = 0;
};

bool readCString(const uint8_t* data, size_t size, int32_t signedOffset, size_t& budget,
                 std::string& out, std::string& err, const char* what) {
    if (signedOffset < 0) {
        err = std::string(what) + " offset is negative (" + std::to_string(signedOffset) + ")";
        return false;
    }
    const size_t offset = static_cast<size_t>(signedOffset);
    if (offset >= size) {
        err = std::string(what) + " offset " + std::to_string(offset) + " is outside the file";
        return false;
    }
    const void* nul = std::memchr(data + offset, 0, size - offset);
    if (!nul) {
        err = std::string(what) + " at offset " + std::to_string(offset) + " is not NUL-terminated";
        return false;
    }
    const size_t length = static_cast<size_t>(static_cast<const uint8_t*>(nul) - (data + offset));
    if (length + 1 > budget) {
        err = std::string(what) + " data exceeds the file size (overlapping string references)";
        return false;
    }
    budget -= length + 1;
    out.assign(reinterpret_cast<const char*>(data + offset), length);
    return true;
}

bool parsePiece(const uint8_t* data, size_t size, int32_t signedOffset, uint32_t depth,
                ParseContext& ctx, S3OPiece& out, std::string& err) {
    if (depth > kMaxDepth) {
        err = "S3O piece hierarchy exceeds maximum depth of " + std::to_string(kMaxDepth);
        return false;
    }
    if (signedOffset < 0) {
        err = "S3O piece offset is negative (" + std::to_string(signedOffset) + ")";
        return false;
    }
    const size_t offset = static_cast<size_t>(signedOffset);
    if (offset < kHeaderSize || offset > size || size - offset < kPieceSize) {
        err = "S3O piece at offset " + std::to_string(offset) + " is truncated or overlaps the header";
        return false;
    }
    if (!ctx.visitedPieceOffsets.insert(signedOffset).second) {
        err = "S3O piece at offset " + std::to_string(offset) +
              " is shared or forms a cycle (already visited)";
        return false;
    }
    if (ctx.pieceCount >= kMaxPieces) {
        err = "S3O file exceeds maximum piece count of " + std::to_string(kMaxPieces);
        return false;
    }
    ++ctx.pieceCount;

    const uint8_t* p = data + offset;
    const int32_t nameOffset = readI32LE(p + 0);
    const int32_t numChildren = readI32LE(p + 4);
    const int32_t childrenOffset = readI32LE(p + 8);
    const int32_t numVertices = readI32LE(p + 12);
    const int32_t verticesOffset = readI32LE(p + 16);
    const int32_t vertexType = readI32LE(p + 20);
    const int32_t primitiveType = readI32LE(p + 24);
    const int32_t vertexTableSize = readI32LE(p + 28);
    const int32_t vertexTableOffset = readI32LE(p + 32);
    const int32_t collisionData = readI32LE(p + 36);
    const float xoffset = readF32LE(p + 40);
    const float yoffset = readF32LE(p + 44);
    const float zoffset = readF32LE(p + 48);

    if (numChildren < 0) {
        err = "S3O piece at offset " + std::to_string(offset) + " has a negative child count";
        return false;
    }
    if (numVertices < 0) {
        err = "S3O piece at offset " + std::to_string(offset) + " has a negative vertex count";
        return false;
    }
    if (vertexTableSize < 0) {
        err = "S3O piece at offset " + std::to_string(offset) + " has a negative index count";
        return false;
    }
    if (primitiveType < 0 || primitiveType > 2) {
        err = "S3O piece at offset " + std::to_string(offset) + " has invalid primitive type " +
              std::to_string(primitiveType);
        return false;
    }
    if (collisionData != 0) {
        err = "S3O piece at offset " + std::to_string(offset) +
              " has non-zero collision data field (" + std::to_string(collisionData) + ")";
        return false;
    }

    std::string name;
    if (!readCString(data, size, nameOffset, ctx.stringByteBudget, name, err, "piece name")) return false;

    if (vertexType != 0) {
        ctx.diagnostics.push_back(Diagnostic::warning(
            "Piece '" + name + "' has non-zero vertexType " + std::to_string(vertexType) +
            "; vertex type is ignored and treated as 0"));
    }

    out = S3OPiece{};
    out.name = std::move(name);
    out.offset = Vec3(xoffset, yoffset, zoffset);
    out.primitiveType = static_cast<PrimitiveType>(primitiveType);

    // Vertices (never dereference offset when count is zero).
    if (numVertices > 0) {
        if (verticesOffset < 0) {
            err = "Piece '" + out.name + "' has a negative vertex array offset";
            return false;
        }
        const size_t voff = static_cast<size_t>(verticesOffset);
        const size_t count = static_cast<size_t>(numVertices);
        if (voff > size || count > (size - voff) / kVertexSize) {
            err = "Piece '" + out.name + "' vertex array is out of bounds or truncated";
            return false;
        }
        const size_t byteCount = count * kVertexSize;
        if (byteCount > ctx.vertexByteBudget) {
            err = "Piece '" + out.name + "' vertex data exceeds the file size (overlapping references)";
            return false;
        }
        ctx.vertexByteBudget -= byteCount;
        out.vertices.resize(count);
        const uint8_t* vp = data + voff;
        for (size_t i = 0; i < count; ++i, vp += kVertexSize) {
            Vertex v;
            v.position = Vec3(readF32LE(vp + 0), readF32LE(vp + 4), readF32LE(vp + 8));
            v.normal = Vec3(readF32LE(vp + 12), readF32LE(vp + 16), readF32LE(vp + 20));
            v.uv = Vec2(readF32LE(vp + 24), readF32LE(vp + 28));
            out.vertices[i] = v;
        }
    }

    // Indices (never dereference offset when count is zero).
    if (vertexTableSize > 0) {
        if (vertexTableOffset < 0) {
            err = "Piece '" + out.name + "' has a negative index array offset";
            return false;
        }
        const size_t ioff = static_cast<size_t>(vertexTableOffset);
        const size_t count = static_cast<size_t>(vertexTableSize);
        if (ioff > size || count > (size - ioff) / kIndexSize) {
            err = "Piece '" + out.name + "' index array is out of bounds or truncated";
            return false;
        }
        const size_t byteCount = count * kIndexSize;
        if (byteCount > ctx.indexByteBudget) {
            err = "Piece '" + out.name + "' index data exceeds the file size (overlapping references)";
            return false;
        }
        ctx.indexByteBudget -= byteCount;
        out.indices.resize(count);
        const uint8_t* ip = data + ioff;
        for (size_t i = 0; i < count; ++i, ip += kIndexSize) {
            out.indices[i] = readI32LE(ip);
        }
    }

    if (out.primitiveType == PrimitiveType::Triangles) {
        if (out.indices.size() % 3 != 0) {
            err = "Piece '" + out.name + "' triangle index count " +
                  std::to_string(out.indices.size()) + " is not divisible by 3";
            return false;
        }
        for (int32_t idx : out.indices) {
            if (idx == -1) {
                err = "Piece '" + out.name + "' contains an end-of-strip marker (-1) in a triangle list";
                return false;
            }
            if (idx < 0 || static_cast<size_t>(idx) >= out.vertices.size()) {
                err = "Piece '" + out.name + "' has an out-of-range vertex index " + std::to_string(idx);
                return false;
            }
        }
    } else if (out.primitiveType == PrimitiveType::TriangleStrips) {
        for (int32_t idx : out.indices) {
            if (idx == -1) continue;
            if (idx < 0 || static_cast<size_t>(idx) >= out.vertices.size()) {
                err = "Piece '" + out.name + "' has an out-of-range vertex index " + std::to_string(idx);
                return false;
            }
        }
    } else { // Quads
        if (out.indices.size() % 4 != 0) {
            err = "Piece '" + out.name + "' quad index count " + std::to_string(out.indices.size()) +
                  " is not divisible by 4";
            return false;
        }
        for (int32_t idx : out.indices) {
            if (idx == -1) {
                err = "Piece '" + out.name + "' contains an end-of-strip marker (-1) in a quad list";
                return false;
            }
            if (idx < 0 || static_cast<size_t>(idx) >= out.vertices.size()) {
                err = "Piece '" + out.name + "' has an out-of-range vertex index " + std::to_string(idx);
                return false;
            }
        }
    }

    // Children (never dereference offset when count is zero).
    if (numChildren > 0) {
        if (childrenOffset < 0) {
            err = "Piece '" + out.name + "' has a negative child table offset";
            return false;
        }
        const size_t coff = static_cast<size_t>(childrenOffset);
        const size_t count = static_cast<size_t>(numChildren);
        if (coff > size || count > (size - coff) / kIndexSize) {
            err = "Piece '" + out.name + "' child table is out of bounds or truncated";
            return false;
        }
        if (count > kMaxPieces - ctx.pieceCount) {
            err = "S3O file exceeds maximum piece count of " + std::to_string(kMaxPieces);
            return false;
        }
        out.children.reserve(count);
        const uint8_t* cp = data + coff;
        for (size_t i = 0; i < count; ++i, cp += kIndexSize) {
            const int32_t childOffset = readI32LE(cp);
            S3OPiece child;
            if (!parsePiece(data, size, childOffset, depth + 1, ctx, child, err)) return false;
            out.children.push_back(std::move(child));
        }
    }

    return true;
}

Result<S3OFile> parseImpl(const uint8_t* data, size_t size) {
    if (!data && size != 0) return fail<S3OFile>("S3O data pointer is null");
    if (size > kMaxReadFileSize) {
        return fail<S3OFile>("S3O file exceeds the maximum supported size of 512 MiB");
    }
    if (size < kHeaderSize) {
        return fail<S3OFile>("S3O file is truncated: header requires 52 bytes, got " + std::to_string(size));
    }

    static constexpr uint8_t kMagicBytes[12] = {
        'S', 'p', 'r', 'i', 'n', 'g', ' ', 'u', 'n', 'i', 't', 0
    };
    if (std::memcmp(data, kMagicBytes, sizeof(kMagicBytes)) != 0) {
        return fail<S3OFile>("Invalid S3O magic (expected \"Spring unit\\0\")");
    }

    const int32_t version = readI32LE(data + 12);
    if (version != 0) {
        return fail<S3OFile>("Unsupported S3O version " + std::to_string(version) + " (expected 0)");
    }

    S3OFile file;
    file.version = version;
    file.radius = readF32LE(data + 16);
    file.height = readF32LE(data + 20);
    file.mid = Vec3(readF32LE(data + 24), readF32LE(data + 28), readF32LE(data + 32));

    const int32_t rootOffset = readI32LE(data + 36);
    const int32_t collisionData = readI32LE(data + 40);
    const int32_t texture1Offset = readI32LE(data + 44);
    const int32_t texture2Offset = readI32LE(data + 48);

    if (rootOffset <= 0) {
        return fail<S3OFile>("S3O root piece offset is invalid (" + std::to_string(rootOffset) + ")");
    }
    if (collisionData != 0) {
        return fail<S3OFile>("S3O header has non-zero collision data field (" +
                             std::to_string(collisionData) + ")");
    }
    if (rootOffset > 0 && static_cast<size_t>(rootOffset) > size) {
        return fail<S3OFile>("S3O root piece offset " + std::to_string(rootOffset) +
                             " is outside the file");
    }

    ParseContext ctx;
    ctx.vertexByteBudget = size;
    ctx.indexByteBudget = size;
    ctx.stringByteBudget = size;

    std::string err;
    if (texture1Offset != 0) {
        if (!readCString(data, size, texture1Offset, ctx.stringByteBudget, file.texture1, err,
                         "first texture name")) {
            return Result<S3OFile>::failure(err, std::move(ctx.diagnostics));
        }
    }
    if (texture2Offset != 0) {
        if (!readCString(data, size, texture2Offset, ctx.stringByteBudget, file.texture2, err,
                         "second texture name")) {
            return Result<S3OFile>::failure(err, std::move(ctx.diagnostics));
        }
    }

    if (!parsePiece(data, size, rootOffset, 0, ctx, file.root, err)) {
        return Result<S3OFile>::failure(err, std::move(ctx.diagnostics));
    }
    return Result<S3OFile>::success(std::move(file), std::move(ctx.diagnostics));
}

bool checkSectionOffset(uint64_t& offset, uint64_t byteCount, std::string& err) {
    if (offset > static_cast<uint64_t>(kInt32Max) ||
        byteCount > static_cast<uint64_t>(kInt32Max) - offset) {
        err = "S3O file exceeds maximum addressable size (INT32_MAX bytes)";
        return false;
    }
    offset += byteCount;
    return true;
}

bool validateS3OPieceForWrite(const S3OPiece& piece, std::string& err) {
    if (piece.name.empty()) {
        err = "S3O piece has an empty name";
        return false;
    }
    if (piece.name.find('\0') != std::string::npos) {
        err = "S3O piece name '" + piece.name + "' contains a NUL byte";
        return false;
    }
    const int32_t prim = static_cast<int32_t>(piece.primitiveType);
    if (prim < 0 || prim > 2) {
        err = "S3O piece '" + piece.name + "' has invalid primitive type " + std::to_string(prim);
        return false;
    }
    if (piece.children.size() > static_cast<size_t>(kInt32Max)) {
        err = "S3O piece '" + piece.name + "' has too many children";
        return false;
    }
    if (piece.vertices.size() > static_cast<size_t>(kInt32Max)) {
        err = "S3O piece '" + piece.name + "' has too many vertices";
        return false;
    }
    if (piece.indices.size() > static_cast<size_t>(kInt32Max)) {
        err = "S3O piece '" + piece.name + "' has too many indices";
        return false;
    }

    if (piece.primitiveType == PrimitiveType::Triangles) {
        if (piece.indices.size() % 3 != 0) {
            err = "S3O piece '" + piece.name + "' triangle index count " +
                  std::to_string(piece.indices.size()) + " is not divisible by 3";
            return false;
        }
        for (int32_t idx : piece.indices) {
            if (idx == -1) {
                err = "S3O piece '" + piece.name +
                      "' contains an end-of-strip marker (-1) in a triangle list";
                return false;
            }
            if (idx < 0 || static_cast<size_t>(idx) >= piece.vertices.size()) {
                err = "S3O piece '" + piece.name + "' has an out-of-range vertex index " +
                      std::to_string(idx);
                return false;
            }
        }
    } else if (piece.primitiveType == PrimitiveType::TriangleStrips) {
        for (int32_t idx : piece.indices) {
            if (idx == -1) continue;
            if (idx < 0 || static_cast<size_t>(idx) >= piece.vertices.size()) {
                err = "S3O piece '" + piece.name + "' has an out-of-range vertex index " +
                      std::to_string(idx);
                return false;
            }
        }
    } else {
        if (piece.indices.size() % 4 != 0) {
            err = "S3O piece '" + piece.name + "' quad index count " +
                  std::to_string(piece.indices.size()) + " is not divisible by 4";
            return false;
        }
        for (int32_t idx : piece.indices) {
            if (idx == -1) {
                err = "S3O piece '" + piece.name +
                      "' contains an end-of-strip marker (-1) in a quad list";
                return false;
            }
            if (idx < 0 || static_cast<size_t>(idx) >= piece.vertices.size()) {
                err = "S3O piece '" + piece.name + "' has an out-of-range vertex index " +
                      std::to_string(idx);
                return false;
            }
        }
    }
    return true;
}

Result<std::vector<uint8_t>> writeImpl(const S3OFile& file) {
    if (file.version != 0) {
        return fail<std::vector<uint8_t>>("Unsupported S3O version " + std::to_string(file.version) +
                                          " (expected 0)");
    }
    if (file.texture1.find('\0') != std::string::npos ||
        file.texture2.find('\0') != std::string::npos) {
        return fail<std::vector<uint8_t>>("S3O texture name contains a NUL byte");
    }

    struct NodeLayout {
        const S3OPiece* piece = nullptr;
        uint64_t structOffset = 0;
        uint64_t nameOffset = 0;
        uint64_t childrenOffset = 0;
        uint64_t verticesOffset = 0;
        uint64_t indicesOffset = 0;
    };

    std::vector<NodeLayout> nodes;
    std::unordered_map<const S3OPiece*, size_t> nodeIndex;
    struct StackEntry {
        const S3OPiece* piece;
        uint32_t depth;
    };
    std::vector<StackEntry> stack;
    stack.push_back({&file.root, 0});

    std::string err;
    while (!stack.empty()) {
        const StackEntry entry = stack.back();
        stack.pop_back();
        if (entry.depth > kMaxDepth) {
            return fail<std::vector<uint8_t>>("S3O piece hierarchy exceeds maximum depth of " +
                                               std::to_string(kMaxDepth));
        }
        if (nodes.size() >= kMaxPieces) {
            return fail<std::vector<uint8_t>>("S3O file exceeds maximum piece count of " +
                                               std::to_string(kMaxPieces));
        }
        if (!validateS3OPieceForWrite(*entry.piece, err)) {
            return fail<std::vector<uint8_t>>(err);
        }
        if (!nodeIndex.emplace(entry.piece, nodes.size()).second) {
            return fail<std::vector<uint8_t>>("S3O piece tree contains a duplicate piece pointer");
        }
        NodeLayout layout;
        layout.piece = entry.piece;
        nodes.push_back(layout);
        for (auto it = entry.piece->children.rbegin(); it != entry.piece->children.rend(); ++it) {
            stack.push_back({&*it, entry.depth + 1});
        }
    }

    uint64_t offset = kHeaderSize;
    const uint64_t structsBytes = static_cast<uint64_t>(nodes.size()) * kPieceSize;
    if (!checkSectionOffset(offset, structsBytes, err)) {
        return fail<std::vector<uint8_t>>(err);
    }
    for (size_t i = 0; i < nodes.size(); ++i) {
        nodes[i].structOffset = kHeaderSize + static_cast<uint64_t>(i) * kPieceSize;
    }

    // Names section.
    for (NodeLayout& node : nodes) {
        node.nameOffset = offset;
        if (!checkSectionOffset(offset, node.piece->name.size() + 1, err)) {
            return fail<std::vector<uint8_t>>(err);
        }
    }

    // Child tables section (zero-count sections get offset 0).
    for (NodeLayout& node : nodes) {
        if (node.piece->children.empty()) {
            node.childrenOffset = 0;
            continue;
        }
        node.childrenOffset = offset;
        if (!checkSectionOffset(offset, static_cast<uint64_t>(node.piece->children.size()) * kIndexSize,
                                err)) {
            return fail<std::vector<uint8_t>>(err);
        }
    }

    // Vertices section.
    for (NodeLayout& node : nodes) {
        if (node.piece->vertices.empty()) {
            node.verticesOffset = 0;
            continue;
        }
        node.verticesOffset = offset;
        if (!checkSectionOffset(offset, static_cast<uint64_t>(node.piece->vertices.size()) * kVertexSize,
                                err)) {
            return fail<std::vector<uint8_t>>(err);
        }
    }

    // Index tables section.
    for (NodeLayout& node : nodes) {
        if (node.piece->indices.empty()) {
            node.indicesOffset = 0;
            continue;
        }
        node.indicesOffset = offset;
        if (!checkSectionOffset(offset, static_cast<uint64_t>(node.piece->indices.size()) * kIndexSize,
                                err)) {
            return fail<std::vector<uint8_t>>(err);
        }
    }

    uint64_t texture1Offset = 0;
    uint64_t texture2Offset = 0;
    if (!file.texture1.empty()) {
        texture1Offset = offset;
        if (!checkSectionOffset(offset, file.texture1.size() + 1, err)) {
            return fail<std::vector<uint8_t>>(err);
        }
    }
    if (!file.texture2.empty()) {
        texture2Offset = offset;
        if (!checkSectionOffset(offset, file.texture2.size() + 1, err)) {
            return fail<std::vector<uint8_t>>(err);
        }
    }

    const uint64_t totalSize = offset;
    if (totalSize > static_cast<uint64_t>(kInt32Max)) {
        return fail<std::vector<uint8_t>>("S3O file exceeds maximum addressable size (INT32_MAX bytes)");
    }

    std::vector<uint8_t> out;
    try {
        out.assign(static_cast<size_t>(totalSize), 0);
    } catch (const std::bad_alloc&) {
        return fail<std::vector<uint8_t>>("Not enough memory to allocate S3O output buffer");
    }

    static constexpr char kMagicField[12] = {
        'S', 'p', 'r', 'i', 'n', 'g', ' ', 'u', 'n', 'i', 't', '\0'
    };
    std::memcpy(out.data(), kMagicField, sizeof(kMagicField));
    writeI32LE(out.data() + 12, 0);
    writeF32LE(out.data() + 16, file.radius);
    writeF32LE(out.data() + 20, file.height);
    writeF32LE(out.data() + 24, file.mid.x);
    writeF32LE(out.data() + 28, file.mid.y);
    writeF32LE(out.data() + 32, file.mid.z);
    writeI32LE(out.data() + 36, static_cast<int32_t>(nodes[0].structOffset));
    writeI32LE(out.data() + 40, 0);
    writeI32LE(out.data() + 44, static_cast<int32_t>(texture1Offset));
    writeI32LE(out.data() + 48, static_cast<int32_t>(texture2Offset));

    // Names.
    for (const NodeLayout& node : nodes) {
        uint8_t* dst = out.data() + static_cast<size_t>(node.nameOffset);
        std::memcpy(dst, node.piece->name.data(), node.piece->name.size());
        dst[node.piece->name.size()] = 0;
    }

    // Child tables.
    for (const NodeLayout& node : nodes) {
        if (node.piece->children.empty()) continue;
        uint8_t* dst = out.data() + static_cast<size_t>(node.childrenOffset);
        for (size_t i = 0; i < node.piece->children.size(); ++i, dst += kIndexSize) {
            const auto it = nodeIndex.find(&node.piece->children[i]);
            writeI32LE(dst, static_cast<int32_t>(nodes[it->second].structOffset));
        }
    }

    // Vertices.
    for (const NodeLayout& node : nodes) {
        if (node.piece->vertices.empty()) continue;
        uint8_t* dst = out.data() + static_cast<size_t>(node.verticesOffset);
        for (const Vertex& v : node.piece->vertices) {
            writeF32LE(dst + 0, v.position.x);
            writeF32LE(dst + 4, v.position.y);
            writeF32LE(dst + 8, v.position.z);
            writeF32LE(dst + 12, v.normal.x);
            writeF32LE(dst + 16, v.normal.y);
            writeF32LE(dst + 20, v.normal.z);
            writeF32LE(dst + 24, v.uv.x);
            writeF32LE(dst + 28, v.uv.y);
            dst += kVertexSize;
        }
    }

    // Indices.
    for (const NodeLayout& node : nodes) {
        if (node.piece->indices.empty()) continue;
        uint8_t* dst = out.data() + static_cast<size_t>(node.indicesOffset);
        for (int32_t idx : node.piece->indices) {
            writeI32LE(dst, idx);
            dst += kIndexSize;
        }
    }

    // Texture names.
    if (!file.texture1.empty()) {
        uint8_t* dst = out.data() + static_cast<size_t>(texture1Offset);
        std::memcpy(dst, file.texture1.data(), file.texture1.size());
        dst[file.texture1.size()] = 0;
    }
    if (!file.texture2.empty()) {
        uint8_t* dst = out.data() + static_cast<size_t>(texture2Offset);
        std::memcpy(dst, file.texture2.data(), file.texture2.size());
        dst[file.texture2.size()] = 0;
    }

    // Piece structs.
    for (const NodeLayout& node : nodes) {
        uint8_t* dst = out.data() + static_cast<size_t>(node.structOffset);
        const S3OPiece& piece = *node.piece;
        writeI32LE(dst + 0, static_cast<int32_t>(node.nameOffset));
        writeI32LE(dst + 4, static_cast<int32_t>(piece.children.size()));
        writeI32LE(dst + 8, static_cast<int32_t>(node.childrenOffset));
        writeI32LE(dst + 12, static_cast<int32_t>(piece.vertices.size()));
        writeI32LE(dst + 16, static_cast<int32_t>(node.verticesOffset));
        writeI32LE(dst + 20, 0);
        writeI32LE(dst + 24, static_cast<int32_t>(piece.primitiveType));
        writeI32LE(dst + 28, static_cast<int32_t>(piece.indices.size()));
        writeI32LE(dst + 32, static_cast<int32_t>(node.indicesOffset));
        writeI32LE(dst + 36, 0);
        writeF32LE(dst + 40, piece.offset.x);
        writeF32LE(dst + 44, piece.offset.y);
        writeF32LE(dst + 48, piece.offset.z);
    }

    return Result<std::vector<uint8_t>>::success(std::move(out));
}

Result<std::vector<uint8_t>> readAllBytes(const std::string& path) {
    std::error_code ec;
    const uintmax_t fileSize = std::filesystem::file_size(path, ec);
    if (ec) {
        return fail<std::vector<uint8_t>>("Cannot read S3O file '" + path + "': " + ec.message());
    }
    if (fileSize > static_cast<uintmax_t>(kMaxReadFileSize)) {
        return fail<std::vector<uint8_t>>("S3O file '" + path + "' exceeds the maximum supported size of 512 MiB");
    }
    const size_t size = static_cast<size_t>(fileSize);
    std::vector<uint8_t> bytes;
    try {
        bytes.resize(size);
    } catch (const std::bad_alloc&) {
        return fail<std::vector<uint8_t>>("Not enough memory to read S3O file '" + path + "'");
    }
    if (size > 0) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            return fail<std::vector<uint8_t>>("Cannot open S3O file '" + path + "' for reading");
        }
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
        if (!in || static_cast<size_t>(in.gcount()) != size) {
            return fail<std::vector<uint8_t>>("Failed to read complete S3O file '" + path + "'");
        }
    }
    return Result<std::vector<uint8_t>>::success(std::move(bytes));
}

Status writeBytesAtomically(const std::string& path, const std::vector<uint8_t>& bytes) {
    namespace fs = std::filesystem;
    const std::string tempPath = path + ".tmp";
    {
        std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            return Status::failure("Cannot open temporary S3O file '" + tempPath + "' for writing");
        }
        if (!bytes.empty()) {
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        out.flush();
        if (!out) {
            out.close();
            std::error_code ec;
            fs::remove(tempPath, ec);
            return Status::failure("Failed to write S3O file '" + path + "'");
        }
        out.close();
        if (!out) {
            std::error_code ec;
            fs::remove(tempPath, ec);
            return Status::failure("Failed to close temporary S3O file '" + tempPath + "'");
        }
    }
    std::error_code ec;
    fs::rename(tempPath, path, ec);
    if (ec) {
        std::error_code removeEc;
        fs::remove(tempPath, removeEc);
        return Status::failure("Failed to replace S3O file '" + path + "': " + ec.message());
    }
    return Status::successStatus();
}

bool convertPieceToModel(const S3OPiece& src, PieceId id, PieceId parent, Model& model,
                         uint32_t depth, std::string& err) {
    if (depth > kMaxDepth) {
        err = "S3O piece hierarchy exceeds maximum depth of " + std::to_string(kMaxDepth);
        return false;
    }
    Piece piece;
    piece.id = id;
    piece.name = src.name;
    piece.parent = parent;
    piece.transform = Transform{};
    piece.transform.position = src.offset;
    piece.restOriginLocal = Vec3(0.0f, 0.0f, 0.0f);
    piece.collision = CollisionVolume{};
    piece.collision.type = CollisionType::Disabled;
    piece.material = 0;
    piece.visible = true;
    piece.locked = false;
    piece.marker = false;

    piece.mesh.vertices = src.vertices;
    piece.mesh.indices.clear();

    switch (src.primitiveType) {
        case PrimitiveType::Triangles: {
            piece.mesh.indices.reserve(src.indices.size());
            for (int32_t idx : src.indices) {
                if (idx < 0 || static_cast<size_t>(idx) >= src.vertices.size()) {
                    err = "S3O piece '" + src.name + "' has an invalid triangle index";
                    return false;
                }
                piece.mesh.indices.push_back(static_cast<uint32_t>(idx));
            }
            break;
        }
        case PrimitiveType::TriangleStrips: {
            if (src.indices.size() >= 3) {
                size_t validWindows = 0;
                for (size_t i = 0; (i + 2) < src.indices.size(); ++i) {
                    if (src.indices[i + 0] != -1 && src.indices[i + 1] != -1 &&
                        src.indices[i + 2] != -1) {
                        ++validWindows;
                    }
                }
                piece.mesh.indices.reserve(validWindows * 3);
                for (size_t i = 0; (i + 2) < src.indices.size(); ++i) {
                    const int32_t a = src.indices[i + 0];
                    const int32_t b = src.indices[i + 1];
                    const int32_t c = src.indices[i + 2];
                    if (a == -1 || b == -1 || c == -1) continue;
                    if (a < 0 || b < 0 || c < 0 ||
                        static_cast<size_t>(a) >= src.vertices.size() ||
                        static_cast<size_t>(b) >= src.vertices.size() ||
                        static_cast<size_t>(c) >= src.vertices.size()) {
                        err = "S3O piece '" + src.name + "' has an invalid strip index";
                        return false;
                    }
                    piece.mesh.indices.push_back(static_cast<uint32_t>(a));
                    piece.mesh.indices.push_back(static_cast<uint32_t>(b));
                    piece.mesh.indices.push_back(static_cast<uint32_t>(c));
                }
            }
            break;
        }
        case PrimitiveType::Quads: {
            if (src.indices.size() % 4 != 0) {
                err = "S3O piece '" + src.name + "' quad index count is not divisible by 4";
                return false;
            }
            piece.mesh.indices.reserve((src.indices.size() / 4) * 6);
            for (size_t i = 0; i < src.indices.size(); i += 4) {
                const int32_t a = src.indices[i + 0];
                const int32_t b = src.indices[i + 1];
                const int32_t c = src.indices[i + 2];
                const int32_t d = src.indices[i + 3];
                if (a < 0 || b < 0 || c < 0 || d < 0 ||
                    static_cast<size_t>(a) >= src.vertices.size() ||
                    static_cast<size_t>(b) >= src.vertices.size() ||
                    static_cast<size_t>(c) >= src.vertices.size() ||
                    static_cast<size_t>(d) >= src.vertices.size()) {
                    err = "S3O piece '" + src.name + "' has an invalid quad index";
                    return false;
                }
                piece.mesh.indices.push_back(static_cast<uint32_t>(a));
                piece.mesh.indices.push_back(static_cast<uint32_t>(b));
                piece.mesh.indices.push_back(static_cast<uint32_t>(c));
                piece.mesh.indices.push_back(static_cast<uint32_t>(a));
                piece.mesh.indices.push_back(static_cast<uint32_t>(c));
                piece.mesh.indices.push_back(static_cast<uint32_t>(d));
            }
            break;
        }
        default:
            err = "S3O piece '" + src.name + "' has an invalid primitive type";
            return false;
    }

    model.pieces.push_back(std::move(piece));
    const size_t pieceIndex = model.pieces.size() - 1;
    for (const S3OPiece& child : src.children) {
        const PieceId childId = model.allocatePieceId();
        model.pieces[pieceIndex].children.push_back(childId);
        if (!convertPieceToModel(child, childId, id, model, depth + 1, err)) return false;
    }
    return true;
}

Vec3 safeNormal(const Mat3& normalMatrix, const Vec3& sourceNormal) {
    Vec3 n = normalMatrix * sourceNormal;
    float lengthSq = glm::dot(n, n);
    if (!isFinite(n) || !std::isfinite(lengthSq) || lengthSq <= 1e-20f) {
        if (isFinite(sourceNormal)) {
            const float sourceLen = glm::length(sourceNormal);
            if (std::isfinite(sourceLen) && sourceLen > 1e-20f) {
                n = sourceNormal / sourceLen;
            } else {
                n = Vec3(0.0f, 1.0f, 0.0f);
            }
        } else {
            n = Vec3(0.0f, 1.0f, 0.0f);
        }
    }
    const float len = glm::length(n);
    if (!std::isfinite(len) || len <= 1e-20f) return Vec3(0.0f, 1.0f, 0.0f);
    n /= len;
    if (!isFinite(n)) return Vec3(0.0f, 1.0f, 0.0f);
    return n;
}

bool convertPieceToS3O(const Piece& src, const Mat4& parentWorld, const Vec3& parentPivot,
                       bool isRoot, uint32_t depth,
                       const std::unordered_map<PieceId, const Piece*>& byId,
                       S3OPiece& out, std::string& err);

// Appends a child subtree to `out`, omitting excluded helper pieces. Included
// descendants of excluded helpers are promoted to the nearest included
// ancestor while preserving their full world transform (including excluded
// ancestors) and their S3O offset relative to the nearest included pivot.
bool appendIncludedChildToS3O(const Piece& child, const Mat4& parentWorldForTransform,
                              const Vec3& nearestIncludedPivot, uint32_t depth,
                              const std::unordered_map<PieceId, const Piece*>& byId,
                              S3OPiece& out, std::string& err) {
    if (depth > kMaxDepth) {
        err = "Model hierarchy exceeds maximum S3O piece depth of " + std::to_string(kMaxDepth);
        return false;
    }
    if (!child.excludedFromExport) {
        S3OPiece converted;
        if (!convertPieceToS3O(child, parentWorldForTransform, nearestIncludedPivot, false, depth,
                               byId, converted, err)) {
            return false;
        }
        out.children.push_back(std::move(converted));
        return true;
    }

    const Mat4 local = localMatrix(child);
    if (!isFiniteMat4(local)) {
        err = "Piece '" + child.name + "' has a non-finite transform matrix";
        return false;
    }
    const Mat4 world = parentWorldForTransform * local;
    if (!isFiniteMat4(world)) {
        err = "Piece '" + child.name + "' transform overflows float precision";
        return false;
    }
    for (PieceId grandchildId : child.children) {
        const auto it = byId.find(grandchildId);
        if (it == byId.end()) {
            err = "Piece '" + child.name + "' references missing child id " +
                  std::to_string(grandchildId);
            return false;
        }
        if (!appendIncludedChildToS3O(*it->second, world, nearestIncludedPivot, depth + 1, byId,
                                      out, err)) {
            return false;
        }
    }
    return true;
}

bool convertPieceToS3O(const Piece& src, const Mat4& parentWorld, const Vec3& parentPivot,
                       bool isRoot, uint32_t depth,
                       const std::unordered_map<PieceId, const Piece*>& byId,
                       S3OPiece& out, std::string& err) {
    if (depth > kMaxDepth) {
        err = "Model hierarchy exceeds maximum S3O piece depth of " + std::to_string(kMaxDepth);
        return false;
    }

    const Mat4 local = localMatrix(src);
    if (!isFiniteMat4(local)) {
        err = "Piece '" + src.name + "' has a non-finite transform matrix";
        return false;
    }
    const Mat4 world = isRoot ? local : parentWorld * local;
    if (!isFiniteMat4(world)) {
        err = "Piece '" + src.name + "' transform overflows float precision";
        return false;
    }

    const Vec3 pivot(world[3]);
    if (!isFinite(pivot)) {
        err = "Piece '" + src.name + "' world pivot is non-finite";
        return false;
    }

    out = S3OPiece{};
    out.name = src.name;
    out.offset = isRoot ? pivot : (pivot - parentPivot);
    if (!isFinite(out.offset)) {
        err = "Piece '" + src.name + "' exported offset is non-finite";
        return false;
    }
    out.primitiveType = PrimitiveType::Triangles;
    out.vertices.reserve(src.mesh.vertices.size());

    const Mat3 linear(world);
    const float determinant = glm::determinant(linear);
    const bool mirrored = determinant < 0.0f;
    const Mat3 normalMatrix = glm::transpose(glm::inverse(linear));

    for (const Vertex& v : src.mesh.vertices) {
        const Vec3 worldPos = Vec3(world * Vec4(v.position, 1.0f));
        const Vec3 baked = worldPos - pivot;
        if (!isFinite(baked)) {
            err = "Baked vertex position for piece '" + src.name + "' is non-finite";
            return false;
        }
        Vertex bakedVertex;
        bakedVertex.position = baked;
        bakedVertex.normal = safeNormal(normalMatrix, v.normal);
        bakedVertex.uv = v.uv;
        out.vertices.push_back(bakedVertex);
    }

    const auto& indices = src.mesh.indices;
    out.indices.reserve(indices.size());
    for (size_t i = 0; i < indices.size(); i += 3) {
        const int32_t a = static_cast<int32_t>(indices[i]);
        const int32_t b = static_cast<int32_t>(indices[i + 1]);
        const int32_t c = static_cast<int32_t>(indices[i + 2]);
        if (mirrored) {
            out.indices.push_back(a);
            out.indices.push_back(c);
            out.indices.push_back(b);
        } else {
            out.indices.push_back(a);
            out.indices.push_back(b);
            out.indices.push_back(c);
        }
    }

    out.children.reserve(src.children.size());
    for (PieceId childId : src.children) {
        const auto it = byId.find(childId);
        if (it == byId.end()) {
            err = "Piece '" + src.name + "' references missing child id " + std::to_string(childId);
            return false;
        }
        if (!appendIncludedChildToS3O(*it->second, world, pivot, depth + 1, byId, out, err)) {
            return false;
        }
    }
    return true;
}

} // namespace

Result<S3OFile> parse(const uint8_t* data, size_t size) {
    return parseImpl(data, size);
}

Result<S3OFile> parse(const std::vector<uint8_t>& bytes) {
    return parseImpl(bytes.data(), bytes.size());
}

Result<std::vector<uint8_t>> write(const S3OFile& file) {
    return writeImpl(file);
}

Result<S3OFile> readFile(const std::string& path) {
    auto bytes = readAllBytes(path);
    if (!bytes) {
        Result<S3OFile> result;
        result.diagnostics = std::move(bytes.diagnostics);
        return result;
    }
    return parse(*bytes);
}

Status writeFile(const std::string& path, const S3OFile& file) {
    auto bytes = write(file);
    if (!bytes) {
        Status status;
        status.success = false;
        status.diagnostics = std::move(bytes.diagnostics);
        return status;
    }
    return writeBytesAtomically(path, *bytes);
}

Result<S3OImportResult> importModel(const uint8_t* data, size_t size,
                                    const std::string& modelName) {
    auto parsed = parse(data, size);
    if (!parsed) {
        Result<S3OImportResult> result;
        result.diagnostics = std::move(parsed.diagnostics);
        return result;
    }

    std::vector<Diagnostic> diagnostics = std::move(parsed.diagnostics);
    const S3OFile& file = *parsed;

    Model model = Model::makeDefault(modelName);
    model.name = modelName;
    model.sourceFormat = "s3o";
    model.texture1 = file.texture1;
    model.texture2 = file.texture2;
    model.s3o.radius = file.radius;
    model.s3o.height = file.height;
    model.s3o.mid = file.mid;
    model.s3o.autoFit = false;
    model.s3o.manualBounds = false;

    model.materials.clear();
    Material material;
    material.name = "default";
    material.colorTexture = file.texture1;
    material.otherTexture = file.texture2;
    model.materials.push_back(std::move(material));

    model.pieces.clear();
    std::string err;
    if (!convertPieceToModel(file.root, kRootPieceId, kInvalidPiece, model, 0, err)) {
        return Result<S3OImportResult>::failure(err, std::move(diagnostics));
    }

    S3OImportResult importResult;
    importResult.model = std::move(model);
    importResult.diagnostics = std::move(diagnostics);
    return Result<S3OImportResult>::success(std::move(importResult));
}

Result<S3OImportResult> importModel(const std::vector<uint8_t>& bytes,
                                    const std::string& modelName) {
    return importModel(bytes.data(), bytes.size(), modelName);
}

Result<S3OImportResult> importFile(const std::string& path) {
    auto bytes = readAllBytes(path);
    if (!bytes) {
        Result<S3OImportResult> result;
        result.diagnostics = std::move(bytes.diagnostics);
        return result;
    }
    return importModel(*bytes, std::string("unit"));
}

Result<std::vector<uint8_t>> exportModel(const Model& model, std::vector<Diagnostic>* diagnostics) {
    std::vector<Diagnostic> warnings;

    auto finishFailure = [&](std::string message) -> Result<std::vector<uint8_t>> {
        Result<std::vector<uint8_t>> result =
            Result<std::vector<uint8_t>>::failure(std::move(message), std::move(warnings));
        if (diagnostics) {
            diagnostics->insert(diagnostics->end(), result.diagnostics.begin(), result.diagnostics.end());
        }
        return result;
    };

    if (model.pieces.empty()) {
        return finishFailure("Model has no pieces (missing root piece id 1)");
    }

    std::unordered_map<PieceId, const Piece*> byId;
    for (const Piece& p : model.pieces) {
        if (p.id == kInvalidPiece) {
            return finishFailure("Piece '" + p.name + "' has invalid id 0");
        }
        if (!byId.emplace(p.id, &p).second) {
            return finishFailure("Model contains duplicate piece id " + std::to_string(p.id));
        }
    }
    if (!byId.contains(kRootPieceId)) {
        return finishFailure("Model has no root piece (id 1)");
    }

    for (const Piece& p : model.pieces) {
        if (p.name.empty()) {
            return finishFailure("Piece id " + std::to_string(p.id) + " has an empty name");
        }
        if (p.name.find('\0') != std::string::npos) {
            return finishFailure("Piece '" + p.name + "' name contains a NUL byte");
        }
        if (!isFinite(p.transform.position) || !isFinite(p.transform.rotation) ||
            !isFinite(p.transform.scale)) {
            return finishFailure("Piece '" + p.name + "' has non-finite transform values");
        }
        const float rotationLengthSq = glm::dot(p.transform.rotation, p.transform.rotation);
        if (!std::isfinite(rotationLengthSq) || rotationLengthSq <= 1e-16f) {
            return finishFailure("Piece '" + p.name + "' has an invalid (zero or non-finite) rotation quaternion");
        }
        if (p.transform.scale.x == 0.0f || p.transform.scale.y == 0.0f ||
            p.transform.scale.z == 0.0f) {
            return finishFailure("Piece '" + p.name + "' has a zero scale component");
        }
        if (!isFiniteMat4(localMatrix(p))) {
            return finishFailure("Piece '" + p.name + "' transform matrix is non-finite");
        }
        const bool includedInExport = p.id == kRootPieceId || !p.excludedFromExport;
        if (includedInExport) {
            if (p.mesh.vertices.size() > static_cast<size_t>(kInt32Max)) {
                return finishFailure("Piece '" + p.name + "' has too many vertices");
            }
            if (p.mesh.indices.size() > static_cast<size_t>(kInt32Max)) {
                return finishFailure("Piece '" + p.name + "' has too many indices");
            }
        }
        if (p.children.size() > static_cast<size_t>(kInt32Max)) {
            return finishFailure("Piece '" + p.name + "' has too many children");
        }
        if (includedInExport) {
            for (const Vertex& v : p.mesh.vertices) {
                if (!isFinite(v.position) || !isFinite(v.normal) ||
                    !std::isfinite(v.uv.x) || !std::isfinite(v.uv.y)) {
                    return finishFailure("Piece '" + p.name + "' has non-finite vertex data");
                }
            }
            if (p.mesh.indices.size() % 3 != 0) {
                return finishFailure("Piece '" + p.name + "' index count " +
                                     std::to_string(p.mesh.indices.size()) +
                                     " is not divisible by 3 (expected triangle list)");
            }
            for (uint32_t idx : p.mesh.indices) {
                if (idx >= p.mesh.vertices.size()) {
                    return finishFailure("Piece '" + p.name + "' has an out-of-range vertex index " +
                                         std::to_string(idx));
                }
            }
        }

        if (p.id == kRootPieceId) {
            if (p.parent != kInvalidPiece) {
                return finishFailure("Root piece (id 1) must not have a parent");
            }
        } else {
            if (p.parent == kInvalidPiece) {
                return finishFailure("Piece '" + p.name + "' is an orphan (no parent)");
            }
            const auto parentIt = byId.find(p.parent);
            if (parentIt == byId.end()) {
                return finishFailure("Piece '" + p.name + "' references missing parent id " +
                                     std::to_string(p.parent));
            }
            (void)parentIt;
        }
        for (PieceId childId : p.children) {
            if (childId == p.id) {
                return finishFailure("Piece '" + p.name + "' lists itself as a child (cycle)");
            }
            const auto childIt = byId.find(childId);
            if (childIt == byId.end()) {
                return finishFailure("Piece '" + p.name + "' references missing child id " +
                                     std::to_string(childId));
            }
            if (childIt->second->parent != p.id) {
                return finishFailure("Child '" + childIt->second->name +
                                     "' does not point back to parent '" + p.name + "'");
            }
        }
    }

    // Traverse from the root to reject cycles/shared children, enforce depth and
    // verify all pieces are reachable in a single tree.
    struct Frame {
        PieceId id;
        uint32_t depth;
    };
    std::vector<Frame> stack;
    stack.push_back({kRootPieceId, 0});
    std::unordered_set<PieceId> visited;
    std::vector<const Piece*> preorder;
    while (!stack.empty()) {
        const Frame frame = stack.back();
        stack.pop_back();
        if (frame.depth > kMaxDepth) {
            return finishFailure("Model hierarchy exceeds maximum S3O piece depth of " +
                                 std::to_string(kMaxDepth));
        }
        if (!visited.insert(frame.id).second) {
            return finishFailure("Model hierarchy contains a cycle or shared piece id " +
                                 std::to_string(frame.id));
        }
        const Piece* piece = byId.at(frame.id);
        preorder.push_back(piece);
        for (auto it = piece->children.rbegin(); it != piece->children.rend(); ++it) {
            stack.push_back({*it, frame.depth + 1});
        }
    }
    if (visited.size() != model.pieces.size()) {
        for (const Piece& p : model.pieces) {
            if (!visited.contains(p.id)) {
                return finishFailure("Piece '" + p.name +
                                     "' is not reachable from root (orphan or cycle)");
            }
        }
        return finishFailure("Model hierarchy contains unreachable pieces");
    }

    // Non-fatal editor-only differences (excluded helpers are not part of the
    // exported S3O tree and must not produce warnings).
    auto includedInExport = [](const Piece& p) {
        return p.id == kRootPieceId || !p.excludedFromExport;
    };
    for (const Piece* p : preorder) {
        if (!includedInExport(*p)) continue;
        if (!p->visible && (!p->mesh.vertices.empty() || !p->mesh.indices.empty())) {
            warnings.push_back(Diagnostic::warning(
                "Hidden piece '" + p->name +
                "' has geometry that is still exported (S3O has no visibility flag)"));
        }
    }
    std::unordered_set<int> pieceMaterials;
    for (const Piece* p : preorder) {
        if (!includedInExport(*p)) continue;
        if (p->material >= 0) pieceMaterials.insert(p->material);
    }
    if (model.materials.size() > 1 || pieceMaterials.size() > 1) {
        warnings.push_back(Diagnostic::warning(
            "S3O supports only one material with at most two textures; piece material assignments "
            "are not stored, all geometry and UVs are exported"));
    }

    S3OFile file;
    file.version = 0;
    file.texture1 = model.texture1;
    file.texture2 = model.texture2;

    if (model.s3o.autoFit) {
        const S3OProperties fit = computeAutoS3O(model);
        file.radius = fit.radius;
        file.height = fit.height;
        file.mid = fit.mid;
    } else {
        file.radius = model.s3o.radius;
        file.height = model.s3o.height;
        file.mid = model.s3o.mid;
    }
    if (!std::isfinite(file.radius) || !std::isfinite(file.height) || !isFinite(file.mid)) {
        return finishFailure("S3O header radius/height/mid values are non-finite");
    }

    std::string err;
    if (!convertPieceToS3O(*byId.at(kRootPieceId), Mat4(1.0f), Vec3(0.0f), true, 0, byId,
                           file.root, err)) {
        return finishFailure(err);
    }

    auto bytes = write(file);
    if (!bytes) {
        const std::string message = resultErrorText(bytes.diagnostics, "Failed to serialize S3O file");
        return finishFailure(message);
    }

    Result<std::vector<uint8_t>> result =
        Result<std::vector<uint8_t>>::success(std::move(*bytes), std::move(warnings));
    if (diagnostics) {
        diagnostics->insert(diagnostics->end(), result.diagnostics.begin(), result.diagnostics.end());
    }
    return result;
}

Status exportFile(const Model& model, const std::string& path, std::vector<Diagnostic>* diagnostics) {
    auto bytes = exportModel(model, diagnostics);
    if (!bytes) {
        Status status;
        status.success = false;
        status.diagnostics = std::move(bytes.diagnostics);
        return status;
    }
    std::vector<Diagnostic> exportDiagnostics = bytes.diagnostics;
    Status status = writeBytesAtomically(path, *bytes);
    if (!status) {
        if (diagnostics) {
            diagnostics->insert(diagnostics->end(), status.diagnostics.begin(), status.diagnostics.end());
        }
        std::vector<Diagnostic> combined = std::move(exportDiagnostics);
        combined.insert(combined.end(), status.diagnostics.begin(), status.diagnostics.end());
        status.diagnostics = std::move(combined);
        return status;
    }
    return Status::successStatus(std::move(exportDiagnostics));
}

} // namespace rme::s3o
