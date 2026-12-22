#pragma once

#include "core/Model.h"
#include "core/Result.h"

#include <cstdint>
#include <string>
#include <vector>

namespace rme::s3o {

enum class PrimitiveType : int32_t {
    Triangles = 0,
    TriangleStrips = 1,
    Quads = 2,
};

struct S3OPiece {
    std::string name;
    Vec3 offset{0.0f, 0.0f, 0.0f}; // translation from parent piece
    PrimitiveType primitiveType = PrimitiveType::Triangles;
    std::vector<Vertex> vertices;
    std::vector<int32_t> indices; // -1 (0xFFFFFFFF) is an end-of-strip marker in strip pieces
    std::vector<S3OPiece> children;
};

struct S3OFile {
    int32_t version = 0;
    float radius = 0.0f;
    float height = 0.0f;
    Vec3 mid{0.0f, 0.0f, 0.0f};
    std::string texture1;
    std::string texture2;
    S3OPiece root;
};

inline constexpr size_t kHeaderSize = 52;
inline constexpr size_t kPieceSize = 52;
inline constexpr size_t kVertexSize = 32;
inline constexpr size_t kIndexSize = 4;
inline constexpr const char* kMagic = "Spring unit"; // 11 chars + NUL

/// Strict, bounds-checked S3O parser. Rejects truncated files, out-of-range
/// offsets, cycles/shared pieces, invalid names and invalid primitive types.
/// Zero-count sections never dereference their offsets (matching Recoil).
Result<S3OFile> parse(const uint8_t* data, size_t size);
Result<S3OFile> parse(const std::vector<uint8_t>& bytes);

/// Serializes an S3OFile in little-endian layout. Supports all three primitive
/// types; validates indices/counts/offsets so the engine reads valid data.
/// Offsets for sections with zero count are written as 0.
Result<std::vector<uint8_t>> write(const S3OFile& file);

Result<S3OFile> readFile(const std::string& path);
Status writeFile(const std::string& path, const S3OFile& file);

struct S3OImportResult {
    Model model;
    std::vector<Diagnostic> diagnostics;
};

/// Converts an S3O file into the internal model. Strip and quad primitives are
/// converted to triangles exactly like Recoil's SS3OPiece::Trianglize().
/// Preserves piece names, hierarchy, offsets, UVs, normals and header fields.
/// Does not touch the filesystem; texture assets are resolved by the importer.
Result<S3OImportResult> importModel(const uint8_t* data, size_t size,
                                    const std::string& modelName = "unit");
Result<S3OImportResult> importModel(const std::vector<uint8_t>& bytes,
                                    const std::string& modelName = "unit");
Result<S3OImportResult> importFile(const std::string& path);

/// Exports the internal model to S3O bytes. Always writes triangle lists.
/// Rotation/scale (including ancestors, mirroring, negative scale) are baked
/// into vertex positions/normals and winding while piece origins/pivots and
/// hierarchy are preserved via offsets. Header radius/height/mid are taken
/// from model.s3o when autoFit == false, otherwise computed from geometry.
/// Non-fatal compatibility notes are appended to diagnostics if provided.
Result<std::vector<uint8_t>> exportModel(const Model& model, std::vector<Diagnostic>* diagnostics = nullptr);
Status exportFile(const Model& model, const std::string& path, std::vector<Diagnostic>* diagnostics = nullptr);

} // namespace rme::s3o
