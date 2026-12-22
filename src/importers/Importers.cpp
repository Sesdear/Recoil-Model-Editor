#include "importers/Importers.h"

#include "core/Geometry.h"
#include "core/Transform.h"
#include "formats/s3o/S3OFormat.h"
#include "materials/Texture.h"
#include "scene/SceneOps.h"
#include "scene/TransformOps.h"

#include <assimp/Importer.hpp>
#include <assimp/color4.h>
#include <assimp/material.h>
#include <assimp/matrix4x4.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <assimp/texture.h>
#include <assimp/vector3.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rme {

namespace {

namespace fs = std::filesystem;

constexpr uint64_t kMaxTextureBytesPerModel = 512ull * 1024ull * 1024ull;
constexpr uint32_t kMaxTextureDimension = 65536u;
constexpr size_t kMaxMeshVertices = 20'000'000u;
constexpr size_t kMaxMeshFaces = 20'000'000u;
constexpr size_t kMaxMeshIndices = 60'000'000u;
constexpr uint32_t kMaxFaceIndices = 1'000'000u;
constexpr int kMaxNodeDepth = 1024;

const std::array<const char*, 7> kSupportedExtensions = {".obj", ".fbx", ".stl", ".s3o",
                                                          ".gltf", ".glb", ".dae"};

std::string toLowerAscii(std::string value) {
    for (char& c : value) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return value;
}

std::string trimAscii(const std::string& value) {
    size_t begin = 0;
    size_t end = value.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(value[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
    return value.substr(begin, end - begin);
}

bool equalsIgnoreCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return true;
}

bool isSupportedExtension(const std::string& ext) {
    for (const char* supported : kSupportedExtensions) {
        if (ext == supported) return true;
    }
    return false;
}

std::string pathExtensionLower(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return {};
    if (slash != std::string::npos && dot < slash) return {};
    return toLowerAscii(path.substr(dot));
}

std::string hintToExtension(const std::string& hint) {
    std::string value = trimAscii(hint);
    if (value.empty()) return {};
    const size_t slash = value.find_last_of("/\\");
    if (slash != std::string::npos) {
        const std::string ext = pathExtensionLower(value);
        if (!ext.empty()) return ext;
        value = value.substr(slash + 1);
    }
    if (value.find('.') != std::string::npos) {
        const std::string ext = pathExtensionLower(value);
        if (!ext.empty()) return ext;
    }
    return "." + toLowerAscii(value);
}

std::string supportedFormatsList() {
    std::string list;
    for (size_t i = 0; i < kSupportedExtensions.size(); ++i) {
        if (i > 0) list += ", ";
        list += kSupportedExtensions[i];
    }
    return list;
}

std::string normalizeModelName(const std::string& raw, const std::string& fallback) {
    const std::string trimmed = trimAscii(raw);
    std::string out;
    out.reserve(trimmed.size());
    bool lastUnderscore = false;
    for (unsigned char c : trimmed) {
        if (c == 0) continue;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
            c == '_') {
            out.push_back(static_cast<char>(c));
            lastUnderscore = (c == '_');
        } else {
            if (!out.empty() && !lastUnderscore) {
                out.push_back('_');
                lastUnderscore = true;
            }
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    bool hasContent = false;
    for (char c : out) {
        if (c != '_' && c != '-') {
            hasContent = true;
            break;
        }
    }
    if (!hasContent) return fallback;
    return out;
}

std::string fileStemName(const std::string& path) {
    const fs::path p(path);
    std::string stem = p.stem().string();
    if (stem.empty()) stem = p.filename().string();
    return normalizeModelName(stem, "unit");
}

fs::path sourceParentDirectory(const std::string& sourcePath) {
    if (sourcePath.empty()) return fs::path();
    fs::path parent = fs::path(sourcePath).parent_path();
    if (parent.empty()) parent = fs::path(".");
    return parent;
}

std::string percentDecodePath(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            const auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex(value[i + 1]);
            const int lo = hex(value[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(value[i]);
    }
    return out;
}

std::string expandTexturePathForFilesystem(const std::string& raw) {
    std::string value = trimAscii(raw);
    if (value.rfind("file://", 0) == 0) {
        value.erase(0, 7);
        if (value.rfind("localhost/", 0) == 0) value.erase(0, 9);
    }
    for (char& c : value) {
        if (c == '\\') c = '/';
    }
    value = percentDecodePath(value);
    return value;
}

std::string basenameOfPath(const std::string& raw) {
    const std::string value = expandTexturePathForFilesystem(raw);
    const size_t slash = value.find_last_of('/');
    return slash == std::string::npos ? value : value.substr(slash + 1);
}

bool isAbsoluteishPath(const std::string& path) {
    if (path.empty()) return false;
    if (path[0] == '/') return true;
    if (path.size() >= 2 && path[1] == ':' &&
        ((path[0] >= 'a' && path[0] <= 'z') || (path[0] >= 'A' && path[0] <= 'Z'))) {
        return true;
    }
    return false;
}

std::string normalizeTexturePath(const std::string& raw) {
    const std::string value = expandTexturePathForFilesystem(raw);
    if (value.empty()) return {};
    const bool absolute = isAbsoluteishPath(value);
    std::vector<std::string> segments;
    size_t start = 0;
    while (start <= value.size()) {
        size_t end = value.find('/', start);
        if (end == std::string::npos) end = value.size();
        const std::string segment = value.substr(start, end - start);
        if (!segment.empty() && segment != ".") {
            if (segment == "..") {
                if (!segments.empty() && segments.back() != "..") {
                    segments.pop_back();
                } else if (!absolute) {
                    segments.push_back(segment);
                }
            } else {
                segments.push_back(segment);
            }
        }
        if (end == value.size()) break;
        start = end + 1;
    }
    if (absolute) {
        return segments.empty() ? std::string() : segments.back();
    }
    size_t first = 0;
    while (first < segments.size() && segments[first] == "..") ++first;
    std::string out;
    for (size_t i = first; i < segments.size(); ++i) {
        if (!out.empty()) out.push_back('/');
        out += segments[i];
    }
    return out;
}

std::string normalizeFormatHint(const char* hint, size_t maxLen) {
    if (!hint || maxLen == 0) return {};
    size_t len = 0;
    while (len < maxLen && hint[len] != '\0') ++len;
    std::string format = toLowerAscii(trimAscii(std::string(hint, len)));
    if (format.rfind("image/", 0) == 0) format.erase(0, 6);
    if (format == "jpeg") format = "jpg";
    return format;
}

std::string extensionOfLogicalName(const std::string& name) {
    const std::string ext = pathExtensionLower(name);
    if (ext.size() <= 1) return {};
    std::string value = ext.substr(1);
    if (value == "jpeg") value = "jpg";
    return value;
}

std::string detectImageFormat(const uint8_t* data, size_t size) {
    if (!data || size == 0) return {};
    if (size >= 8 && std::memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0) return "png";
    if (size >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) return "jpg";
    if (size >= 4 && std::memcmp(data, "DDS ", 4) == 0) return "dds";
    if (size >= 2 && data[0] == 'B' && data[1] == 'M') return "bmp";
    if (size >= 6 && (std::memcmp(data, "GIF87a", 6) == 0 || std::memcmp(data, "GIF89a", 6) == 0))
        return "gif";
    return {};
}

std::string firstDiagnosticMessage(const std::vector<Diagnostic>& diagnostics,
                                   const std::string& fallback) {
    for (const Diagnostic& d : diagnostics) {
        if (d.severity == Severity::Error && !d.message.empty()) return d.message;
    }
    for (const Diagnostic& d : diagnostics) {
        if (!d.message.empty()) return d.message;
    }
    return fallback;
}

std::vector<std::string> splitWhitespace(const std::string& value) {
    std::vector<std::string> tokens;
    size_t i = 0;
    while (i < value.size()) {
        while (i < value.size() && std::isspace(static_cast<unsigned char>(value[i]))) ++i;
        if (i >= value.size()) break;
        size_t start = i;
        while (i < value.size() && !std::isspace(static_cast<unsigned char>(value[i]))) ++i;
        tokens.push_back(value.substr(start, i - start));
    }
    return tokens;
}

std::vector<fs::path> findObjMaterialLibDirs(const std::string& sourcePath) {
    std::vector<fs::path> dirs;
    if (sourcePath.empty()) return dirs;
    if (pathExtensionLower(sourcePath) != ".obj") return dirs;
    std::ifstream in(sourcePath, std::ios::binary);
    if (!in) return dirs;
    const fs::path fileDir = sourceParentDirectory(sourcePath);
    std::string line;
    size_t totalRead = 0;
    constexpr size_t kMaxScanBytes = 16ull * 1024ull * 1024ull;
    while (std::getline(in, line)) {
        totalRead += line.size() + 1;
        if (totalRead > kMaxScanBytes) break;
        std::string trimmed = trimAscii(line);
        if (trimmed.rfind("mtllib", 0) != 0) continue;
        if (trimmed.size() <= 6 || !std::isspace(static_cast<unsigned char>(trimmed[6]))) {
            continue;
        }
        const std::string rest = trimAscii(trimmed.substr(6));
        if (rest.empty()) continue;
        std::vector<std::string> candidates{rest};
        for (const std::string& token : splitWhitespace(rest)) candidates.push_back(token);
        for (const std::string& candidateRaw : candidates) {
            const std::string candidate = expandTexturePathForFilesystem(candidateRaw);
            if (candidate.empty()) continue;
            fs::path mtlPath(candidate);
            if (mtlPath.is_relative()) mtlPath = fileDir / mtlPath;
            fs::path dir = mtlPath.parent_path();
            if (!dir.empty()) {
                const std::string key = toLowerAscii(dir.lexically_normal().generic_string());
                bool exists = false;
                for (const fs::path& d : dirs) {
                    if (toLowerAscii(d.lexically_normal().generic_string()) == key) {
                        exists = true;
                        break;
                    }
                }
                if (!exists) dirs.push_back(std::move(dir));
            }
        }
    }
    return dirs;
}

std::vector<fs::path> buildTextureCandidates(const std::string& raw, const fs::path& fileDir,
                                             const std::vector<fs::path>& materialLibDirs,
                                             bool s3o) {
    std::vector<fs::path> out;
    std::unordered_set<std::string> seen;
    const auto add = [&](const fs::path& p) {
        if (p.empty()) return;
        const std::string normalized = p.lexically_normal().generic_string();
        if (normalized.empty()) return;
        if (seen.insert(normalized).second) out.push_back(p);
    };
    const std::string expanded = expandTexturePathForFilesystem(raw);
    if (expanded.empty()) return out;
    const std::string base = basenameOfPath(expanded);
    const fs::path rawPath(expanded);
    if (isAbsoluteishPath(expanded) || rawPath.is_absolute()) {
        add(rawPath);
        if (!fileDir.empty() && !base.empty()) {
            add(fileDir / base);
            add(fileDir / ".." / "unittextures" / base);
            add(fileDir / "unittextures" / base);
        }
        for (const fs::path& dir : materialLibDirs) {
            if (!dir.empty() && !base.empty()) add(dir / base);
        }
        return out;
    }

    if (s3o) {
        if (!fileDir.empty()) {
            add(fileDir / ".." / expanded);
            if (!base.empty()) {
                add(fileDir / ".." / "unittextures" / base);
                add(fileDir / "unittextures" / base);
            }
            add(fileDir / expanded);
            if (!base.empty()) add(fileDir / base);
            if (!base.empty()) add(fileDir / ".." / base);
        }
        add(rawPath);
    } else {
        add(rawPath);
        if (!fileDir.empty()) {
            add(fileDir / expanded);
            if (!base.empty()) add(fileDir / base);
            add(fileDir / ".." / expanded);
            if (!base.empty()) {
                add(fileDir / ".." / "unittextures" / base);
                add(fileDir / "unittextures" / base);
            }
        }
    }
    for (const fs::path& dir : materialLibDirs) {
        if (dir.empty()) continue;
        add(dir / expanded);
        if (!base.empty()) add(dir / base);
        add(dir / ".." / expanded);
        if (!base.empty()) add(dir / ".." / "unittextures" / base);
    }
    return out;
}

bool pathExistsRegular(const fs::path& p, fs::path* outNormalized = nullptr) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec) || ec) return false;
    fs::path normalized = p.lexically_normal();
    if (outNormalized) *outNormalized = normalized;
    return true;
}

std::optional<fs::path> findExistingTextureFile(const std::vector<fs::path>& candidates) {
    for (const fs::path& candidate : candidates) {
        fs::path normalized;
        if (pathExistsRegular(candidate, &normalized)) return normalized;
    }
    return std::nullopt;
}

Mat4 toGlmMatrix(const aiMatrix4x4& m) {
    return Mat4(static_cast<float>(m.a1), static_cast<float>(m.b1), static_cast<float>(m.c1),
                static_cast<float>(m.d1), static_cast<float>(m.a2), static_cast<float>(m.b2),
                static_cast<float>(m.c2), static_cast<float>(m.d2), static_cast<float>(m.a3),
                static_cast<float>(m.b3), static_cast<float>(m.c3), static_cast<float>(m.d3),
                static_cast<float>(m.a4), static_cast<float>(m.b4), static_cast<float>(m.c4),
                static_cast<float>(m.d4));
}

bool isFiniteMatrix(const Mat4& m) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

Mat4 axisConversionMatrix(ImportOptions::AxisConversion axis) {
    Mat4 m(0.0f);
    m[3][3] = 1.0f;
    switch (axis) {
    case ImportOptions::AxisConversion::ZUpToYUp:
        // (x, y, z) -> (x, z, -y)
        m[0][0] = 1.0f;
        m[2][1] = 1.0f;
        m[1][2] = -1.0f;
        break;
    case ImportOptions::AxisConversion::YUpToZUp:
        // (x, y, z) -> (x, -z, y)
        m[0][0] = 1.0f;
        m[2][1] = -1.0f;
        m[1][2] = 1.0f;
        break;
    case ImportOptions::AxisConversion::None:
    default:
        m[0][0] = 1.0f;
        m[1][1] = 1.0f;
        m[2][2] = 1.0f;
        break;
    }
    return m;
}

bool buildConversionMatrix(const ImportOptions& options, Mat4& out, std::string& error) {
    if (!std::isfinite(options.scale) || options.scale == 0.0f) {
        error = "Invalid import scale: scale must be finite and non-zero";
        return false;
    }
    const float unit = unitScaleFactor(options.unit);
    if (!std::isfinite(unit) || unit <= 0.0f) {
        error = "Invalid import unit scale factor";
        return false;
    }
    const float uniform = options.scale * unit;
    if (!std::isfinite(uniform) || uniform == 0.0f) {
        error = "Invalid combined import scale (scale * unit factor)";
        return false;
    }
    Mat4 scaleMatrix(0.0f);
    scaleMatrix[0][0] = uniform;
    scaleMatrix[1][1] = uniform;
    scaleMatrix[2][2] = uniform;
    scaleMatrix[3][3] = 1.0f;

    Mat4 invertMatrix(1.0f);
    if (options.invertX) invertMatrix[0][0] = -1.0f;
    if (options.invertY) invertMatrix[1][1] = -1.0f;
    if (options.invertZ) invertMatrix[2][2] = -1.0f;

    out = scaleMatrix * axisConversionMatrix(options.axisConversion) * invertMatrix;
    if (!isFiniteMatrix(out)) {
        error = "Import conversion matrix contains non-finite values";
        return false;
    }
    return true;
}

bool isIdentityMatrix(const Mat4& m, float epsilon = 1e-6f) {
    const Mat4 identity(1.0f);
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (std::fabs(m[c][r] - identity[c][r]) > epsilon) return false;
        }
    }
    return true;
}

bool hasNegativeDeterminant(const Mat4& m) {
    const float det = glm::determinant(Mat3(m));
    return std::isfinite(det) && det < -1e-12f;
}

bool safeDecompose(const Mat4& matrix, Transform& out, bool& decomposedCleanly) {
    decomposedCleanly = false;
    if (!isFiniteMatrix(matrix)) {
        out = Transform{};
        return false;
    }
    Transform candidate;
    const bool ok = decomposeTransform(matrix, candidate);
    const bool rotationValid = isFinite(candidate.rotation) &&
                               std::isfinite(glm::length(candidate.rotation)) &&
                               glm::length(candidate.rotation) > 1e-8f;
    const bool scaleValid = isFinite(candidate.scale) &&
                            std::fabs(candidate.scale.x) >= 1e-20f &&
                            std::fabs(candidate.scale.y) >= 1e-20f &&
                            std::fabs(candidate.scale.z) >= 1e-20f;
    if (!isFinite(candidate.position) || !rotationValid || !scaleValid) {
        candidate = Transform{};
        candidate.position = Vec3(matrix[3]);
        if (!isFinite(candidate.position)) candidate.position = Vec3(0.0f);
        out = candidate;
        return false;
    }
    out = candidate;
    decomposedCleanly = ok;
    return ok;
}

struct TextureStore {
    Model& model;
    std::vector<Diagnostic>& diagnostics;
    bool loadTextures = true;
    bool fromBytes = false;
    std::string format;
    std::string sourcePath;
    size_t totalBytes = 0;
    bool sawTextureReference = false;
    bool warnedDisabled = false;
    std::unordered_set<std::string> warnedKeys;
    std::unordered_map<std::string, std::string> resolvedPathNames;

    TextureStore(Model& m, std::vector<Diagnostic>& d, bool load, bool bytes, std::string fmt,
                 std::string source)
        : model(m), diagnostics(d), loadTextures(load), fromBytes(bytes), format(std::move(fmt)),
          sourcePath(std::move(source)) {}

    void warnOnce(const std::string& key, const std::string& message) {
        const std::string lowered = toLowerAscii(key);
        if (warnedKeys.insert(lowered).second) {
            diagnostics.push_back(Diagnostic::warning(message));
        }
    }

    static std::string nameKey(const std::string& name) { return toLowerAscii(name); }

    std::string uniqueTextureName(const std::string& base) const {
        std::string desired = base.empty() ? std::string("texture") : base;
        std::unordered_set<std::string> taken;
        taken.reserve(model.textures.size() * 2 + 4);
        for (const TextureAsset& texture : model.textures) taken.insert(nameKey(texture.name));
        if (taken.insert(nameKey(desired)).second) return desired;
        const size_t slash = desired.find_last_of('/');
        const size_t dot = desired.find_last_of('.');
        std::string stem = desired;
        std::string ext;
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash) &&
            dot + 1 < desired.size()) {
            stem = desired.substr(0, dot);
            ext = desired.substr(dot);
        }
        for (uint64_t suffix = 2;; ++suffix) {
            std::string candidate = stem + "_" + std::to_string(suffix) + ext;
            if (taken.insert(nameKey(candidate)).second) return candidate;
        }
    }

    const TextureAsset* findAssetByContent(const std::vector<uint8_t>& data) const {
        if (data.empty()) return nullptr;
        for (const TextureAsset& texture : model.textures) {
            if (texture.data.size() == data.size() &&
                std::memcmp(texture.data.data(), data.data(), data.size()) == 0) {
                return &texture;
            }
        }
        return nullptr;
    }

    std::string addTextureAsset(TextureAsset asset, const std::string& preferredLogicalName) {
        std::string logical =
            preferredLogicalName.empty() ? normalizeTexturePath(asset.name) : preferredLogicalName;
        if (logical.empty()) logical = "texture";
        if (!asset.data.empty()) {
            if (const TextureAsset* existing = findAssetByContent(asset.data)) {
                return existing->name;
            }
        }
        if (asset.data.size() > kMaxTextureBytesPerModel - totalBytes) {
            warnOnce("cap:" + logical,
                     "Texture '" + logical +
                         "' exceeds the 512 MB per-model texture limit and was skipped; reference kept.");
            return logical;
        }
        const std::string unique = uniqueTextureName(logical);
        logical = unique;
        asset.name = logical;
        if (asset.originalPath.empty()) {
            asset.originalPath = sourcePath.empty() ? logical : sourcePath;
        }
        totalBytes += asset.data.size();
        model.textures.push_back(std::move(asset));
        return model.textures.back().name;
    }

    std::string loadExternalTexture(const std::string& rawDisplay, const std::string& logicalName,
                                    const std::vector<fs::path>& candidates) {
        sawTextureReference = true;
        std::string logical = logicalName.empty() ? normalizeTexturePath(rawDisplay) : logicalName;
        if (logical.empty()) logical = "texture";
        if (!loadTextures) return logical;
        if (fromBytes) {
            warnOnce("memorytex:" + rawDisplay,
                     "External texture '" + rawDisplay +
                         "' cannot be resolved when importing from memory; reference '" + logical +
                         "' was kept but not embedded.");
            return logical;
        }

        const std::optional<fs::path> found = findExistingTextureFile(candidates);
        if (!found) {
            warnOnce("missing:" + rawDisplay,
                     "Referenced texture '" + rawDisplay + "' was not found; reference '" + logical +
                         "' was kept.");
            return logical;
        }
        const std::string pathKey = found->generic_string();
        if (const auto it = resolvedPathNames.find(pathKey); it != resolvedPathNames.end()) {
            return it->second;
        }

        std::error_code ec;
        const uint64_t fileSize = fs::file_size(*found, ec);
        if (!ec && fileSize > kMaxTextureBytesPerModel - totalBytes) {
            warnOnce("toolarge:" + pathKey,
                     "Texture '" + rawDisplay +
                         "' exceeds the 512 MB per-model texture limit and was skipped; reference kept.");
            return logical;
        }
        if (!ec && fileSize == 0) {
            warnOnce("emptyfile:" + pathKey,
                     "Texture file '" + found->generic_string() + "' is empty; reference '" + logical +
                         "' was kept.");
            return logical;
        }

        Result<TextureAsset> loaded = loadTextureAsset(found->string(), logical);
        if (!loaded.ok()) {
            const std::string reason =
                firstDiagnosticMessage(loaded.diagnostics, "could not decode texture data");
            warnOnce("loadfail:" + pathKey,
                     "Could not load texture '" + rawDisplay +
                         "' (unsupported or unreadable texture format): " + reason + " Reference '" +
                         logical + "' was kept.");
            return logical;
        }
        TextureAsset asset = std::move(*loaded.value);
        if (asset.data.empty()) {
            warnOnce("emptydata:" + pathKey,
                     "Texture '" + rawDisplay + "' contains no encoded image data; reference '" +
                         logical + "' was kept.");
            return logical;
        }
        if (asset.name.empty()) asset.name = logical;
        if (asset.originalPath.empty()) asset.originalPath = found->generic_string();
        const std::string added = addTextureAsset(std::move(asset), logical);
        resolvedPathNames[pathKey] = added;
        return added;
    }

    void finish() {
        if (sawTextureReference && !loadTextures && !warnedDisabled) {
            warnedDisabled = true;
            diagnostics.push_back(Diagnostic::warning(
                "Texture embedding is disabled (loadTextures=false); texture references were kept as "
                "paths but textures were not embedded."));
        }
    }
};

class AssimpTextureResolver {
public:
    AssimpTextureResolver(const aiScene& scene, TextureStore& store, fs::path fileDir,
                          std::vector<fs::path> materialLibDirs)
        : scene_(scene), store_(store), fileDir_(std::move(fileDir)),
          materialLibDirs_(std::move(materialLibDirs)) {}

    std::string processTextureRef(const std::string& rawPath) {
        store_.sawTextureReference = true;
        if (rawPath.empty()) return {};
        const auto embedded = scene_.GetEmbeddedTextureAndIndex(rawPath.c_str());
        if (embedded.first != nullptr) {
            return processEmbedded(rawPath, *embedded.first, embedded.second);
        }
        if (rawPath[0] == '*') {
            store_.warnOnce("missingembedded:" + rawPath,
                            "Embedded texture reference '" + rawPath +
                                "' was not found in the imported model; reference was kept.");
            return normalizeTexturePath(rawPath);
        }
        std::string logical = normalizeTexturePath(rawPath);
        if (logical.empty()) logical = "texture";
        if (!store_.loadTextures) return logical;
        if (store_.fromBytes) {
            store_.warnOnce("memorytex:" + rawPath,
                            "External texture '" + rawPath +
                                "' cannot be resolved when importing from memory; reference '" +
                                logical + "' was kept but not embedded.");
            return logical;
        }
        const std::vector<fs::path> candidates =
            buildTextureCandidates(rawPath, fileDir_, materialLibDirs_, false);
        return store_.loadExternalTexture(rawPath, logical, candidates);
    }

private:
    std::string embeddedLogicalName(const std::string& rawPath, const aiTexture& texture,
                                    int index, const std::string& detectedFormat) const {
        if (texture.mFilename.length > 0) {
            const std::string fromFilename = normalizeTexturePath(texture.mFilename.C_Str());
            if (!fromFilename.empty() && fromFilename[0] != '*') return fromFilename;
        }
        if (!rawPath.empty() && rawPath[0] != '*') {
            const std::string fromRef = normalizeTexturePath(rawPath);
            if (!fromRef.empty() && fromRef[0] != '*') return fromRef;
        }
        std::string fmt = detectedFormat.empty() ? normalizeFormatHint(texture.achFormatHint, 8)
                                                 : detectedFormat;
        if (fmt == "jpeg") fmt = "jpg";
        const int safeIndex = index >= 0 ? index : 0;
        std::string name = "embedded_" + std::to_string(safeIndex);
        bool validExt = !fmt.empty() && fmt.size() <= 5;
        if (validExt) {
            for (char c : fmt) {
                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
                    validExt = false;
                    break;
                }
            }
        }
        if (validExt) name += "." + fmt;
        return name;
    }

    std::string processEmbedded(const std::string& rawPath, const aiTexture& texture, int index) {
        const std::string hintFormat = normalizeFormatHint(texture.achFormatHint, 8);
        if (!store_.loadTextures) {
            return embeddedLogicalName(rawPath, texture, index, hintFormat);
        }
        if (index >= 0) {
            if (const auto it = embeddedCache_.find(index); it != embeddedCache_.end()) {
                return it->second;
            }
        }

        if (texture.mHeight == 0) {
            const uint64_t byteCount = static_cast<uint64_t>(texture.mWidth);
            if (texture.pcData == nullptr || byteCount == 0) {
                const std::string logical = embeddedLogicalName(rawPath, texture, index, hintFormat);
                store_.warnOnce("emptyembedded:" + std::to_string(index),
                                "Embedded texture '" + logical + "' is empty; reference was skipped.");
                if (index >= 0) embeddedCache_[index] = logical;
                return logical;
            }
            if (byteCount > kMaxTextureBytesPerModel - store_.totalBytes) {
                const std::string logical = embeddedLogicalName(rawPath, texture, index, hintFormat);
                store_.warnOnce("capembedded:" + std::to_string(index),
                                "Embedded texture '" + logical +
                                    "' exceeds the 512 MB per-model texture limit and was skipped; "
                                    "reference was kept.");
                if (index >= 0) embeddedCache_[index] = logical;
                return logical;
            }
            const size_t size = static_cast<size_t>(byteCount);
            std::vector<uint8_t> bytes(size);
            std::memcpy(bytes.data(), reinterpret_cast<const uint8_t*>(texture.pcData), size);

            std::string formatName = hintFormat;
            if (formatName.empty()) formatName = detectImageFormat(bytes.data(), bytes.size());
            std::string logical = normalizeTexturePath(texture.mFilename.C_Str());
            if (logical.empty() || logical[0] == '*') {
                if (!rawPath.empty() && rawPath[0] != '*') logical = normalizeTexturePath(rawPath);
            }
            if (logical.empty() || logical[0] == '*') {
                logical = embeddedLogicalName(rawPath, texture, index, formatName);
            }
            if (formatName.empty()) formatName = extensionOfLogicalName(logical);
            if (formatName.empty()) formatName = "bin";

            uint32_t width = 0;
            uint32_t height = 0;
            const Result<TextureImage> decoded =
                decodeTexture(bytes, "embedded." + formatName);
            if (decoded.ok() && decoded->valid()) {
                width = static_cast<uint32_t>(decoded->width);
                height = static_cast<uint32_t>(decoded->height);
            } else {
                const std::string reason =
                    firstDiagnosticMessage(decoded.diagnostics, "decode failed");
                store_.warnOnce("decodeembedded:" + std::to_string(index),
                                "Could not decode embedded texture '" + logical + "' (format '" +
                                    formatName + "'): " + reason +
                                    "; raw embedded bytes were preserved.");
            }

            if (extensionOfLogicalName(logical).empty() && formatName != "bin" &&
                formatName.size() <= 5) {
                logical += "." + formatName;
            }
            TextureAsset asset;
            asset.name = logical;
            asset.originalPath = store_.sourcePath.empty() ? logical : store_.sourcePath;
            asset.format = formatName;
            asset.data = std::move(bytes);
            asset.width = width;
            asset.height = height;
            const std::string added = store_.addTextureAsset(std::move(asset), logical);
            if (index >= 0) embeddedCache_[index] = added;
            return added;
        }

        // Uncompressed embedded texture: mWidth * mHeight aiTexel entries (ARGB8888).
        const uint64_t width64 = static_cast<uint64_t>(texture.mWidth);
        const uint64_t height64 = static_cast<uint64_t>(texture.mHeight);
        if (texture.pcData == nullptr || width64 == 0 || height64 == 0 ||
            width64 > kMaxTextureDimension || height64 > kMaxTextureDimension) {
            const std::string logical = embeddedLogicalName(rawPath, texture, index, "png");
            store_.warnOnce("badembedded:" + std::to_string(index),
                            "Embedded texture '" + logical +
                                "' has invalid dimensions or data and was skipped; reference kept.");
            if (index >= 0) embeddedCache_[index] = logical;
            return logical;
        }
        const uint64_t pixelCount = width64 * height64;
        if (pixelCount > std::numeric_limits<uint64_t>::max() / 4u ||
            pixelCount * 4u > kMaxTextureBytesPerModel - store_.totalBytes) {
            const std::string logical = embeddedLogicalName(rawPath, texture, index, "png");
            store_.warnOnce("capembedded:" + std::to_string(index),
                            "Embedded texture '" + logical +
                                "' exceeds the 512 MB per-model texture limit and was skipped; "
                                "reference was kept.");
            if (index >= 0) embeddedCache_[index] = logical;
            return logical;
        }
        TextureImage image;
        image.width = static_cast<int>(width64);
        image.height = static_cast<int>(height64);
        image.rgba.resize(static_cast<size_t>(pixelCount) * 4u);
        const size_t pixels = static_cast<size_t>(pixelCount);
        for (size_t i = 0; i < pixels; ++i) {
            const aiTexel& texel = texture.pcData[i];
            image.rgba[i * 4u + 0u] = texel.r;
            image.rgba[i * 4u + 1u] = texel.g;
            image.rgba[i * 4u + 2u] = texel.b;
            image.rgba[i * 4u + 3u] = texel.a;
        }
        Result<std::vector<uint8_t>> encoded = encodePng(image);
        std::string logical = normalizeTexturePath(texture.mFilename.C_Str());
        if (logical.empty() || logical[0] == '*') {
            if (!rawPath.empty() && rawPath[0] != '*') logical = normalizeTexturePath(rawPath);
        }
        if (logical.empty() || logical[0] == '*') {
            logical = embeddedLogicalName(rawPath, texture, index, "png");
        }
        if (extensionOfLogicalName(logical).empty()) logical += ".png";
        if (!encoded.ok()) {
            const std::string reason =
                firstDiagnosticMessage(encoded.diagnostics, "PNG encoding failed");
            store_.warnOnce("encodeembedded:" + std::to_string(index),
                            "Could not encode uncompressed embedded texture '" + logical + "': " +
                                reason + "; texture was skipped.");
            if (index >= 0) embeddedCache_[index] = logical;
            return logical;
        }
        TextureAsset asset;
        asset.name = logical;
        asset.originalPath = store_.sourcePath.empty() ? logical : store_.sourcePath;
        asset.format = "png";
        asset.data = std::move(*encoded.value);
        asset.width = static_cast<uint32_t>(image.width);
        asset.height = static_cast<uint32_t>(image.height);
        const std::string added = store_.addTextureAsset(std::move(asset), logical);
        if (index >= 0) embeddedCache_[index] = added;
        return added;
    }

    const aiScene& scene_;
    TextureStore& store_;
    fs::path fileDir_;
    std::vector<fs::path> materialLibDirs_;
    std::unordered_map<int, std::string> embeddedCache_;
};

Mesh makeGeneratedMissingNormals(const Mesh& source, const std::vector<uint8_t>& needNormal) {
    Mesh mesh = source;
    const bool allNeed = needNormal.size() != mesh.vertices.size();
    if (mesh.vertices.empty()) return mesh;
    std::vector<Vec3> accumulated(mesh.vertices.size(), Vec3(0.0f));
    const size_t triCount = mesh.indices.size() / 3;
    for (size_t t = 0; t < triCount; ++t) {
        const uint32_t i0 = mesh.indices[t * 3 + 0];
        const uint32_t i1 = mesh.indices[t * 3 + 1];
        const uint32_t i2 = mesh.indices[t * 3 + 2];
        if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() || i2 >= mesh.vertices.size())
            continue;
        const Vec3& a = mesh.vertices[i0].position;
        const Vec3& b = mesh.vertices[i1].position;
        const Vec3& c = mesh.vertices[i2].position;
        const Vec3 n = glm::cross(b - a, c - a);
        if (!isFinite(n) || glm::dot(n, n) < 1e-20f) continue;
        accumulated[i0] += n;
        accumulated[i1] += n;
        accumulated[i2] += n;
    }
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const bool missing = allNeed || needNormal[i] != 0;
        const Vec3 existing = mesh.vertices[i].normal;
        const float existingLen2 = glm::dot(existing, existing);
        const bool existingValid =
            isFinite(existing) && std::isfinite(existingLen2) && existingLen2 > 1e-20f;
        if (!missing && existingValid) {
            mesh.vertices[i].normal = existing / std::sqrt(existingLen2);
            continue;
        }
        const Vec3& n = accumulated[i];
        const float len2 = glm::dot(n, n);
        if (isFinite(n) && std::isfinite(len2) && len2 > 1e-20f) {
            mesh.vertices[i].normal = n / std::sqrt(len2);
        } else if (existingValid) {
            mesh.vertices[i].normal = existing / std::sqrt(existingLen2);
        } else {
            mesh.vertices[i].normal = Vec3(0.0f, 1.0f, 0.0f);
        }
    }
    return mesh;
}

size_t weldPieceMesh(Mesh& mesh) {
    if (mesh.empty()) return 0;
    struct VertexKey {
        std::array<uint32_t, 8> bits{};
        bool operator==(const VertexKey& other) const noexcept { return bits == other.bits; }
    };
    struct VertexKeyHash {
        size_t operator()(const VertexKey& key) const noexcept {
            uint64_t h = 1469598103934665603ull;
            for (uint32_t value : key.bits) {
                h ^= static_cast<uint64_t>(value);
                h *= 1099511628211ull;
            }
            return static_cast<size_t>(h ^ (h >> 32));
        }
    };
    const auto canonicalBits = [](float value) -> uint32_t {
        if (value == 0.0f) value = 0.0f;
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    };
    const auto makeKey = [&](const Vertex& v) {
        VertexKey key;
        key.bits[0] = canonicalBits(v.position.x);
        key.bits[1] = canonicalBits(v.position.y);
        key.bits[2] = canonicalBits(v.position.z);
        key.bits[3] = canonicalBits(v.normal.x);
        key.bits[4] = canonicalBits(v.normal.y);
        key.bits[5] = canonicalBits(v.normal.z);
        key.bits[6] = canonicalBits(v.uv.x);
        key.bits[7] = canonicalBits(v.uv.y);
        return key;
    };

    std::unordered_map<VertexKey, uint32_t, VertexKeyHash> map;
    map.reserve(mesh.vertices.size());
    std::vector<Vertex> newVertices;
    newVertices.reserve(mesh.vertices.size());
    std::vector<uint32_t> remap(mesh.vertices.size(), 0);
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const VertexKey key = makeKey(mesh.vertices[i]);
        const auto [it, inserted] = map.emplace(key, static_cast<uint32_t>(newVertices.size()));
        if (inserted) {
            remap[i] = static_cast<uint32_t>(newVertices.size());
            newVertices.push_back(mesh.vertices[i]);
        } else {
            remap[i] = it->second;
        }
    }
    const size_t before = mesh.vertices.size();
    if (newVertices.size() == before) return 0;
    std::vector<uint32_t> newIndices;
    newIndices.reserve(mesh.indices.size());
    for (uint32_t index : mesh.indices) {
        if (index >= remap.size()) continue;
        newIndices.push_back(remap[index]);
    }
    mesh.vertices = std::move(newVertices);
    mesh.indices = std::move(newIndices);
    return before - mesh.vertices.size();
}

void weldModelVertices(Model& model, std::vector<Diagnostic>& diagnostics) {
    size_t before = 0;
    size_t after = 0;
    size_t changedPieces = 0;
    for (Piece& piece : model.pieces) {
        before += piece.mesh.vertices.size();
        const size_t removed = weldPieceMesh(piece.mesh);
        if (removed > 0) ++changedPieces;
        after += piece.mesh.vertices.size();
    }
    const size_t removedTotal = before - after;
    std::string message = "Vertex welding merged " + std::to_string(removedTotal) +
                          " duplicate vertices (" + std::to_string(before) + " -> " +
                          std::to_string(after) + " vertices)";
    if (removedTotal > 0) {
        message += " across " + std::to_string(changedPieces) + " piece(s).";
    } else {
        message += "; no duplicate vertices were found.";
    }
    diagnostics.push_back(Diagnostic::info(std::move(message)));
}

int ensureDefaultMaterial(Model& model) {
    if (!model.materials.empty()) return 0;
    Material material;
    material.name = "default";
    model.materials.push_back(std::move(material));
    return 0;
}

struct FlattenGroup {
    int material = 0;
    Mesh mesh;
};

bool flattenModelByMaterial(Model& model, std::vector<Diagnostic>& diagnostics) {
    Piece* rootPtr = model.findPiece(kRootPieceId);
    if (!rootPtr) {
        model.root();
        rootPtr = model.findPiece(kRootPieceId);
    }
    const Piece originalRoot = *rootPtr;
    ensureDefaultMaterial(model);

    std::vector<FlattenGroup> groups;
    size_t originalMeshPieces = 0;
    bool overflow = false;
    std::string error;

    const std::function<void(const Piece&, const Mat4&, int, std::unordered_set<PieceId>&)> visit =
        [&](const Piece& piece, const Mat4& parentWorld, int depth,
            std::unordered_set<PieceId>& visited) {
            if (overflow || depth > kMaxNodeDepth) return;
            if (!visited.insert(piece.id).second) return;
            const Mat4 world = parentWorld * transformMatrix(piece.transform);
            if (!piece.mesh.empty()) {
                ++originalMeshPieces;
                int materialIndex = piece.material;
                if (materialIndex < 0 ||
                    materialIndex >= static_cast<int>(model.materials.size())) {
                    materialIndex = 0;
                }
                FlattenGroup* group = nullptr;
                for (FlattenGroup& existing : groups) {
                    if (existing.material == materialIndex) {
                        group = &existing;
                        break;
                    }
                }
                if (!group) {
                    groups.push_back(FlattenGroup{materialIndex, Mesh{}});
                    group = &groups.back();
                }
                const Mesh& source = piece.mesh;
                const uint64_t base = group->mesh.vertices.size();
                if (base + source.vertices.size() > std::numeric_limits<uint32_t>::max()) {
                    overflow = true;
                    error = "Flattened model mesh exceeds 32-bit vertex index range";
                    return;
                }
                if (group->mesh.indices.size() > kMaxMeshIndices ||
                    source.indices.size() > kMaxMeshIndices - group->mesh.indices.size()) {
                    overflow = true;
                    error = "Flattened model exceeds maximum triangle index count";
                    return;
                }
                const Mat3 linear(world);
                const float det = glm::determinant(linear);
                const bool mirrored = std::isfinite(det) && det < 0.0f;
                Mat3 normalMatrix(1.0f);
                if (std::isfinite(det) && std::fabs(det) > 1e-12f) {
                    normalMatrix = glm::transpose(glm::inverse(linear));
                }
                group->mesh.vertices.reserve(group->mesh.vertices.size() + source.vertices.size());
                for (const Vertex& v : source.vertices) {
                    Vertex out;
                    const Vec3 position = Vec3(world * Vec4(v.position, 1.0f));
                    out.position = isFinite(position) ? position : Vec3(0.0f);
                    Vec3 normal = normalMatrix * v.normal;
                    const float len2 = glm::dot(normal, normal);
                    if (isFinite(normal) && std::isfinite(len2) && len2 > 1e-20f) {
                        out.normal = normal / std::sqrt(len2);
                    } else {
                        out.normal = Vec3(0.0f, 1.0f, 0.0f);
                    }
                    out.uv = (std::isfinite(v.uv.x) && std::isfinite(v.uv.y)) ? v.uv : Vec2(0.0f);
                    group->mesh.vertices.push_back(out);
                }
                const size_t triCount = source.indices.size() / 3;
                group->mesh.indices.reserve(group->mesh.indices.size() + triCount * 3);
                for (size_t t = 0; t < triCount; ++t) {
                    const uint32_t i0 = source.indices[t * 3 + 0];
                    const uint32_t i1 = source.indices[t * 3 + 1];
                    const uint32_t i2 = source.indices[t * 3 + 2];
                    if (i0 >= source.vertices.size() || i1 >= source.vertices.size() ||
                        i2 >= source.vertices.size()) {
                        continue;
                    }
                    const uint32_t a = static_cast<uint32_t>(base + i0);
                    const uint32_t b = static_cast<uint32_t>(base + i1);
                    const uint32_t c = static_cast<uint32_t>(base + i2);
                    if (mirrored) {
                        group->mesh.indices.push_back(a);
                        group->mesh.indices.push_back(c);
                        group->mesh.indices.push_back(b);
                    } else {
                        group->mesh.indices.push_back(a);
                        group->mesh.indices.push_back(b);
                        group->mesh.indices.push_back(c);
                    }
                }
            }
            for (PieceId childId : piece.children) {
                const Piece* child = model.findPiece(childId);
                if (child) visit(*child, world, depth + 1, visited);
            }
        };

    std::unordered_set<PieceId> visited;
    visit(originalRoot, Mat4(1.0f), 0, visited);
    if (overflow) {
        diagnostics.push_back(Diagnostic::error(error));
        return false;
    }

    Piece newRoot = originalRoot;
    newRoot.parent = kInvalidPiece;
    newRoot.children.clear();
    newRoot.transform = Transform{};
    newRoot.mesh.clear();
    newRoot.material = -1;
    newRoot.collision = CollisionVolume{};
    newRoot.collision.type = CollisionType::Disabled;
    newRoot.marker = false;

    model.pieces.clear();
    model.pieces.push_back(std::move(newRoot));
    if (groups.size() == 1) {
        Piece& root = model.root();
        root.mesh = std::move(groups.front().mesh);
        root.material = groups.front().material;
    } else if (groups.size() > 1) {
        for (FlattenGroup& group : groups) {
            std::string materialName = "material";
            if (group.material >= 0 &&
                group.material < static_cast<int>(model.materials.size())) {
                const std::string& name = model.materials[group.material].name;
                if (!name.empty()) materialName = name;
            }
            const std::string base = normalizePieceName(materialName);
            Piece piece;
            piece.id = model.allocatePieceId();
            piece.parent = kRootPieceId;
            piece.name = uniquePieceName(model, base);
            piece.transform = Transform{};
            piece.mesh = std::move(group.mesh);
            piece.material = group.material;
            piece.collision = CollisionVolume{};
            piece.collision.type = CollisionType::Disabled;
            piece.visible = true;
            piece.locked = false;
            piece.marker = false;
            const PieceId childId = piece.id;
            model.pieces.push_back(std::move(piece));
            model.root().children.push_back(childId);
        }
    }
    diagnostics.push_back(Diagnostic::warning(
        "Hierarchy was flattened (mergePieces=true): geometry from " +
        std::to_string(originalMeshPieces) +
        " mesh piece(s) was baked into world space and grouped by material."));
    return true;
}

struct ConvertedMesh {
    Mesh mesh;
    std::vector<uint8_t> needNormal;
};

struct MaterialGroup {
    int material = 0;
    Mesh mesh;
    std::vector<uint8_t> needNormal;
};

struct AssimpBuildState {
    Model& model;
    const aiScene& scene;
    const ImportOptions& options;
    std::vector<Diagnostic>& diagnostics;
    std::string format;
    std::string modelName;
    std::string sourcePath;
    fs::path fileDir;
    bool isStl = false;
    bool fromBytes = false;
    TextureStore textureStore;
    AssimpTextureResolver textureResolver;
    std::vector<int> sceneMaterialToRme;
    int fallbackMaterial = -1;
    int stlDefaultMaterial = -1;
    bool warnedMissingUV = false;
    bool warnedMissingNormals = false;
    bool warnedNegativeDet = false;
    bool warnedDecomposition = false;
    bool warnedInvalidMaterial = false;
    bool warnedMissingMaterial = false;
    size_t droppedPoints = 0;
    size_t droppedLines = 0;
    size_t invalidIndexFaces = 0;
    size_t nonFiniteVertices = 0;
    std::string fatalError;

    AssimpBuildState(Model& m, const aiScene& s, const ImportOptions& o,
                     std::vector<Diagnostic>& d, std::string fmt, std::string name,
                     std::string source, bool bytes, fs::path dir,
                     std::vector<fs::path> materialLibDirs)
        : model(m), scene(s), options(o), diagnostics(d), format(std::move(fmt)),
          modelName(std::move(name)), sourcePath(std::move(source)), fileDir(std::move(dir)),
          isStl(format == "stl"), fromBytes(bytes),
          textureStore(m, d, o.loadTextures, bytes, format, sourcePath),
          textureResolver(s, textureStore, fileDir, std::move(materialLibDirs)) {
        sceneMaterialToRme.assign(static_cast<size_t>(scene.mNumMaterials), -1);
    }

    void warnOnce(bool& flag, const std::string& message) {
        if (flag) return;
        flag = true;
        diagnostics.push_back(Diagnostic::warning(message));
    }
};

std::string uniqueMaterialName(const Model& model, const std::string& raw) {
    std::string trimmed = trimAscii(raw);
    trimmed.erase(std::remove(trimmed.begin(), trimmed.end(), '\0'), trimmed.end());
    if (trimmed.empty() || equalsIgnoreCase(trimmed, "DefaultMaterial")) trimmed = "default";
    std::unordered_set<std::string> taken;
    for (const Material& material : model.materials) taken.insert(toLowerAscii(material.name));
    if (taken.insert(toLowerAscii(trimmed)).second) return trimmed;
    for (uint64_t suffix = 2;; ++suffix) {
        std::string candidate = trimmed + "_" + std::to_string(suffix);
        if (taken.insert(toLowerAscii(candidate)).second) return candidate;
    }
}

bool getMaterialTexturePath(const aiMaterial& material, aiTextureType type, std::string& out) {
    if (material.GetTextureCount(type) == 0) return false;
    aiString path;
    if (material.GetTexture(type, 0, &path) != AI_SUCCESS) return false;
    if (path.length == 0) return false;
    const char* cstr = path.C_Str();
    if (!cstr || cstr[0] == '\0') return false;
    out = cstr;
    return true;
}

Material convertAiMaterial(AssimpBuildState& state, const aiMaterial& aiMaterial) {
    Material material;
    const std::string rawName = aiMaterial.GetName().C_Str();
    if (trimAscii(rawName).empty() || equalsIgnoreCase(trimAscii(rawName), "DefaultMaterial")) {
        state.warnOnce(state.warnedMissingMaterial,
                       "Imported geometry has no material information; the default material was "
                       "used.");
    }
    material.name = uniqueMaterialName(state.model, rawName);

    aiColor4D diffuseColor(0.8f, 0.8f, 0.8f, 1.0f);
    bool hasDiffuseColor =
        aiMaterial.Get(AI_MATKEY_COLOR_DIFFUSE, diffuseColor) == AI_SUCCESS;
    if (!hasDiffuseColor) {
        if (aiMaterial.Get(AI_MATKEY_BASE_COLOR, diffuseColor) != AI_SUCCESS) {
            diffuseColor = aiColor4D(0.8f, 0.8f, 0.8f, 1.0f);
        } else {
            hasDiffuseColor = true;
        }
    }
    if (std::isfinite(static_cast<float>(diffuseColor.r)) &&
        std::isfinite(static_cast<float>(diffuseColor.g)) &&
        std::isfinite(static_cast<float>(diffuseColor.b))) {
        material.diffuse = Vec3(static_cast<float>(diffuseColor.r),
                                static_cast<float>(diffuseColor.g),
                                static_cast<float>(diffuseColor.b));
    }

    aiColor4D specularColor(0.1f, 0.1f, 0.1f, 1.0f);
    if (aiMaterial.Get(AI_MATKEY_COLOR_SPECULAR, specularColor) == AI_SUCCESS &&
        std::isfinite(static_cast<float>(specularColor.r)) &&
        std::isfinite(static_cast<float>(specularColor.g)) &&
        std::isfinite(static_cast<float>(specularColor.b))) {
        material.specular = Vec3(static_cast<float>(specularColor.r),
                                 static_cast<float>(specularColor.g),
                                 static_cast<float>(specularColor.b));
    }

    float shininess = 16.0f;
    if (aiMaterial.Get(AI_MATKEY_SHININESS, shininess) == AI_SUCCESS &&
        std::isfinite(shininess)) {
        material.shininess = shininess;
    }

    float opacity = 1.0f;
    const bool hasOpacity = aiMaterial.Get(AI_MATKEY_OPACITY, opacity) == AI_SUCCESS;
    if (!hasOpacity && hasDiffuseColor && std::isfinite(static_cast<float>(diffuseColor.a))) {
        opacity = static_cast<float>(diffuseColor.a);
    }
    if (!std::isfinite(opacity)) opacity = 1.0f;
    material.opacity = std::clamp(opacity, 0.0f, 1.0f);

    std::string colorPath;
    if (getMaterialTexturePath(aiMaterial, aiTextureType_BASE_COLOR, colorPath) ||
        getMaterialTexturePath(aiMaterial, aiTextureType_DIFFUSE, colorPath)) {
        material.colorTexture = state.textureResolver.processTextureRef(colorPath);
    }

    std::string otherPath;
    const std::array<aiTextureType, 6> otherTypes = {
        aiTextureType_EMISSIVE, aiTextureType_EMISSION_COLOR, aiTextureType_SPECULAR,
        aiTextureType_AMBIENT,  aiTextureType_REFLECTION,     aiTextureType_LIGHTMAP};
    for (aiTextureType type : otherTypes) {
        if (getMaterialTexturePath(aiMaterial, type, otherPath)) break;
    }
    if (!otherPath.empty()) {
        material.otherTexture = state.textureResolver.processTextureRef(otherPath);
    }
    return material;
}

int ensureStlDefaultMaterial(AssimpBuildState& state) {
    if (state.stlDefaultMaterial >= 0) return state.stlDefaultMaterial;
    Material material;
    material.name = uniqueMaterialName(state.model, "default");
    state.model.materials.push_back(std::move(material));
    state.stlDefaultMaterial = static_cast<int>(state.model.materials.size()) - 1;
    return state.stlDefaultMaterial;
}

int ensureFallbackMaterial(AssimpBuildState& state) {
    if (state.fallbackMaterial >= 0) return state.fallbackMaterial;
    Material material;
    material.name = uniqueMaterialName(state.model, "default");
    state.model.materials.push_back(std::move(material));
    state.fallbackMaterial = static_cast<int>(state.model.materials.size()) - 1;
    return state.fallbackMaterial;
}

int resolveMaterialIndex(AssimpBuildState& state, unsigned int sceneMaterialIndex) {
    if (state.isStl) return ensureStlDefaultMaterial(state);
    const bool validIndex = sceneMaterialIndex < state.scene.mNumMaterials &&
                            state.scene.mMaterials != nullptr &&
                            state.scene.mMaterials[sceneMaterialIndex] != nullptr;
    if (!validIndex) {
        state.warnOnce(state.warnedInvalidMaterial,
                       "Imported mesh referenced a missing material; the default material was used.");
        return ensureFallbackMaterial(state);
    }
    int& cached = state.sceneMaterialToRme[sceneMaterialIndex];
    if (cached >= 0) return cached;
    Material converted =
        convertAiMaterial(state, *state.scene.mMaterials[sceneMaterialIndex]);
    state.model.materials.push_back(std::move(converted));
    cached = static_cast<int>(state.model.materials.size()) - 1;
    return cached;
}

bool convertAiMesh(AssimpBuildState& state, const aiMesh& mesh, const std::string& label,
                   ConvertedMesh& out) {
    out = ConvertedMesh{};
    if (mesh.mNumVertices == 0 || mesh.mNumFaces == 0) return true;
    if (static_cast<size_t>(mesh.mNumVertices) > kMaxMeshVertices ||
        static_cast<size_t>(mesh.mNumFaces) > kMaxMeshFaces) {
        state.fatalError = "Mesh '" + label +
                           "' exceeds importer vertex/face limits (vertices=" +
                           std::to_string(mesh.mNumVertices) +
                           ", faces=" + std::to_string(mesh.mNumFaces) + ").";
        return false;
    }
    if (mesh.mVertices == nullptr || mesh.mFaces == nullptr) {
        state.fatalError = "Mesh '" + label + "' is missing vertex or face data.";
        return false;
    }

    std::vector<uint32_t> triangleIndices;
    const size_t reserveEstimate =
        std::min<size_t>(static_cast<size_t>(mesh.mNumFaces) * 3u, kMaxMeshIndices);
    triangleIndices.reserve(reserveEstimate);
    const auto appendIndex = [&](uint32_t value) -> bool {
        if (triangleIndices.size() >= kMaxMeshIndices) {
            state.fatalError = "Mesh '" + label + "' exceeds maximum triangle index count.";
            return false;
        }
        triangleIndices.push_back(value);
        return true;
    };

    for (unsigned int f = 0; f < mesh.mNumFaces; ++f) {
        const aiFace& face = mesh.mFaces[f];
        const unsigned int count = face.mNumIndices;
        if (count == 0) continue;
        if (count == 1) {
            ++state.droppedPoints;
            continue;
        }
        if (count == 2) {
            ++state.droppedLines;
            continue;
        }
        if (count > kMaxFaceIndices) {
            state.fatalError = "Mesh '" + label + "' contains a face with too many indices (" +
                               std::to_string(count) + ").";
            return false;
        }
        if (count > 3 && !state.options.triangulate) {
            state.fatalError =
                "Mesh '" + label + "' contains a non-triangular polygon face with " +
                std::to_string(count) +
                " vertices, but triangulation is disabled. Enable ImportOptions::triangulate to "
                "import this file.";
            return false;
        }
        if (face.mIndices == nullptr) {
            ++state.invalidIndexFaces;
            continue;
        }
        bool valid = true;
        for (unsigned int k = 0; k < count; ++k) {
            if (face.mIndices[k] >= mesh.mNumVertices) {
                valid = false;
                break;
            }
        }
        if (!valid) {
            ++state.invalidIndexFaces;
            continue;
        }
        if (count == 3) {
            if (!appendIndex(face.mIndices[0]) || !appendIndex(face.mIndices[1]) ||
                !appendIndex(face.mIndices[2])) {
                return false;
            }
        } else {
            const uint32_t first = face.mIndices[0];
            for (unsigned int k = 1; k + 1 < count; ++k) {
                if (!appendIndex(first) || !appendIndex(face.mIndices[k]) ||
                    !appendIndex(face.mIndices[k + 1])) {
                    return false;
                }
            }
        }
    }

    if (triangleIndices.empty()) return true;

    const size_t vertexCount = static_cast<size_t>(mesh.mNumVertices);
    out.mesh.vertices.resize(vertexCount);
    out.needNormal.assign(vertexCount, 1u);
    bool missingNormals = (mesh.mNormals == nullptr);
    const bool missingUVs = (mesh.mTextureCoords[0] == nullptr);
    for (size_t i = 0; i < vertexCount; ++i) {
        Vertex vertex;
        const aiVector3D& position = mesh.mVertices[i];
        const Vec3 pos(static_cast<float>(position.x), static_cast<float>(position.y),
                       static_cast<float>(position.z));
        if (isFinite(pos)) {
            vertex.position = pos;
        } else {
            vertex.position = Vec3(0.0f);
            ++state.nonFiniteVertices;
        }

        bool needNormal = true;
        Vec3 normal(1.0f, 0.0f, 0.0f);
        if (mesh.mNormals != nullptr) {
            const aiVector3D& sourceNormal = mesh.mNormals[i];
            const Vec3 candidate(static_cast<float>(sourceNormal.x),
                                 static_cast<float>(sourceNormal.y),
                                 static_cast<float>(sourceNormal.z));
            const float len2 = glm::dot(candidate, candidate);
            if (isFinite(candidate) && std::isfinite(len2) && len2 > 1e-20f) {
                normal = candidate / std::sqrt(len2);
                needNormal = false;
            } else {
                missingNormals = true;
            }
        }
        vertex.normal = normal;
        out.needNormal[i] = needNormal ? 1u : 0u;

        if (mesh.mTextureCoords[0] != nullptr) {
            const aiVector3D& uv = mesh.mTextureCoords[0][i];
            const float u = static_cast<float>(uv.x);
            const float v = static_cast<float>(uv.y);
            if (std::isfinite(u) && std::isfinite(v)) {
                vertex.uv = Vec2(u, v);
            } else {
                vertex.uv = Vec2(0.0f);
                ++state.nonFiniteVertices;
            }
        } else {
            vertex.uv = Vec2(0.0f);
        }
        out.mesh.vertices[i] = vertex;
    }
    out.mesh.indices = std::move(triangleIndices);

    if (missingUVs) {
        state.warnOnce(state.warnedMissingUV,
                       state.isStl ? std::string("STL format has no texture coordinates; UVs "
                                                 "were set to (0, 0).")
                                   : ("Mesh '" + label +
                                      "' has no texture coordinates; UVs were set to (0, 0)."));
    }
    if (missingNormals) {
        state.warnOnce(state.warnedMissingNormals,
                       state.options.recomputeNormals
                           ? std::string("Imported geometry is missing valid normals; normals will "
                                         "be recomputed because recomputeNormals is enabled.")
                           : ("Imported geometry is missing valid normals; generated area-weighted "
                              "normals were used."));
    }
    return true;
}

bool appendConvertedMeshToGroup(AssimpBuildState& state, ConvertedMesh& converted,
                                const std::string& label, int materialIndex,
                                std::vector<MaterialGroup>& groups) {
    MaterialGroup* group = nullptr;
    for (MaterialGroup& existing : groups) {
        if (existing.material == materialIndex) {
            group = &existing;
            break;
        }
    }
    if (!group) {
        groups.push_back(MaterialGroup{materialIndex, Mesh{}, {}});
        group = &groups.back();
    }
    const uint64_t base = group->mesh.vertices.size();
    if (base + converted.mesh.vertices.size() > std::numeric_limits<uint32_t>::max()) {
        state.fatalError = "Mesh '" + label +
                           "' causes vertex indices to exceed 32-bit range when merged.";
        return false;
    }
    if (group->mesh.indices.size() > kMaxMeshIndices ||
        converted.mesh.indices.size() > kMaxMeshIndices - group->mesh.indices.size()) {
        state.fatalError = "Mesh '" + label +
                           "' exceeds maximum triangle index count when merged.";
        return false;
    }
    group->mesh.vertices.reserve(group->mesh.vertices.size() + converted.mesh.vertices.size());
    for (const Vertex& v : converted.mesh.vertices) group->mesh.vertices.push_back(v);
    group->needNormal.insert(group->needNormal.end(), converted.needNormal.begin(),
                             converted.needNormal.end());
    group->mesh.indices.reserve(group->mesh.indices.size() + converted.mesh.indices.size());
    for (uint32_t index : converted.mesh.indices) {
        group->mesh.indices.push_back(static_cast<uint32_t>(base + index));
    }
    return true;
}

PieceId makeChildPiece(Model& model, PieceId parentId, const std::string& rawName,
                       const Transform& transform, Mesh mesh, int material, bool marker) {
    Piece piece;
    piece.id = model.allocatePieceId();
    piece.parent = parentId;
    piece.name = uniquePieceName(model, normalizePieceName(rawName));
    piece.transform = transform;
    piece.mesh = std::move(mesh);
    piece.material = material;
    piece.collision = CollisionVolume{};
    piece.collision.type = CollisionType::Disabled;
    piece.visible = true;
    piece.locked = false;
    piece.marker = marker;
    const PieceId id = piece.id;
    if (Piece* parent = model.findPiece(parentId)) parent->children.push_back(id);
    model.pieces.push_back(std::move(piece));
    return id;
}

bool processAssimpNode(AssimpBuildState& state, const aiNode& node, PieceId pieceId, int depth,
                       std::unordered_set<const aiNode*>& visited) {
    if (!state.fatalError.empty()) return false;
    if (depth > kMaxNodeDepth) {
        state.fatalError = "Imported node hierarchy exceeds maximum depth (" +
                           std::to_string(kMaxNodeDepth) + ").";
        return false;
    }
    if (!visited.insert(&node).second) {
        state.diagnostics.push_back(
            Diagnostic::warning("Ignored cyclic node reference in imported scene hierarchy."));
        return true;
    }
    const std::string nodeLabel = (!node.mName.C_Str() || node.mName.C_Str()[0] == '\0')
                                      ? std::string("piece")
                                      : std::string(node.mName.C_Str());

    std::vector<MaterialGroup> groups;
    if (node.mNumMeshes > 0) {
        if (node.mMeshes == nullptr) {
            state.diagnostics.push_back(Diagnostic::warning(
                "Imported node '" + nodeLabel + "' has an invalid mesh list; skipped."));
        } else {
            for (unsigned int m = 0; m < node.mNumMeshes; ++m) {
                const unsigned int meshIndex = node.mMeshes[m];
                if (state.scene.mMeshes == nullptr || meshIndex >= state.scene.mNumMeshes ||
                    state.scene.mMeshes[meshIndex] == nullptr) {
                    state.diagnostics.push_back(Diagnostic::warning(
                        "Imported node '" + nodeLabel + "' references a missing mesh; skipped."));
                    continue;
                }
                const aiMesh& aiMesh = *state.scene.mMeshes[meshIndex];
                const std::string label = nodeLabel + "#" + std::to_string(meshIndex);
                ConvertedMesh converted;
                if (!convertAiMesh(state, aiMesh, label, converted)) return false;
                if (converted.mesh.indices.empty()) continue;
                const int materialIndex = resolveMaterialIndex(state, aiMesh.mMaterialIndex);
                if (!appendConvertedMeshToGroup(state, converted, label, materialIndex, groups))
                    return false;
            }
        }
    }

    for (MaterialGroup& group : groups) {
        group.mesh = makeGeneratedMissingNormals(group.mesh, group.needNormal);
    }

    if (groups.size() == 1) {
        Piece* piece = state.model.findPiece(pieceId);
        if (!piece) {
            state.fatalError = "Internal error: imported piece disappeared while assigning mesh.";
            return false;
        }
        piece->mesh = std::move(groups.front().mesh);
        piece->material = groups.front().material;
    } else if (groups.size() > 1) {
        const Piece* currentPiece = state.model.findPiece(pieceId);
        const std::string pieceName = currentPiece ? currentPiece->name : nodeLabel;
        for (MaterialGroup& group : groups) {
            std::string materialName = "default";
            if (group.material >= 0 &&
                group.material < static_cast<int>(state.model.materials.size())) {
                materialName = state.model.materials[group.material].name;
            }
            const std::string childBase =
                normalizePieceName(pieceName + "_" + normalizePieceName(materialName));
            makeChildPiece(state.model, pieceId, childBase, Transform{}, std::move(group.mesh),
                           group.material, false);
        }
    }

    for (unsigned int c = 0; c < node.mNumChildren; ++c) {
        if (node.mChildren == nullptr) break;
        const aiNode* child = node.mChildren[c];
        if (!child) continue;
        const std::string childRawName =
            (child->mName.C_Str() && child->mName.C_Str()[0] != '\0')
                ? std::string(child->mName.C_Str())
                : std::string("piece");
        const Mat4 childMatrix = toGlmMatrix(child->mTransformation);
        if (hasNegativeDeterminant(childMatrix) && !state.warnedNegativeDet) {
            state.warnedNegativeDet = true;
            state.diagnostics.push_back(Diagnostic::warning(
                "Mirrored/negative-scale transform (negative determinant) detected in imported node "
                "hierarchy; transforms were preserved and winding will be corrected when geometry "
                "is baked (e.g. on export)."));
        }
        bool clean = false;
        Transform childTransform;
        safeDecompose(childMatrix, childTransform, clean);
        if (!clean) {
            state.warnOnce(state.warnedDecomposition,
                           "One or more imported node transforms could not be decomposed cleanly; "
                           "the closest translation/rotation/scale was used.");
        }
        const PieceId childId = makeChildPiece(state.model, pieceId, childRawName, childTransform,
                                               Mesh{}, -1, false);
        if (!processAssimpNode(state, *child, childId, depth + 1, visited)) return false;
    }
    return true;
}

bool buildStlGeometryIntoRoot(AssimpBuildState& state, PieceId rootPieceId) {
    std::vector<MaterialGroup> groups;
    if (state.scene.mMeshes != nullptr) {
        for (unsigned int meshIndex = 0; meshIndex < state.scene.mNumMeshes; ++meshIndex) {
            const aiMesh* aiMesh = state.scene.mMeshes[meshIndex];
            if (!aiMesh) continue;
            const std::string label = "stl#" + std::to_string(meshIndex);
            ConvertedMesh converted;
            if (!convertAiMesh(state, *aiMesh, label, converted)) return false;
            if (converted.mesh.indices.empty()) continue;
            const int materialIndex = resolveMaterialIndex(state, aiMesh->mMaterialIndex);
            if (!appendConvertedMeshToGroup(state, converted, label, materialIndex, groups))
                return false;
        }
    }
    if (groups.size() == 1) {
        groups.front().mesh =
            makeGeneratedMissingNormals(groups.front().mesh, groups.front().needNormal);
        Piece* root = state.model.findPiece(rootPieceId);
        if (!root) {
            state.fatalError = "Internal error: STL root piece is missing.";
            return false;
        }
        root->mesh = std::move(groups.front().mesh);
        root->material = groups.front().material;
    } else if (groups.size() > 1) {
        // STL has no material groups in practice, but keep the root minimal and merge
        // everything into the root piece if an importer reports multiple material indices.
        Mesh merged;
        std::vector<uint8_t> mergedNeed;
        for (MaterialGroup& group : groups) {
            const uint64_t base = merged.vertices.size();
            if (base + group.mesh.vertices.size() > std::numeric_limits<uint32_t>::max()) {
                state.fatalError = "STL geometry exceeds 32-bit vertex index range.";
                return false;
            }
            for (const Vertex& v : group.mesh.vertices) merged.vertices.push_back(v);
            mergedNeed.insert(mergedNeed.end(), group.needNormal.begin(), group.needNormal.end());
            for (uint32_t index : group.mesh.indices) {
                merged.indices.push_back(static_cast<uint32_t>(base + index));
            }
        }
        merged = makeGeneratedMissingNormals(merged, mergedNeed);
        Piece* root = state.model.findPiece(rootPieceId);
        if (!root) {
            state.fatalError = "Internal error: STL root piece is missing.";
            return false;
        }
        root->mesh = std::move(merged);
        root->material = ensureStlDefaultMaterial(state);
    }
    return true;
}

bool applyImportCentering(Model& model, const ImportOptions& options, const std::string& format,
                          std::string& error) {
    const ImportCentering centering = effectiveImportCentering(options, format);
    if (centering == ImportCentering::KeepOriginalCoordinates) return true;
    const BoundingBox bounds = modelBounds(model, true);
    if (!bounds.valid) return true;
    bool ok = false;
    switch (centering) {
    case ImportCentering::CenterToOrigin:
        ok = centerModelToOrigin(model);
        break;
    case ImportCentering::BottomCenterToOrigin:
        ok = placeModelOnGround(model);
        break;
    case ImportCentering::KeepOriginalCoordinates:
        return true;
    }
    if (!ok) {
        error = centering == ImportCentering::CenterToOrigin
                    ? "Failed to center imported model at the origin."
                    : "Failed to place imported model on the ground.";
        return false;
    }
    model.s3o.autoFit = true;
    return true;
}

std::optional<Model> buildModelFromScene(const aiScene& scene, const std::string& format,
                                         const std::string& modelName,
                                         const std::string& sourcePath, bool fromBytes,
                                         const ImportOptions& options,
                                         std::vector<Diagnostic>& diagnostics, std::string& error) {
    if (!scene.mRootNode) {
        error = "Assimp returned a scene without a root node.";
        return std::nullopt;
    }
    Mat4 conversion(1.0f);
    if (!buildConversionMatrix(options, conversion, error)) return std::nullopt;

    Model model = Model::makeDefault(modelName);
    model.name = modelName;
    model.sourceFormat = format;
    model.materials.clear();
    model.s3o.autoFit = true;
    model.texture1.clear();
    model.texture2.clear();

    const fs::path fileDir = sourceParentDirectory(sourcePath);
    std::vector<fs::path> materialLibDirs = findObjMaterialLibDirs(sourcePath);

    AssimpBuildState state(model, scene, options, diagnostics, format, modelName, sourcePath,
                           fromBytes, fileDir, std::move(materialLibDirs));

    const aiNode& rootNode = *scene.mRootNode;
    const Mat4 rootMatrix = conversion * toGlmMatrix(rootNode.mTransformation);
    if (hasNegativeDeterminant(rootMatrix) && !state.warnedNegativeDet) {
        state.warnedNegativeDet = true;
        diagnostics.push_back(Diagnostic::warning(
            "Mirrored/negative-scale transform (negative determinant) detected in imported root "
            "transform; transform was preserved and winding will be corrected when geometry is "
            "baked (e.g. on export)."));
    }
    bool cleanRoot = false;
    Transform rootTransform;
    safeDecompose(rootMatrix, rootTransform, cleanRoot);
    if (!cleanRoot) {
        state.warnOnce(state.warnedDecomposition,
                       "The imported root transform could not be decomposed cleanly; the closest "
                       "translation/rotation/scale was used.");
    }

    Piece& root = model.root();
    if (state.isStl) {
        root.name = normalizePieceName(modelName);
    } else {
        const char* raw = rootNode.mName.C_Str();
        const std::string rawRootName = raw ? std::string(raw) : std::string();
        const bool syntheticAssimpName =
            rawRootName.empty() ||
            (fromBytes && rawRootName.find("__magic__") != std::string::npos);
        root.name = syntheticAssimpName ? normalizePieceName(modelName)
                                        : normalizePieceName(rawRootName);
    }
    if (root.name.empty()) root.name = "root";
    root.parent = kInvalidPiece;
    root.children.clear();
    root.transform = rootTransform;
    root.material = -1;
    root.mesh.clear();
    root.collision = CollisionVolume{};
    root.collision.type = CollisionType::Disabled;
    root.visible = true;
    root.locked = false;
    root.marker = false;

    if (state.isStl) {
        if (!buildStlGeometryIntoRoot(state, kRootPieceId)) {
            error = state.fatalError.empty() ? "Failed to convert imported STL geometry."
                                             : state.fatalError;
            return std::nullopt;
        }
    } else {
        std::unordered_set<const aiNode*> visited;
        if (!processAssimpNode(state, rootNode, kRootPieceId, 0, visited)) {
            error = state.fatalError.empty() ? "Failed to convert imported node hierarchy."
                                             : state.fatalError;
            return std::nullopt;
        }
    }
    if (fromBytes && (format == "obj" || format == "dae")) {
        diagnostics.push_back(Diagnostic::warning(
            "Imported ." + format +
            " data from memory: external material libraries and texture files cannot be resolved "
            "without a filesystem base path; only embedded/data-URI resources are available."));
    }
    if (state.droppedPoints > 0 || state.droppedLines > 0) {
        diagnostics.push_back(Diagnostic::warning(
            "Dropped non-renderable point/line primitives (" +
            std::to_string(state.droppedPoints) + " point face(s), " +
            std::to_string(state.droppedLines) + " line face(s)) because the editor only supports "
            "triangle meshes."));
    }
    if (state.invalidIndexFaces > 0) {
        diagnostics.push_back(Diagnostic::warning(
            "Skipped " + std::to_string(state.invalidIndexFaces) +
            " face(s) with invalid/out-of-range vertex indices in imported mesh data."));
    }
    if (state.nonFiniteVertices > 0) {
        diagnostics.push_back(Diagnostic::warning(
            "Replaced non-finite vertex attribute value(s) with defaults during import."));
    }
    if (state.isStl) {
        diagnostics.push_back(Diagnostic::warning(
            "STL format has no material information; using the default material."));
        diagnostics.push_back(Diagnostic::warning(
            "STL stores independent triangles; all triangles were merged into a single root piece "
            "mesh."));
    }

    state.textureStore.finish();

    if (options.mergePieces) {
        if (!flattenModelByMaterial(model, diagnostics)) {
            error = "Failed to flatten imported hierarchy.";
            return std::nullopt;
        }
    }
    if (options.recomputeNormals) recomputeNormals(model);
    if (options.weldVertices) weldModelVertices(model, diagnostics);
    finalizeImportedMaterials(model, diagnostics);
    if (!applyImportCentering(model, options, format, error)) return std::nullopt;
    return model;
}

Result<Model> postProcessS3OImport(Model model, std::vector<Diagnostic> diagnostics,
                                   const std::string& modelName, const ImportOptions& options,
                                   const std::string& sourcePath, bool fromBytes) {
    model.name = modelName;
    model.sourceFormat = "s3o";
    if (model.exportSettings.unitName.empty() || model.exportSettings.unitName != modelName) {
        model.exportSettings.unitName = modelName;
    }
    const std::string headerTexture1 = model.texture1;
    const std::string headerTexture2 = model.texture2;

    for (Piece& piece : model.pieces) {
        piece.collision = CollisionVolume{};
        piece.collision.type = CollisionType::Disabled;
    }

    Mat4 conversion(1.0f);
    std::string conversionError;
    if (!buildConversionMatrix(options, conversion, conversionError)) {
        return Result<Model>::failure(conversionError, std::move(diagnostics));
    }
    if (!isIdentityMatrix(conversion)) {
        const Mat4 oldRoot = transformMatrix(model.root().transform);
        const Mat4 newRoot = conversion * oldRoot;
        if (hasNegativeDeterminant(newRoot)) {
            diagnostics.push_back(Diagnostic::warning(
                "Mirrored/negative-scale transform (negative determinant) applied by import "
                "options; root transform was kept and winding will be corrected when geometry is "
                "baked (e.g. on export)."));
        }
        bool clean = false;
        Transform rootTransform;
        safeDecompose(newRoot, rootTransform, clean);
        if (!clean) {
            diagnostics.push_back(Diagnostic::warning(
                "The converted S3O root transform could not be decomposed cleanly; the closest "
                "translation/rotation/scale was used."));
        }
        model.root().transform = rootTransform;
        model.s3o.autoFit = true;
    }

    if (model.materials.empty()) {
        Material material;
        material.name = "default";
        model.materials.push_back(std::move(material));
    }
    if (model.materials[0].colorTexture.empty() && !headerTexture1.empty()) {
        model.materials[0].colorTexture = headerTexture1;
    }
    if (model.materials[0].otherTexture.empty() && !headerTexture2.empty()) {
        model.materials[0].otherTexture = headerTexture2;
    }

    TextureStore store(model, diagnostics, options.loadTextures, fromBytes, "s3o", sourcePath);
    const auto processTexture = [&](const std::string& reference) {
        if (reference.empty()) return;
        store.sawTextureReference = true;
        std::string logical = normalizeTexturePath(reference);
        if (logical.empty()) logical = "texture";
        if (!options.loadTextures) return;
        if (fromBytes || sourcePath.empty()) {
            store.warnOnce("s3omemory:" + reference,
                           "S3O texture reference '" + reference +
                               "' cannot be resolved when importing from memory; reference '" +
                               logical + "' was kept but not embedded.");
            return;
        }
        const fs::path fileDir = sourceParentDirectory(sourcePath);
        const std::vector<fs::path> candidates =
            buildTextureCandidates(reference, fileDir, {}, true);
        store.loadExternalTexture(reference, logical, candidates);
    };
    processTexture(headerTexture1);
    processTexture(headerTexture2);
    store.finish();

    const bool autoFitAfterConversion = model.s3o.autoFit;
    if (options.mergePieces) {
        if (!flattenModelByMaterial(model, diagnostics)) {
            return Result<Model>::failure("Failed to flatten imported S3O hierarchy.",
                                          std::move(diagnostics));
        }
    }
    if (options.recomputeNormals) recomputeNormals(model);
    if (options.weldVertices) weldModelVertices(model, diagnostics);
    finalizeImportedMaterials(model, diagnostics);
    // S3O header metadata and texture references are authoritative metadata.
    model.texture1 = headerTexture1;
    model.texture2 = headerTexture2;
    model.s3o.autoFit = autoFitAfterConversion;
    model.name = modelName;
    model.sourceFormat = "s3o";
    std::string centeringError;
    if (!applyImportCentering(model, options, "s3o", centeringError)) {
        return Result<Model>::failure(centeringError, std::move(diagnostics));
    }
    return Result<Model>::success(std::move(model), std::move(diagnostics));
}

} // namespace

std::vector<std::string> supportedImportExtensions() {
    std::vector<std::string> extensions;
    extensions.reserve(kSupportedExtensions.size());
    for (const char* extension : kSupportedExtensions) extensions.emplace_back(extension);
    return extensions;
}

bool isImportExtensionSupported(const std::string& extensionOrPath) {
    const std::string trimmed = trimAscii(extensionOrPath);
    if (trimmed.empty()) return false;
    const std::string ext = pathExtensionLower(trimmed);
    if (!ext.empty() && isSupportedExtension(ext)) return true;
    if (trimmed.find('/') == std::string::npos && trimmed.find('\\') == std::string::npos) {
        const std::string bare = toLowerAscii(trimmed);
        if (!bare.empty() && bare[0] == '.') return isSupportedExtension(bare);
        return isSupportedExtension("." + bare);
    }
    return false;
}

float unitScaleFactor(ImportOptions::LengthUnit unit) {
    switch (unit) {
    case ImportOptions::LengthUnit::ModelUnits: return 1.0f;
    case ImportOptions::LengthUnit::Meters: return 1.0f;
    case ImportOptions::LengthUnit::Centimeters: return 0.01f;
    case ImportOptions::LengthUnit::Millimeters: return 0.001f;
    case ImportOptions::LengthUnit::Inches: return 0.0254f;
    case ImportOptions::LengthUnit::Feet: return 0.3048f;
    }
    return 1.0f;
}

ImportCentering effectiveImportCentering(const ImportOptions& options, const std::string& format) {
    if (options.centering.has_value()) return *options.centering;
    std::string normalized = toLowerAscii(trimAscii(format));
    if (!normalized.empty() && normalized.front() == '.') normalized.erase(0, 1);
    if (normalized == "s3o") return ImportCentering::KeepOriginalCoordinates;
    return ImportCentering::CenterToOrigin;
}

void finalizeImportedMaterials(Model& model, std::vector<Diagnostic>& diagnostics) {
    if (model.materials.empty()) {
        Material defaultMaterial;
        defaultMaterial.name = "default";
        model.materials.push_back(std::move(defaultMaterial));
    }
    for (size_t i = 0; i < model.materials.size(); ++i) {
        if (model.materials[i].name.empty()) {
            const std::string base =
                (i == 0) ? std::string("default") : ("material_" + std::to_string(i));
            std::unordered_set<std::string> taken;
            for (size_t j = 0; j < model.materials.size(); ++j) {
                if (j == i) continue;
                taken.insert(toLowerAscii(model.materials[j].name));
            }
            std::string candidate = base;
            for (uint64_t suffix = 2; taken.count(toLowerAscii(candidate)) != 0; ++suffix) {
                candidate = base + "_" + std::to_string(suffix);
            }
            model.materials[i].name = std::move(candidate);
        }
    }
    for (Piece& piece : model.pieces) {
        if (piece.material < 0 || piece.material >= static_cast<int>(model.materials.size())) {
            piece.material = 0;
        }
    }

    std::unordered_set<int> usedMaterials;
    for (const Piece& piece : model.pieces) {
        if (piece.material >= 0 && piece.material < static_cast<int>(model.materials.size())) {
            usedMaterials.insert(piece.material);
        }
    }
    std::unordered_set<std::string> seenTextures;
    size_t distinctTextureCount = 0;
    const auto countTexture = [&](const std::string& name) {
        if (name.empty()) return;
        if (seenTextures.insert(toLowerAscii(name)).second) ++distinctTextureCount;
    };
    for (const Material& material : model.materials) {
        countTexture(material.colorTexture);
        countTexture(material.otherTexture);
    }

    if (model.materials.size() > 1 || usedMaterials.size() > 1 || distinctTextureCount > 2) {
        diagnostics.push_back(Diagnostic::warning(
            "Imported model uses " + std::to_string(usedMaterials.size()) + " material(s) and " +
            std::to_string(distinctTextureCount) +
            " distinct texture(s), but S3O supports one material with up to two textures. Use "
            "texture atlas export to consolidate materials; all materials and textures were "
            "preserved."));
    }

    const std::string primary = [&]() {
        for (const Material& material : model.materials) {
            if (!material.colorTexture.empty()) return material.colorTexture;
        }
        for (const Material& material : model.materials) {
            if (!material.otherTexture.empty()) return material.otherTexture;
        }
        return std::string();
    }();
    std::string second;
    for (const Material& material : model.materials) {
        if (!material.otherTexture.empty() && !equalsIgnoreCase(material.otherTexture, primary)) {
            second = material.otherTexture;
            break;
        }
    }
    if (second.empty()) {
        for (const Material& material : model.materials) {
            if (!material.colorTexture.empty() &&
                !equalsIgnoreCase(material.colorTexture, primary)) {
                second = material.colorTexture;
                break;
            }
        }
    }
    if (second.empty()) {
        for (const Material& material : model.materials) {
            if (!material.otherTexture.empty() && !equalsIgnoreCase(material.otherTexture, primary)) {
                second = material.otherTexture;
                break;
            }
        }
    }
    model.texture1 = primary;
    model.texture2 = second;
    model.s3o.autoFit = true;
}

Result<Model> importModelFile(const std::string& path, const ImportOptions& options) {
    try {
        const std::string ext = pathExtensionLower(path);
        if (ext.empty() || !isSupportedExtension(ext)) {
            return Result<Model>::failure("Unsupported model format '" + ext + "' for file '" +
                                          path + "'. Supported formats: " +
                                          supportedFormatsList());
        }
        const std::string modelName = fileStemName(path);
        if (ext == ".s3o") {
            Result<s3o::S3OImportResult> imported = s3o::importFile(path);
            if (!imported.ok()) {
                const std::string detail =
                    firstDiagnosticMessage(imported.diagnostics, "S3O parser failed");
                return Result<Model>::failure("Failed to import S3O file '" + path + "': " + detail,
                                              std::move(imported.diagnostics));
            }
            return postProcessS3OImport(std::move(imported->model),
                                        std::move(imported->diagnostics), modelName, options, path,
                                        false);
        }

        const unsigned int flags = options.triangulate ? aiProcess_Triangulate : 0u;
        Assimp::Importer importer;
        const aiScene* scene = nullptr;
        std::string assimpError;
        try {
            scene = importer.ReadFile(path.c_str(), flags);
            if (!scene) {
                const char* err = importer.GetErrorString();
                assimpError = (err && err[0] != '\0') ? std::string(err)
                                                      : std::string("Assimp returned no scene");
            }
        } catch (const std::exception& e) {
            return Result<Model>::failure("Exception while importing '" + path +
                                          "' with Assimp: " + e.what());
        }
        if (!scene) {
            return Result<Model>::failure("Failed to import '" + path + "' with Assimp: " +
                                          assimpError);
        }
        std::vector<Diagnostic> diagnostics;
        std::string error;
        std::optional<Model> built =
            buildModelFromScene(*scene, ext.substr(1), modelName, path, false, options, diagnostics,
                                error);
        if (!built) {
            return Result<Model>::failure("Failed to import '" + path + "': " + error,
                                          std::move(diagnostics));
        }
        return Result<Model>::success(std::move(*built), std::move(diagnostics));
    } catch (const std::exception& e) {
        return Result<Model>::failure("Exception while importing '" + path + "': " + e.what());
    } catch (...) {
        return Result<Model>::failure("Unknown exception while importing '" + path + "'.");
    }
}

Result<Model> importModelBytes(const std::vector<uint8_t>& bytes, const std::string& formatHint,
                               const ImportOptions& options, const std::string& modelName) {
    try {
        if (bytes.empty()) {
            return Result<Model>::failure("Cannot import empty model data.");
        }
        const std::string ext = hintToExtension(formatHint);
        if (ext.empty() || !isSupportedExtension(ext)) {
            return Result<Model>::failure("Unsupported model format hint '" + formatHint +
                                          "'. Supported formats: " + supportedFormatsList());
        }
        const std::string effectiveName = modelName.empty() ? std::string("unit") : modelName;
        if (ext == ".s3o") {
            Result<s3o::S3OImportResult> imported = s3o::importModel(bytes, effectiveName);
            if (!imported.ok()) {
                const std::string detail =
                    firstDiagnosticMessage(imported.diagnostics, "S3O parser failed");
                return Result<Model>::failure("Failed to import S3O data from memory: " + detail,
                                              std::move(imported.diagnostics));
            }
            return postProcessS3OImport(std::move(imported->model),
                                        std::move(imported->diagnostics), effectiveName, options,
                                        std::string(), true);
        }

        const unsigned int flags = options.triangulate ? aiProcess_Triangulate : 0u;
        Assimp::Importer importer;
        const aiScene* scene = nullptr;
        std::string assimpError;
        const std::string hintWithoutDot = ext.substr(1);
        try {
            scene = importer.ReadFileFromMemory(bytes.data(), bytes.size(), flags,
                                                hintWithoutDot.c_str());
            if (!scene) {
                const char* err = importer.GetErrorString();
                assimpError = (err && err[0] != '\0') ? std::string(err)
                                                      : std::string("Assimp returned no scene");
            }
        } catch (const std::exception& e) {
            return Result<Model>::failure("Exception while importing ." + hintWithoutDot +
                                          " data from memory with Assimp: " + e.what());
        }
        if (!scene) {
            return Result<Model>::failure("Failed to import ." + hintWithoutDot +
                                          " data from memory with Assimp: " + assimpError);
        }
        std::vector<Diagnostic> diagnostics;
        std::string error;
        std::optional<Model> built =
            buildModelFromScene(*scene, hintWithoutDot, effectiveName, std::string(), true, options,
                                diagnostics, error);
        if (!built) {
            return Result<Model>::failure("Failed to import ." + hintWithoutDot +
                                              " data from memory: " + error,
                                          std::move(diagnostics));
        }
        return Result<Model>::success(std::move(*built), std::move(diagnostics));
    } catch (const std::exception& e) {
        return Result<Model>::failure("Exception while importing model data from memory: " +
                                     std::string(e.what()));
    } catch (...) {
        return Result<Model>::failure("Unknown exception while importing model data from memory.");
    }
}

} // namespace rme
