#include "project/ProjectIO.h"

#include "core/Validation.h"
#include "project/ZipArchive.h"
#include "scripting/UnitModes.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace rme::project {

namespace {

using Json = nlohmann::json;
namespace fs = std::filesystem;

constexpr uint64_t kMaxProjectFileBytes = 1024ull * 1024 * 1024; // 1 GiB
constexpr size_t kMaxManifestBytes = 256ull * 1024 * 1024;      // 256 MiB
constexpr size_t kMaxPieces = 1'000'000;
constexpr uint64_t kMaxTotalVertices = 100'000'000;
constexpr uint64_t kMaxTotalIndices = 300'000'000;
constexpr size_t kMaxMaterials = 1'000'000;
constexpr size_t kMaxTextures = 1024;
constexpr size_t kMaxAnimations = 100'000;
constexpr uint64_t kMaxTracks = 1'000'000;
constexpr uint64_t kMaxKeyframes = 10'000'000;
constexpr uint64_t kMaxRecentFileBytes = 8ull * 1024 * 1024;
constexpr uint64_t kMaxMetaBytes = 1ull * 1024 * 1024;
constexpr size_t kMaxRecentEntries = 10'000;
constexpr size_t kMaxScriptFiles = 4096;
constexpr uint64_t kMaxScriptTotalBytes = 64ull * 1024 * 1024; // 64 MiB
constexpr size_t kMaxScriptBackups = 64;
constexpr uint64_t kMaxScriptBackupBytes = 32ull * 1024 * 1024; // 32 MiB

constexpr const char* kManifestEntryName = "manifest.json";
constexpr const char* kGeneratorName = "Recoil Model Editor";

/// Internal error used to abort serialization/deserialization with a clear
/// diagnostic. Never escapes the public API.
class FormatError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

[[noreturn]] void formatFail(const std::string& message) {
    throw FormatError(message);
}

template <typename T>
Result<T> failureWithDiagnostics(std::vector<Diagnostic> diags, std::string fallback) {
    if (diags.empty()) return Result<T>::failure(std::move(fallback));
    Result<T> r;
    r.diagnostics = std::move(diags);
    const bool hasError = std::any_of(r.diagnostics.begin(), r.diagnostics.end(),
                                      [](const Diagnostic& d) { return d.severity == Severity::Error; });
    if (!hasError) r.diagnostics.push_back(Diagnostic::error(std::move(fallback)));
    return r;
}

Status statusFailureWithDiagnostics(std::vector<Diagnostic> diags, std::string fallback) {
    if (diags.empty()) return Status::failure(std::move(fallback));
    Status s;
    s.diagnostics = std::move(diags);
    const bool hasError = std::any_of(s.diagnostics.begin(), s.diagnostics.end(),
                                      [](const Diagnostic& d) { return d.severity == Severity::Error; });
    if (!hasError) s.diagnostics.push_back(Diagnostic::error(std::move(fallback)));
    return s;
}

// ---------------------------------------------------------------------------
// File helpers
// ---------------------------------------------------------------------------

Result<std::vector<uint8_t>> readFileBytes(const std::string& path, uint64_t maxBytes, const char* what) {
    using Out = Result<std::vector<uint8_t>>;
    try {
        if (path.empty()) return Out::failure(std::string(what) + " file path is empty");
        const fs::path p(path);
        std::error_code ec;
        const fs::file_status st = fs::status(p, ec);
        if (!fs::exists(st)) {
            return Out::failure(std::string("cannot open ") + what + " file '" + path + "': file does not exist");
        }
        if (ec) {
            return Out::failure(std::string("cannot access ") + what + " file '" + path + "': " + ec.message());
        }
        if (!fs::is_regular_file(st)) {
            return Out::failure(std::string("cannot open ") + what + " file '" + path + "': not a regular file");
        }
        const uintmax_t fileSize = fs::file_size(p, ec);
        if (ec) {
            return Out::failure(std::string("cannot determine size of ") + what + " file '" + path + "': " +
                                ec.message());
        }
        if (static_cast<uint64_t>(fileSize) > maxBytes) {
            return Out::failure(std::string(what) + " file '" + path + "' is too large (" +
                                std::to_string(fileSize) + " bytes; limit " + std::to_string(maxBytes) + ")");
        }
        std::ifstream in(p, std::ios::binary);
        if (!in) {
            return Out::failure(std::string("cannot open ") + what + " file '" + path + "' for reading");
        }
        std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
        if (fileSize > 0) {
            in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(fileSize));
            if (in.gcount() != static_cast<std::streamsize>(fileSize)) {
                return Out::failure(std::string("failed to read complete ") + what + " file '" + path + "'");
            }
        }
        return Out::success(std::move(bytes));
    } catch (const std::bad_alloc&) {
        return Out::failure(std::string("out of memory while reading ") + what + " file '" + path + "'");
    } catch (const std::exception& e) {
        return Out::failure(std::string("failed to read ") + what + " file '" + path + "': " + e.what());
    }
}

/// Writes bytes to path atomically: creates parent directories, writes a
/// sibling temporary file, flushes it and renames it over the destination
/// (replacing an existing file). On failure the temporary file is removed.
Status writeFileAtomic(const std::string& path, const uint8_t* data, size_t size) {
    std::string tmpPath;
    auto cleanupTmp = [&tmpPath]() {
        if (tmpPath.empty()) return;
        std::error_code ec;
        fs::remove(fs::path(tmpPath), ec);
    };
    try {
        if (path.empty()) return Status::failure("cannot write file: path is empty");
        const fs::path dst(path);
        if (dst.filename().empty()) {
            return Status::failure("cannot write file: invalid path '" + path + "'");
        }
        const fs::path parent = dst.parent_path();
        if (!parent.empty()) {
            std::error_code ec;
            fs::create_directories(parent, ec);
            if (ec) {
                std::error_code ec2;
                if (!fs::is_directory(parent, ec2)) {
                    return Status::failure("cannot create directory '" + parent.string() + "': " + ec.message());
                }
            }
        }
        tmpPath = path + ".tmp";
        {
            std::ofstream out(fs::path(tmpPath), std::ios::binary | std::ios::trunc);
            if (!out) {
                return Status::failure("cannot open temporary file '" + tmpPath + "' for writing");
            }
            if (size > 0) {
                if (data == nullptr) {
                    cleanupTmp();
                    return Status::failure("cannot write '" + path + "': null data pointer");
                }
                out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
            }
            out.flush();
            if (!out) {
                cleanupTmp();
                return Status::failure("failed to write data to temporary file '" + tmpPath + "'");
            }
            out.close();
            if (!out) {
                cleanupTmp();
                return Status::failure("failed to finalize temporary file '" + tmpPath + "'");
            }
        }
#ifdef _WIN32
        const std::wstring wtmp = fs::path(tmpPath).wstring();
        const std::wstring wdst = dst.wstring();
        if (!MoveFileExW(wtmp.c_str(), wdst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const unsigned long err = GetLastError();
            cleanupTmp();
            return Status::failure("failed to replace file '" + path + "' (Windows error " +
                                   std::to_string(err) + ")");
        }
        tmpPath.clear();
#else
        std::error_code renameEc;
        fs::rename(fs::path(tmpPath), dst, renameEc);
        if (renameEc) {
            cleanupTmp();
            return Status::failure("failed to replace file '" + path + "': " + renameEc.message());
        }
        tmpPath.clear();
#endif
        return Status::successStatus();
    } catch (const std::exception& e) {
        cleanupTmp();
        return Status::failure("failed to write file '" + path + "': " + e.what());
    } catch (...) {
        cleanupTmp();
        return Status::failure("failed to write file '" + path + "'");
    }
}

Status writeFileAtomic(const std::string& path, const std::vector<uint8_t>& bytes) {
    return writeFileAtomic(path, bytes.data(), bytes.size());
}

// ---------------------------------------------------------------------------
// Timestamp / path helpers
// ---------------------------------------------------------------------------

std::string utcTimestampNow() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t t = system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    if (gmtime_s(&tm, &t) != 0) return {};
#else
    if (gmtime_r(&t, &tm) == nullptr) return {};
#endif
    char buf[32] = {};
    if (std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm) == 0) return {};
    return std::string(buf);
}

std::string joinPath(const std::string& directory, const char* child) {
    return (fs::path(directory) / fs::path(child)).string();
}

std::string makeTextureAssetName(const std::string& logicalName, size_t index) {
    std::string base = logicalName;
    const size_t slash = base.find_last_of("/\\");
    if (slash != std::string::npos) base.erase(0, slash + 1);
    std::string sanitized;
    sanitized.reserve(std::min<size_t>(base.size(), 64));
    for (const char ch : base) {
        if (sanitized.size() >= 64) break;
        const unsigned char c = static_cast<unsigned char>(ch);
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (alnum || c == '.' || c == '-' || c == '_') {
            sanitized.push_back(static_cast<char>(c));
        } else {
            sanitized.push_back('_');
        }
    }
    size_t firstNonDot = 0;
    while (firstNonDot < sanitized.size() && sanitized[firstNonDot] == '.') ++firstNonDot;
    sanitized.erase(0, firstNonDot);
    if (sanitized.empty()) sanitized = "texture";
    return "assets/textures/" + std::to_string(index) + "_" + sanitized;
}

// ---------------------------------------------------------------------------
// Serialization (Model -> JSON)
// ---------------------------------------------------------------------------

Json jsonFloat(float v, const std::string& what) {
    if (!std::isfinite(v)) formatFail(what + " is not finite (NaN/Inf)");
    return Json(static_cast<double>(v));
}

Json jsonDouble(double v, const std::string& what) {
    if (!std::isfinite(v)) formatFail(what + " is not finite (NaN/Inf)");
    return Json(v);
}

Json jsonVec2(const Vec2& v, const std::string& what) {
    Json arr = Json::array();
    arr.push_back(jsonFloat(v.x, what + ".x"));
    arr.push_back(jsonFloat(v.y, what + ".y"));
    return arr;
}

Json jsonVec3(const Vec3& v, const std::string& what) {
    Json arr = Json::array();
    arr.push_back(jsonFloat(v.x, what + ".x"));
    arr.push_back(jsonFloat(v.y, what + ".y"));
    arr.push_back(jsonFloat(v.z, what + ".z"));
    return arr;
}

Json jsonQuat(const Quat& q, const std::string& what) {
    Json obj = Json::object();
    obj["w"] = jsonFloat(q.w, what + ".w");
    obj["x"] = jsonFloat(q.x, what + ".x");
    obj["y"] = jsonFloat(q.y, what + ".y");
    obj["z"] = jsonFloat(q.z, what + ".z");
    return obj;
}

Json collisionToJson(const CollisionVolume& c, const std::string& ctx) {
    Json obj = Json::object();
    obj["type"] = static_cast<int>(c.type);
    obj["axis"] = static_cast<int>(c.axis);
    obj["scales"] = jsonVec3(c.scales, ctx + ".scales");
    obj["offsets"] = jsonVec3(c.offsets, ctx + ".offsets");
    return obj;
}

Json boundsToJson(const BoundingBox& b, const std::string& ctx) {
    Json obj = Json::object();
    obj["valid"] = b.valid;
    obj["min"] = jsonVec3(b.min, ctx + ".min");
    obj["max"] = jsonVec3(b.max, ctx + ".max");
    return obj;
}

const char* textureExportFormatKey(TextureExportFormat format) {
    switch (format) {
        case TextureExportFormat::Tga: return "tga";
        case TextureExportFormat::Png: return "png";
        case TextureExportFormat::Original: return "original";
    }
    return "tga";
}

TextureExportFormat parseTextureExportFormatKey(const std::string& key, TextureExportFormat fallback) {
    if (key == "tga") return TextureExportFormat::Tga;
    if (key == "png") return TextureExportFormat::Png;
    if (key == "original") return TextureExportFormat::Original;
    return fallback;
}

int tgaColorDepthToInt(TgaColorDepth depth) {
    switch (depth) {
        case TgaColorDepth::Auto: return 0;
        case TgaColorDepth::Rgb24: return 24;
        case TgaColorDepth::Rgba32: return 32;
    }
    return 0;
}

TgaColorDepth tgaColorDepthFromInt(int value) {
    switch (value) {
        case 24: return TgaColorDepth::Rgb24;
        case 32: return TgaColorDepth::Rgba32;
        default: return TgaColorDepth::Auto;
    }
}

Json exportSettingsToJson(const ExportSettings& s) {
    Json obj = Json::object();
    obj["fullPackage"] = s.fullPackage;
    obj["outputDirectory"] = s.outputDirectory;
    obj["unitName"] = s.unitName;
    obj["side"] = s.side;
    obj["objectName"] = s.objectName;
    obj["scriptName"] = s.scriptName;
    obj["modelRelativePath"] = s.modelRelativePath;
    obj["textureDir"] = s.textureDir;
    obj["unitDefRelativePath"] = s.unitDefRelativePath;
    obj["scriptRelativePath"] = s.scriptRelativePath;
    obj["collisionLuaRelativePath"] = s.collisionLuaRelativePath;
    obj["exportCollisionLua"] = s.exportCollisionLua;
    obj["exportAnimationLua"] = s.exportAnimationLua;
    obj["exportTextures"] = s.exportTextures;
    obj["useExistingScripts"] = s.useExistingScripts;
    obj["textureFormat"] = textureExportFormatKey(s.textureFormat);
    obj["textureColorDepth"] = tgaColorDepthToInt(s.textureColorDepth);
    obj["texturePreserveAlpha"] = s.texturePreserveAlpha;
    obj["textureRleCompression"] = s.textureRleCompression;
    obj["textureConvertOnExport"] = s.textureConvertOnExport;
    return obj;
}

bool unitConfigEquals(const UnitConfig& a, const UnitConfig& b) {
    return a.internalName == b.internalName && a.displayName == b.displayName &&
           a.description == b.description && a.modelName == b.modelName &&
           a.scriptName == b.scriptName && a.icon == b.icon && a.category == b.category &&
           a.health == b.health && a.metalCost == b.metalCost && a.energyCost == b.energyCost &&
           a.buildTime == b.buildTime && a.footprintX == b.footprintX &&
           a.footprintZ == b.footprintZ && a.sightDistance == b.sightDistance &&
           a.canMove == b.canMove && a.movementClass == b.movementClass && a.speed == b.speed &&
           a.rSpeed == b.rSpeed && a.maxAcc == b.maxAcc && a.maxDec == b.maxDec &&
           a.turnRate == b.turnRate && a.turnInPlace == b.turnInPlace &&
           a.canAttack == b.canAttack && a.canGuard == b.canGuard && a.canPatrol == b.canPatrol &&
           a.builder == b.builder && a.reclaimable == b.reclaimable && a.repairable == b.repairable &&
           a.mode == b.mode;
}

bool generatorSettingsEqual(const GeneratorSettings& a, const GeneratorSettings& b) {
    return a.targetGameDirectory == b.targetGameDirectory &&
           a.targetRecoilVersion == b.targetRecoilVersion && a.exportModel == b.exportModel &&
           a.exportTextures == b.exportTextures && a.exportScripts == b.exportScripts &&
           a.createDirectories == b.createDirectories &&
           a.backupOverwritten == b.backupOverwritten &&
           a.updateOnlyAutoBlocks == b.updateOnlyAutoBlocks;
}

bool scriptingIsDefault(const ScriptingState& s) {
    const ScriptingState def;
    return s.initialized == def.initialized && unitConfigEquals(s.unit, def.unit) &&
           s.pieceRoles.empty() && s.files.empty() && s.backups.empty() &&
           generatorSettingsEqual(s.generator, def.generator) && s.selectedFile.empty() &&
           s.selectedCategory.empty();
}

Json unitConfigToJson(const UnitConfig& u) {
    Json ju = Json::object();
    ju["mode"] = unitModeKey(u.mode);
    ju["internalName"] = u.internalName;
    ju["displayName"] = u.displayName;
    ju["description"] = u.description;
    ju["modelName"] = u.modelName;
    ju["scriptName"] = u.scriptName;
    ju["icon"] = u.icon;
    ju["category"] = u.category;
    ju["health"] = jsonFloat(u.health, "model.scripting.unit.health");
    ju["metalCost"] = jsonFloat(u.metalCost, "model.scripting.unit.metalCost");
    ju["energyCost"] = jsonFloat(u.energyCost, "model.scripting.unit.energyCost");
    ju["buildTime"] = jsonFloat(u.buildTime, "model.scripting.unit.buildTime");
    ju["footprintX"] = u.footprintX;
    ju["footprintZ"] = u.footprintZ;
    ju["sightDistance"] = jsonFloat(u.sightDistance, "model.scripting.unit.sightDistance");
    ju["canMove"] = u.canMove;
    ju["movementClass"] = u.movementClass;
    ju["speed"] = jsonFloat(u.speed, "model.scripting.unit.speed");
    ju["rSpeed"] = jsonFloat(u.rSpeed, "model.scripting.unit.rSpeed");
    ju["maxAcc"] = jsonFloat(u.maxAcc, "model.scripting.unit.maxAcc");
    ju["maxDec"] = jsonFloat(u.maxDec, "model.scripting.unit.maxDec");
    ju["turnRate"] = jsonFloat(u.turnRate, "model.scripting.unit.turnRate");
    ju["turnInPlace"] = u.turnInPlace;
    ju["canAttack"] = u.canAttack;
    ju["canGuard"] = u.canGuard;
    ju["canPatrol"] = u.canPatrol;
    ju["builder"] = u.builder;
    ju["reclaimable"] = u.reclaimable;
    ju["repairable"] = u.repairable;
    return ju;
}

Json scriptingToJson(const ScriptingState& s) {
    if (s.files.size() > kMaxScriptFiles) {
        formatFail("model.scripting.files has too many entries (" + std::to_string(s.files.size()) +
                   "; limit " + std::to_string(kMaxScriptFiles) + ")");
    }
    if (s.backups.size() > kMaxScriptBackups) {
        formatFail("model.scripting.backups has too many entries (" +
                   std::to_string(s.backups.size()) + "; limit " +
                   std::to_string(kMaxScriptBackups) + ")");
    }
    uint64_t totalFileBytes = 0;
    for (size_t i = 0; i < s.files.size(); ++i) {
        const ScriptFile& f = s.files[i];
        const std::string ctx = "model.scripting.files[" + std::to_string(i) + "]";
        std::string normalized;
        std::string pathError;
        if (!normalizeScriptPath(f.path, normalized, &pathError)) {
            formatFail(ctx + ".path '" + f.path + "' is invalid: " + pathError);
        }
        auto addBytes = [&](const std::string& text) {
            const uint64_t size = static_cast<uint64_t>(text.size());
            if (size > kMaxScriptTotalBytes - totalFileBytes) {
                formatFail("model.scripting.files exceed the 64 MiB total content limit");
            }
            totalFileBytes += size;
        };
        addBytes(f.path);
        addBytes(f.content);
        addBytes(f.lastGeneratedContent);
        addBytes(f.sourceFingerprint);
    }
    uint64_t totalBackupBytes = 0;
    for (const ScriptBackup& b : s.backups) {
        auto addBytes = [&](const std::string& text) {
            const uint64_t size = static_cast<uint64_t>(text.size());
            if (size > kMaxScriptBackupBytes - totalBackupBytes) {
                formatFail("model.scripting.backups exceed the 32 MiB total content limit");
            }
            totalBackupBytes += size;
        };
        addBytes(b.path);
        addBytes(b.content);
        addBytes(b.timestamp);
    }

    Json js = Json::object();
    js["initialized"] = s.initialized;
    js["unit"] = unitConfigToJson(s.unit);

    Json roles = Json::object();
    for (const auto& entry : s.pieceRoles) {
        roles[std::to_string(entry.first)] = pieceRoleKey(entry.second);
    }
    js["pieceRoles"] = std::move(roles);

    Json files = Json::array();
    for (const ScriptFile& f : s.files) {
        Json jf = Json::object();
        jf["path"] = f.path;
        jf["kind"] = scriptFileKindKey(f.kind);
        jf["content"] = f.content;
        jf["lastGeneratedContent"] = f.lastGeneratedContent;
        jf["sourceFingerprint"] = f.sourceFingerprint;
        jf["excludedFromGeneration"] = f.excludedFromGeneration;
        jf["autoGenerated"] = f.autoGenerated;
        jf["hasManualEdits"] = f.hasManualEdits;
        files.push_back(std::move(jf));
    }
    js["files"] = std::move(files);

    Json backups = Json::array();
    for (const ScriptBackup& b : s.backups) {
        Json jb = Json::object();
        jb["path"] = b.path;
        jb["content"] = b.content;
        jb["timestamp"] = b.timestamp;
        backups.push_back(std::move(jb));
    }
    js["backups"] = std::move(backups);

    Json generator = Json::object();
    generator["targetGameDirectory"] = s.generator.targetGameDirectory;
    generator["targetRecoilVersion"] = s.generator.targetRecoilVersion;
    generator["exportModel"] = s.generator.exportModel;
    generator["exportTextures"] = s.generator.exportTextures;
    generator["exportScripts"] = s.generator.exportScripts;
    generator["createDirectories"] = s.generator.createDirectories;
    generator["backupOverwritten"] = s.generator.backupOverwritten;
    generator["updateOnlyAutoBlocks"] = s.generator.updateOnlyAutoBlocks;
    js["generator"] = std::move(generator);

    js["selectedFile"] = s.selectedFile;
    js["selectedCategory"] = s.selectedCategory;
    return js;
}

Json modelToJson(const Model& model, const std::vector<std::string>& assetNames) {
    Json jm = Json::object();
    jm["name"] = model.name;
    jm["sourceFormat"] = model.sourceFormat;
    jm["nextPieceId"] = model.nextPieceId;

    Json pieces = Json::array();
    for (size_t pi = 0; pi < model.pieces.size(); ++pi) {
        const Piece& p = model.pieces[pi];
        const std::string pctx = "model.pieces[" + std::to_string(pi) + "]";
        Json jp = Json::object();
        jp["id"] = p.id;
        jp["name"] = p.name;
        jp["parent"] = p.parent;
        Json children = Json::array();
        for (const PieceId child : p.children) children.push_back(child);
        jp["children"] = std::move(children);

        Json jt = Json::object();
        jt["position"] = jsonVec3(p.transform.position, pctx + ".transform.position");
        jt["rotation"] = jsonQuat(p.transform.rotation, pctx + ".transform.rotation");
        jt["scale"] = jsonVec3(p.transform.scale, pctx + ".transform.scale");
        jp["transform"] = std::move(jt);

        jp["restOriginLocal"] = jsonVec3(p.restOriginLocal, pctx + ".restOriginLocal");

        Json mesh = Json::object();
        Json vertices = Json::array();
        for (size_t vi = 0; vi < p.mesh.vertices.size(); ++vi) {
            const Vertex& v = p.mesh.vertices[vi];
            const std::string vctx = pctx + ".mesh.vertices[" + std::to_string(vi) + "]";
            Json jv = Json::object();
            jv["position"] = jsonVec3(v.position, vctx + ".position");
            jv["normal"] = jsonVec3(v.normal, vctx + ".normal");
            jv["uv"] = jsonVec2(v.uv, vctx + ".uv");
            vertices.push_back(std::move(jv));
        }
        Json indices = Json::array();
        for (const uint32_t idx : p.mesh.indices) indices.push_back(idx);
        mesh["vertices"] = std::move(vertices);
        mesh["indices"] = std::move(indices);
        jp["mesh"] = std::move(mesh);

        jp["material"] = p.material;
        jp["collision"] = collisionToJson(p.collision, pctx + ".collision");
        jp["visible"] = p.visible;
        jp["locked"] = p.locked;
        jp["marker"] = p.marker;
        jp["editorColor"] = jsonVec3(p.editorColor, pctx + ".editorColor");
        jp["editorOpacity"] = jsonFloat(p.editorOpacity, pctx + ".editorOpacity");
        jp["editorWireframe"] = p.editorWireframe;
        jp["excludedFromExport"] = p.excludedFromExport;
        jp["primitiveType"] = p.primitiveType;
        jp["primitiveSegments"] = p.primitiveSegments;
        jp["primitivePolygons"] = p.primitivePolygons;
        pieces.push_back(std::move(jp));
    }
    jm["pieces"] = std::move(pieces);

    Json materials = Json::array();
    for (size_t i = 0; i < model.materials.size(); ++i) {
        const Material& m = model.materials[i];
        const std::string mctx = "model.materials[" + std::to_string(i) + "]";
        Json jmat = Json::object();
        jmat["name"] = m.name;
        jmat["colorTexture"] = m.colorTexture;
        jmat["otherTexture"] = m.otherTexture;
        jmat["diffuse"] = jsonVec3(m.diffuse, mctx + ".diffuse");
        jmat["specular"] = jsonVec3(m.specular, mctx + ".specular");
        jmat["shininess"] = jsonFloat(m.shininess, mctx + ".shininess");
        jmat["opacity"] = jsonFloat(m.opacity, mctx + ".opacity");
        materials.push_back(std::move(jmat));
    }
    jm["materials"] = std::move(materials);

    Json textures = Json::array();
    for (size_t i = 0; i < model.textures.size(); ++i) {
        const TextureAsset& t = model.textures[i];
        Json jt = Json::object();
        jt["name"] = t.name;
        jt["originalPath"] = t.originalPath;
        jt["format"] = t.format;
        jt["width"] = t.width;
        jt["height"] = t.height;
        jt["asset"] = assetNames[i];
        textures.push_back(std::move(jt));
    }
    jm["textures"] = std::move(textures);
    jm["texture1"] = model.texture1;
    jm["texture2"] = model.texture2;

    Json s3o = Json::object();
    s3o["radius"] = jsonFloat(model.s3o.radius, "model.s3o.radius");
    s3o["height"] = jsonFloat(model.s3o.height, "model.s3o.height");
    s3o["mid"] = jsonVec3(model.s3o.mid, "model.s3o.mid");
    s3o["autoFit"] = model.s3o.autoFit;
    s3o["manualBounds"] = model.s3o.manualBounds;
    s3o["boundsOverride"] = boundsToJson(model.s3o.boundsOverride, "model.s3o.boundsOverride");
    jm["s3o"] = std::move(s3o);

    jm["unitCollision"] = collisionToJson(model.unitCollision, "model.unitCollision");
    jm["selectionCollision"] = collisionToJson(model.selectionCollision, "model.selectionCollision");
    jm["usePieceCollisionVolumes"] = model.usePieceCollisionVolumes;
    jm["usePieceSelectionVolumes"] = model.usePieceSelectionVolumes;

    Json animations = Json::array();
    for (size_t ai = 0; ai < model.animations.size(); ++ai) {
        const Animation& a = model.animations[ai];
        const std::string actx = "model.animations[" + std::to_string(ai) + "]";
        Json ja = Json::object();
        ja["name"] = a.name;
        ja["duration"] = jsonDouble(a.duration, actx + ".duration");
        ja["loop"] = a.loop;
        Json tracks = Json::array();
        for (size_t ti = 0; ti < a.tracks.size(); ++ti) {
            const AnimationTrack& tr = a.tracks[ti];
            const std::string tctx = actx + ".tracks[" + std::to_string(ti) + "]";
            Json jtr = Json::object();
            jtr["piece"] = tr.piece;
            jtr["channel"] = static_cast<int>(tr.channel);
            Json keyframes = Json::array();
            for (size_t ki = 0; ki < tr.keyframes.size(); ++ki) {
                const Keyframe& k = tr.keyframes[ki];
                const std::string kctx = tctx + ".keyframes[" + std::to_string(ki) + "]";
                Json jk = Json::object();
                jk["time"] = jsonDouble(k.time, kctx + ".time");
                jk["value"] = jsonVec3(k.value, kctx + ".value");
                keyframes.push_back(std::move(jk));
            }
            jtr["keyframes"] = std::move(keyframes);
            tracks.push_back(std::move(jtr));
        }
        ja["tracks"] = std::move(tracks);
        animations.push_back(std::move(ja));
    }
    jm["animations"] = std::move(animations);
    jm["exportSettings"] = exportSettingsToJson(model.exportSettings);
    if (!scriptingIsDefault(model.scripting)) {
        jm["scripting"] = scriptingToJson(model.scripting);
    }
    return jm;
}

Result<std::vector<uint8_t>> serializeProjectImpl(const Model& model, const std::string* autosaveOriginalPath,
                                                  const std::string* autosaveTimestamp) {
    using Out = Result<std::vector<uint8_t>>;
    try {
        if (model.pieces.size() > kMaxPieces) {
            formatFail("model has too many pieces (" + std::to_string(model.pieces.size()) + "; limit " +
                       std::to_string(kMaxPieces) + ")");
        }
        if (model.materials.size() > kMaxMaterials) {
            formatFail("model has too many materials (" + std::to_string(model.materials.size()) + "; limit " +
                       std::to_string(kMaxMaterials) + ")");
        }
        if (model.textures.size() > kMaxTextures) {
            formatFail("model has too many textures (" + std::to_string(model.textures.size()) + "; limit " +
                       std::to_string(kMaxTextures) + ")");
        }
        if (model.textures.size() + 1 > kMaxZipEntries) {
            formatFail("too many textures to embed in a .rmodel archive (maximum " +
                       std::to_string(kMaxZipEntries - 1) + ")");
        }
        if (model.animations.size() > kMaxAnimations) {
            formatFail("model has too many animations (" + std::to_string(model.animations.size()) + "; limit " +
                       std::to_string(kMaxAnimations) + ")");
        }

        uint64_t totalVertices = 0;
        uint64_t totalIndices = 0;
        for (const Piece& p : model.pieces) {
            if (static_cast<uint64_t>(p.mesh.vertices.size()) > kMaxTotalVertices - totalVertices) {
                formatFail("model exceeds the maximum total vertex count (" + std::to_string(kMaxTotalVertices) +
                           ")");
            }
            totalVertices += static_cast<uint64_t>(p.mesh.vertices.size());
            if (static_cast<uint64_t>(p.mesh.indices.size()) > kMaxTotalIndices - totalIndices) {
                formatFail("model exceeds the maximum total index count (" + std::to_string(kMaxTotalIndices) +
                           ")");
            }
            totalIndices += static_cast<uint64_t>(p.mesh.indices.size());
        }
        uint64_t totalTracks = 0;
        uint64_t totalKeyframes = 0;
        for (const Animation& a : model.animations) {
            if (static_cast<uint64_t>(a.tracks.size()) > kMaxTracks - totalTracks) {
                formatFail("model exceeds the maximum total animation track count (" + std::to_string(kMaxTracks) +
                           ")");
            }
            totalTracks += static_cast<uint64_t>(a.tracks.size());
            for (const AnimationTrack& tr : a.tracks) {
                if (static_cast<uint64_t>(tr.keyframes.size()) > kMaxKeyframes - totalKeyframes) {
                    formatFail("model exceeds the maximum total animation keyframe count (" +
                               std::to_string(kMaxKeyframes) + ")");
                }
                totalKeyframes += static_cast<uint64_t>(tr.keyframes.size());
            }
        }

        const std::vector<ValidationIssue> issues = validateModel(model);
        if (hasValidationErrors(issues)) {
            formatFail("cannot serialize invalid model:\n" + formatValidationIssues(issues));
        }

        std::vector<std::string> assetNames;
        assetNames.reserve(model.textures.size());
        for (size_t i = 0; i < model.textures.size(); ++i) {
            assetNames.push_back(makeTextureAssetName(model.textures[i].name, i));
        }

        Json root = Json::object();
        root["format"] = "rmodel";
        root["formatVersion"] = kProjectFormatVersion;
        root["generator"] = kGeneratorName;
        if (autosaveOriginalPath && autosaveTimestamp) {
            Json a = Json::object();
            a["originalProjectPath"] = *autosaveOriginalPath;
            a["timestamp"] = *autosaveTimestamp;
            a["modelName"] = model.name;
            root["autosave"] = std::move(a);
        }
        root["model"] = modelToJson(model, assetNames);

        const std::string manifest = root.dump();
        if (manifest.size() > kMaxManifestBytes) {
            formatFail("manifest.json exceeds the 256 MiB limit (" + std::to_string(manifest.size()) + " bytes)");
        }

        std::vector<ZipEntry> entries;
        entries.reserve(1 + model.textures.size());
        ZipEntry manifestEntry;
        manifestEntry.name = kManifestEntryName;
        manifestEntry.data.assign(manifest.begin(), manifest.end());
        manifestEntry.compress = true;
        entries.push_back(std::move(manifestEntry));
        for (size_t i = 0; i < model.textures.size(); ++i) {
            ZipEntry e;
            e.name = assetNames[i];
            e.data = model.textures[i].data;
            e.compress = true;
            entries.push_back(std::move(e));
        }

        Result<std::vector<uint8_t>> zip = buildZip(entries);
        if (!zip) {
            return failureWithDiagnostics<std::vector<uint8_t>>(std::move(zip.diagnostics),
                                                                "failed to build .rmodel archive");
        }
        return Out::success(std::move(*zip));
    } catch (const FormatError& e) {
        return Out::failure(e.what());
    } catch (const Json::exception& e) {
        return Out::failure(std::string("failed to encode .rmodel manifest: ") + e.what());
    } catch (const std::bad_alloc&) {
        return Out::failure("out of memory while serializing project");
    } catch (const std::exception& e) {
        return Out::failure(std::string("failed to serialize project: ") + e.what());
    } catch (...) {
        return Out::failure("failed to serialize project: unknown error");
    }
}

// ---------------------------------------------------------------------------
// Deserialization (JSON -> Model)
// ---------------------------------------------------------------------------

void requireObject(const Json& j, std::string_view ctx) {
    if (!j.is_object()) formatFail(std::string(ctx) + " must be a JSON object");
}

void requireArray(const Json& j, std::string_view ctx) {
    if (!j.is_array()) formatFail(std::string(ctx) + " must be a JSON array");
}

const Json& field(const Json& obj, const char* key, std::string_view ctx) {
    if (!obj.is_object()) formatFail(std::string(ctx) + ": expected a JSON object containing '" + key + "'");
    const auto it = obj.find(key);
    if (it == obj.end()) formatFail(std::string(ctx) + ": missing field '" + key + "'");
    return *it;
}

std::string asString(const Json& j, const std::string& ctx) {
    if (!j.is_string()) formatFail(ctx + " must be a string");
    return j.get<std::string>();
}

bool asBool(const Json& j, const std::string& ctx) {
    if (!j.is_boolean()) formatFail(ctx + " must be a boolean");
    return j.get<bool>();
}

double asDouble(const Json& j, const std::string& ctx) {
    if (!j.is_number()) formatFail(ctx + " must be a number");
    double v = 0.0;
    try {
        v = j.get<double>();
    } catch (const Json::exception&) {
        formatFail(ctx + " is not a representable number");
    }
    if (!std::isfinite(v)) formatFail(ctx + " must be finite");
    return v;
}

float asFloat(const Json& j, const std::string& ctx) {
    const double d = asDouble(j, ctx);
    const float f = static_cast<float>(d);
    if (!std::isfinite(f)) formatFail(ctx + " is outside the finite float range");
    return f;
}

int64_t asInt64(const Json& j, const std::string& ctx) {
    if (!j.is_number_integer()) formatFail(ctx + " must be an integer");
    if (j.is_number_unsigned()) {
        const uint64_t u = j.get<uint64_t>();
        if (u > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
            formatFail(ctx + " integer is out of range");
        }
        return static_cast<int64_t>(u);
    }
    return j.get<int64_t>();
}

int asInt32(const Json& j, const std::string& ctx) {
    const int64_t v = asInt64(j, ctx);
    if (v < static_cast<int64_t>(std::numeric_limits<int32_t>::min()) ||
        v > static_cast<int64_t>(std::numeric_limits<int32_t>::max())) {
        formatFail(ctx + " is out of 32-bit integer range");
    }
    return static_cast<int>(v);
}

uint32_t asUInt32(const Json& j, const std::string& ctx) {
    if (!j.is_number_integer()) formatFail(ctx + " must be an integer");
    uint64_t v = 0;
    if (j.is_number_unsigned()) {
        v = j.get<uint64_t>();
    } else {
        const int64_t s = j.get<int64_t>();
        if (s < 0) formatFail(ctx + " must be a non-negative integer");
        v = static_cast<uint64_t>(s);
    }
    if (v > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max())) {
        formatFail(ctx + " is out of uint32 range");
    }
    return static_cast<uint32_t>(v);
}

Vec2 vec2FromJson(const Json& j, const std::string& ctx) {
    if (!j.is_array() || j.size() != 2) formatFail(ctx + " must be an array of 2 numbers");
    return Vec2(asFloat(j[0], ctx + "[0]"), asFloat(j[1], ctx + "[1]"));
}

Vec3 vec3FromJson(const Json& j, const std::string& ctx) {
    if (!j.is_array() || j.size() != 3) formatFail(ctx + " must be an array of 3 numbers");
    return Vec3(asFloat(j[0], ctx + "[0]"), asFloat(j[1], ctx + "[1]"), asFloat(j[2], ctx + "[2]"));
}

Quat quatFromJson(const Json& j, const std::string& ctx) {
    requireObject(j, ctx);
    const float w = asFloat(field(j, "w", ctx), ctx + ".w");
    const float x = asFloat(field(j, "x", ctx), ctx + ".x");
    const float y = asFloat(field(j, "y", ctx), ctx + ".y");
    const float z = asFloat(field(j, "z", ctx), ctx + ".z");
    return Quat(w, x, y, z);
}

Transform transformFromJson(const Json& j, const std::string& ctx) {
    requireObject(j, ctx);
    Transform t;
    t.position = vec3FromJson(field(j, "position", ctx), ctx + ".position");
    t.rotation = quatFromJson(field(j, "rotation", ctx), ctx + ".rotation");
    t.scale = vec3FromJson(field(j, "scale", ctx), ctx + ".scale");
    return t;
}

CollisionVolume collisionFromJson(const Json& j, const std::string& ctx) {
    requireObject(j, ctx);
    CollisionVolume c;
    c.type = static_cast<CollisionType>(asInt32(field(j, "type", ctx), ctx + ".type"));
    c.axis = static_cast<Axis>(asInt32(field(j, "axis", ctx), ctx + ".axis"));
    c.scales = vec3FromJson(field(j, "scales", ctx), ctx + ".scales");
    c.offsets = vec3FromJson(field(j, "offsets", ctx), ctx + ".offsets");
    return c;
}

BoundingBox boundsFromJson(const Json& j, const std::string& ctx) {
    requireObject(j, ctx);
    BoundingBox b;
    b.valid = asBool(field(j, "valid", ctx), ctx + ".valid");
    b.min = vec3FromJson(field(j, "min", ctx), ctx + ".min");
    b.max = vec3FromJson(field(j, "max", ctx), ctx + ".max");
    return b;
}

ExportSettings exportSettingsFromJson(const Json& j, const std::string& ctx) {
    requireObject(j, ctx);
    ExportSettings s;
    s.fullPackage = asBool(field(j, "fullPackage", ctx), ctx + ".fullPackage");
    s.outputDirectory = asString(field(j, "outputDirectory", ctx), ctx + ".outputDirectory");
    s.unitName = asString(field(j, "unitName", ctx), ctx + ".unitName");
    s.side = asString(field(j, "side", ctx), ctx + ".side");
    s.objectName = asString(field(j, "objectName", ctx), ctx + ".objectName");
    s.scriptName = asString(field(j, "scriptName", ctx), ctx + ".scriptName");
    s.modelRelativePath = asString(field(j, "modelRelativePath", ctx), ctx + ".modelRelativePath");
    s.textureDir = asString(field(j, "textureDir", ctx), ctx + ".textureDir");
    s.unitDefRelativePath = asString(field(j, "unitDefRelativePath", ctx), ctx + ".unitDefRelativePath");
    s.scriptRelativePath = asString(field(j, "scriptRelativePath", ctx), ctx + ".scriptRelativePath");
    s.collisionLuaRelativePath =
        asString(field(j, "collisionLuaRelativePath", ctx), ctx + ".collisionLuaRelativePath");
    s.exportCollisionLua = asBool(field(j, "exportCollisionLua", ctx), ctx + ".exportCollisionLua");
    s.exportAnimationLua = asBool(field(j, "exportAnimationLua", ctx), ctx + ".exportAnimationLua");
    s.exportTextures = asBool(field(j, "exportTextures", ctx), ctx + ".exportTextures");
    s.useExistingScripts = asBool(field(j, "useExistingScripts", ctx), ctx + ".useExistingScripts");
    if (const auto it = j.find("textureFormat"); it != j.end()) {
        s.textureFormat =
            parseTextureExportFormatKey(asString(*it, ctx + ".textureFormat"), s.textureFormat);
    }
    if (const auto it = j.find("textureColorDepth"); it != j.end()) {
        s.textureColorDepth = tgaColorDepthFromInt(asInt32(*it, ctx + ".textureColorDepth"));
    }
    if (const auto it = j.find("texturePreserveAlpha"); it != j.end()) {
        s.texturePreserveAlpha = asBool(*it, ctx + ".texturePreserveAlpha");
    }
    if (const auto it = j.find("textureRleCompression"); it != j.end()) {
        s.textureRleCompression = asBool(*it, ctx + ".textureRleCompression");
    }
    if (const auto it = j.find("textureConvertOnExport"); it != j.end()) {
        s.textureConvertOnExport = asBool(*it, ctx + ".textureConvertOnExport");
    }
    return s;
}

std::string optionalStringField(const Json& obj, const char* key, const std::string& ctx,
                                const std::string& fallback) {
    const auto it = obj.find(key);
    if (it == obj.end()) return fallback;
    return asString(*it, ctx + "." + key);
}

bool optionalBoolField(const Json& obj, const char* key, const std::string& ctx, bool fallback) {
    const auto it = obj.find(key);
    if (it == obj.end()) return fallback;
    return asBool(*it, ctx + "." + key);
}

float optionalFloatField(const Json& obj, const char* key, const std::string& ctx,
                         float fallback) {
    const auto it = obj.find(key);
    if (it == obj.end()) return fallback;
    return asFloat(*it, ctx + "." + key);
}

int optionalIntField(const Json& obj, const char* key, const std::string& ctx, int fallback) {
    const auto it = obj.find(key);
    if (it == obj.end()) return fallback;
    return asInt32(*it, ctx + "." + key);
}

bool parseUInt32Key(const std::string& text, uint32_t& out) {
    if (text.empty()) return false;
    uint64_t value = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') return false;
        value = value * 10 + static_cast<uint64_t>(ch - '0');
        if (value > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max())) return false;
    }
    out = static_cast<uint32_t>(value);
    return true;
}

UnitConfig unitConfigFromJson(const Json& j, const std::string& ctx) {
    requireObject(j, ctx);
    UnitConfig u;
    u.internalName = optionalStringField(j, "internalName", ctx, u.internalName);
    u.displayName = optionalStringField(j, "displayName", ctx, u.displayName);
    u.description = optionalStringField(j, "description", ctx, u.description);
    u.modelName = optionalStringField(j, "modelName", ctx, u.modelName);
    u.scriptName = optionalStringField(j, "scriptName", ctx, u.scriptName);
    u.icon = optionalStringField(j, "icon", ctx, u.icon);
    u.category = optionalStringField(j, "category", ctx, u.category);
    u.health = optionalFloatField(j, "health", ctx, u.health);
    u.metalCost = optionalFloatField(j, "metalCost", ctx, u.metalCost);
    u.energyCost = optionalFloatField(j, "energyCost", ctx, u.energyCost);
    u.buildTime = optionalFloatField(j, "buildTime", ctx, u.buildTime);
    u.footprintX = optionalIntField(j, "footprintX", ctx, u.footprintX);
    u.footprintZ = optionalIntField(j, "footprintZ", ctx, u.footprintZ);
    u.sightDistance = optionalFloatField(j, "sightDistance", ctx, u.sightDistance);
    u.canMove = optionalBoolField(j, "canMove", ctx, u.canMove);
    u.movementClass = optionalStringField(j, "movementClass", ctx, u.movementClass);
    u.speed = optionalFloatField(j, "speed", ctx, u.speed);
    u.rSpeed = optionalFloatField(j, "rSpeed", ctx, u.rSpeed);
    u.maxAcc = optionalFloatField(j, "maxAcc", ctx, u.maxAcc);
    u.maxDec = optionalFloatField(j, "maxDec", ctx, u.maxDec);
    u.turnRate = optionalFloatField(j, "turnRate", ctx, u.turnRate);
    u.turnInPlace = optionalBoolField(j, "turnInPlace", ctx, u.turnInPlace);
    u.canAttack = optionalBoolField(j, "canAttack", ctx, u.canAttack);
    u.canGuard = optionalBoolField(j, "canGuard", ctx, u.canGuard);
    u.canPatrol = optionalBoolField(j, "canPatrol", ctx, u.canPatrol);
    u.builder = optionalBoolField(j, "builder", ctx, u.builder);
    u.reclaimable = optionalBoolField(j, "reclaimable", ctx, u.reclaimable);
    u.repairable = optionalBoolField(j, "repairable", ctx, u.repairable);
    if (const auto modeIt = j.find("mode"); modeIt != j.end()) {
        const std::string modeKey = asString(*modeIt, ctx + ".mode");
        UnitMode parsedMode = UnitMode::Custom;
        if (parseUnitModeKey(modeKey, parsedMode)) u.mode = parsedMode;
    }
    sanitizeUnitConfig(u);
    return u;
}

ScriptingState scriptingFromJson(const Json& j) {
    requireObject(j, "model.scripting");
    const std::string ctx = "model.scripting";
    ScriptingState s;
    s.initialized = optionalBoolField(j, "initialized", ctx, s.initialized);

    if (const auto it = j.find("unit"); it != j.end()) {
        s.unit = unitConfigFromJson(*it, ctx + ".unit");
    }

    if (const auto it = j.find("pieceRoles"); it != j.end()) {
        requireObject(*it, ctx + ".pieceRoles");
        for (auto roleIt = it->cbegin(); roleIt != it->cend(); ++roleIt) {
            const std::string key = roleIt.key();
            uint32_t pieceId = 0;
            if (!parseUInt32Key(key, pieceId)) {
                formatFail(ctx + ".pieceRoles has invalid piece id key '" + key + "'");
            }
            const std::string roleKey = asString(roleIt.value(), ctx + ".pieceRoles." + key);
            PieceRole role = PieceRole::None;
            if (!parsePieceRoleKey(roleKey, role)) continue;
            s.pieceRoles.emplace(pieceId, role);
        }
    }

    if (const auto it = j.find("files"); it != j.end()) {
        requireArray(*it, ctx + ".files");
        if (it->size() > kMaxScriptFiles) {
            formatFail(ctx + ".files has too many entries (" + std::to_string(it->size()) +
                       "; limit " + std::to_string(kMaxScriptFiles) + ")");
        }
        uint64_t totalBytes = 0;
        for (size_t i = 0; i < it->size(); ++i) {
            const Json& jf = (*it)[i];
            const std::string fctx = ctx + ".files[" + std::to_string(i) + "]";
            requireObject(jf, fctx);
            ScriptFile f;
            const std::string rawPath = optionalStringField(jf, "path", fctx, {});
            if (rawPath.empty()) formatFail(fctx + ".path is missing or empty");
            std::string normalized;
            std::string pathError;
            if (!normalizeScriptPath(rawPath, normalized, &pathError)) {
                formatFail(fctx + ".path '" + rawPath + "' is invalid: " + pathError);
            }
            f.path = std::move(normalized);
            if (const auto kit = jf.find("kind"); kit != jf.end()) {
                const std::string kindKey = asString(*kit, fctx + ".kind");
                if (!parseScriptFileKindKey(kindKey, f.kind)) f.kind = ScriptFileKind::Other;
            }
            f.content = optionalStringField(jf, "content", fctx, {});
            f.lastGeneratedContent = optionalStringField(jf, "lastGeneratedContent", fctx, {});
            f.sourceFingerprint = optionalStringField(jf, "sourceFingerprint", fctx, {});
            auto addSize = [&](const std::string& text) {
                const uint64_t size = static_cast<uint64_t>(text.size());
                if (size > kMaxScriptTotalBytes - totalBytes) {
                    formatFail(ctx + ".files exceed the 64 MiB total content limit");
                }
                totalBytes += size;
            };
            addSize(f.path);
            addSize(f.content);
            addSize(f.lastGeneratedContent);
            addSize(f.sourceFingerprint);
            f.excludedFromGeneration =
                optionalBoolField(jf, "excludedFromGeneration", fctx, f.excludedFromGeneration);
            f.autoGenerated = optionalBoolField(jf, "autoGenerated", fctx, f.autoGenerated);
            f.hasManualEdits = optionalBoolField(jf, "hasManualEdits", fctx, f.hasManualEdits);
            s.files.push_back(std::move(f));
        }
    }

    if (const auto it = j.find("backups"); it != j.end()) {
        requireArray(*it, ctx + ".backups");
        if (it->size() > kMaxScriptBackups) {
            formatFail(ctx + ".backups has too many entries (" + std::to_string(it->size()) +
                       "; limit " + std::to_string(kMaxScriptBackups) + ")");
        }
        uint64_t totalBytes = 0;
        for (size_t i = 0; i < it->size(); ++i) {
            const Json& jb = (*it)[i];
            const std::string bctx = ctx + ".backups[" + std::to_string(i) + "]";
            requireObject(jb, bctx);
            ScriptBackup b;
            b.path = optionalStringField(jb, "path", bctx, {});
            b.content = optionalStringField(jb, "content", bctx, {});
            b.timestamp = optionalStringField(jb, "timestamp", bctx, {});
            auto addSize = [&](const std::string& text) {
                const uint64_t size = static_cast<uint64_t>(text.size());
                if (size > kMaxScriptBackupBytes - totalBytes) {
                    formatFail(ctx + ".backups exceed the 32 MiB total content limit");
                }
                totalBytes += size;
            };
            addSize(b.path);
            addSize(b.content);
            addSize(b.timestamp);
            s.backups.push_back(std::move(b));
        }
    }

    if (const auto it = j.find("generator"); it != j.end()) {
        requireObject(*it, ctx + ".generator");
        const std::string gctx = ctx + ".generator";
        GeneratorSettings g;
        g.targetGameDirectory =
            optionalStringField(*it, "targetGameDirectory", gctx, g.targetGameDirectory);
        g.targetRecoilVersion =
            optionalStringField(*it, "targetRecoilVersion", gctx, g.targetRecoilVersion);
        g.exportModel = optionalBoolField(*it, "exportModel", gctx, g.exportModel);
        g.exportTextures = optionalBoolField(*it, "exportTextures", gctx, g.exportTextures);
        g.exportScripts = optionalBoolField(*it, "exportScripts", gctx, g.exportScripts);
        g.createDirectories =
            optionalBoolField(*it, "createDirectories", gctx, g.createDirectories);
        g.backupOverwritten =
            optionalBoolField(*it, "backupOverwritten", gctx, g.backupOverwritten);
        g.updateOnlyAutoBlocks =
            optionalBoolField(*it, "updateOnlyAutoBlocks", gctx, g.updateOnlyAutoBlocks);
        s.generator = std::move(g);
    }

    s.selectedFile = optionalStringField(j, "selectedFile", ctx, s.selectedFile);
    s.selectedCategory = optionalStringField(j, "selectedCategory", ctx, s.selectedCategory);
    return s;
}

Model modelFromJson(const Json& root, const std::unordered_map<std::string, const ZipEntry*>& zipEntries) {
    requireObject(root, "manifest");
    const std::string format = asString(field(root, "format", "manifest"), "manifest.format");
    if (format != "rmodel") {
        formatFail("unsupported project format '" + format + "' (expected 'rmodel')");
    }
    const int64_t version = asInt64(field(root, "formatVersion", "manifest"), "manifest.formatVersion");
    if (version != static_cast<int64_t>(kProjectFormatVersion)) {
        if (version > static_cast<int64_t>(kProjectFormatVersion)) {
            formatFail("unsupported .rmodel formatVersion " + std::to_string(version) +
                       " (this build supports version " + std::to_string(kProjectFormatVersion) + ")");
        }
        formatFail("invalid .rmodel formatVersion " + std::to_string(version) + " (expected " +
                   std::to_string(kProjectFormatVersion) + ")");
    }

    const Json& jm = field(root, "model", "manifest");
    requireObject(jm, "manifest.model");
    Model model;
    model.name = asString(field(jm, "name", "model"), "model.name");
    model.sourceFormat = asString(field(jm, "sourceFormat", "model"), "model.sourceFormat");
    model.nextPieceId = asUInt32(field(jm, "nextPieceId", "model"), "model.nextPieceId");

    // Materials
    const Json& jmaterials = field(jm, "materials", "model");
    requireArray(jmaterials, "model.materials");
    if (jmaterials.size() > kMaxMaterials) {
        formatFail("model has too many materials (" + std::to_string(jmaterials.size()) + ")");
    }
    model.materials.reserve(jmaterials.size());
    for (size_t i = 0; i < jmaterials.size(); ++i) {
        const std::string mctx = "model.materials[" + std::to_string(i) + "]";
        const Json& jmat = jmaterials[i];
        requireObject(jmat, mctx);
        Material m;
        m.name = asString(field(jmat, "name", mctx), mctx + ".name");
        m.colorTexture = asString(field(jmat, "colorTexture", mctx), mctx + ".colorTexture");
        m.otherTexture = asString(field(jmat, "otherTexture", mctx), mctx + ".otherTexture");
        m.diffuse = vec3FromJson(field(jmat, "diffuse", mctx), mctx + ".diffuse");
        m.specular = vec3FromJson(field(jmat, "specular", mctx), mctx + ".specular");
        m.shininess = asFloat(field(jmat, "shininess", mctx), mctx + ".shininess");
        m.opacity = asFloat(field(jmat, "opacity", mctx), mctx + ".opacity");
        model.materials.push_back(std::move(m));
    }

    // Textures (metadata + embedded bytes resolved from the archive)
    const Json& jtextures = field(jm, "textures", "model");
    requireArray(jtextures, "model.textures");
    if (jtextures.size() > kMaxTextures) {
        formatFail("model has too many textures (" + std::to_string(jtextures.size()) + ")");
    }
    model.textures.reserve(jtextures.size());
    for (size_t i = 0; i < jtextures.size(); ++i) {
        const std::string tctx = "model.textures[" + std::to_string(i) + "]";
        const Json& jt = jtextures[i];
        requireObject(jt, tctx);
        TextureAsset t;
        t.name = asString(field(jt, "name", tctx), tctx + ".name");
        t.originalPath = asString(field(jt, "originalPath", tctx), tctx + ".originalPath");
        t.format = asString(field(jt, "format", tctx), tctx + ".format");
        t.width = asUInt32(field(jt, "width", tctx), tctx + ".width");
        t.height = asUInt32(field(jt, "height", tctx), tctx + ".height");
        const std::string asset = asString(field(jt, "asset", tctx), tctx + ".asset");
        if (asset.empty()) formatFail(tctx + " references an empty asset entry name");
        const auto it = zipEntries.find(asset);
        if (it == zipEntries.end() || it->second == nullptr) {
            formatFail(tctx + " references missing asset entry '" + asset + "'");
        }
        t.data = it->second->data;
        model.textures.push_back(std::move(t));
    }
    model.texture1 = asString(field(jm, "texture1", "model"), "model.texture1");
    model.texture2 = asString(field(jm, "texture2", "model"), "model.texture2");

    // Pieces
    const Json& jpieces = field(jm, "pieces", "model");
    requireArray(jpieces, "model.pieces");
    if (jpieces.size() > kMaxPieces) {
        formatFail("model has too many pieces (" + std::to_string(jpieces.size()) + ")");
    }
    uint64_t totalVertices = 0;
    uint64_t totalIndices = 0;
    model.pieces.reserve(jpieces.size());
    for (size_t pi = 0; pi < jpieces.size(); ++pi) {
        const std::string pctx = "model.pieces[" + std::to_string(pi) + "]";
        const Json& jp = jpieces[pi];
        requireObject(jp, pctx);
        Piece p;
        p.id = asUInt32(field(jp, "id", pctx), pctx + ".id");
        p.name = asString(field(jp, "name", pctx), pctx + ".name");
        p.parent = asUInt32(field(jp, "parent", pctx), pctx + ".parent");
        const Json& jchildren = field(jp, "children", pctx);
        requireArray(jchildren, pctx + ".children");
        p.children.reserve(jchildren.size());
        for (size_t ci = 0; ci < jchildren.size(); ++ci) {
            p.children.push_back(
                asUInt32(jchildren[ci], pctx + ".children[" + std::to_string(ci) + "]"));
        }
        p.transform = transformFromJson(field(jp, "transform", pctx), pctx + ".transform");
        // Optional for projects saved before restOriginLocal was persisted.
        if (const auto restIt = jp.find("restOriginLocal"); restIt != jp.end()) {
            p.restOriginLocal = vec3FromJson(*restIt, pctx + ".restOriginLocal");
        } else {
            p.restOriginLocal = Vec3(0.0f);
        }

        const Json& jmesh = field(jp, "mesh", pctx);
        requireObject(jmesh, pctx + ".mesh");
        const std::string mctx = pctx + ".mesh";
        const Json& jvertices = field(jmesh, "vertices", mctx);
        requireArray(jvertices, mctx + ".vertices");
        if (static_cast<uint64_t>(jvertices.size()) > kMaxTotalVertices - totalVertices) {
            formatFail("model exceeds the maximum total vertex count (" + std::to_string(kMaxTotalVertices) + ")");
        }
        totalVertices += static_cast<uint64_t>(jvertices.size());
        p.mesh.vertices.reserve(jvertices.size());
        for (size_t vi = 0; vi < jvertices.size(); ++vi) {
            const std::string vctx = mctx + ".vertices[" + std::to_string(vi) + "]";
            const Json& jv = jvertices[vi];
            requireObject(jv, vctx);
            Vertex v;
            v.position = vec3FromJson(field(jv, "position", vctx), vctx + ".position");
            v.normal = vec3FromJson(field(jv, "normal", vctx), vctx + ".normal");
            v.uv = vec2FromJson(field(jv, "uv", vctx), vctx + ".uv");
            p.mesh.vertices.push_back(v);
        }
        const Json& jindices = field(jmesh, "indices", mctx);
        requireArray(jindices, mctx + ".indices");
        if (static_cast<uint64_t>(jindices.size()) > kMaxTotalIndices - totalIndices) {
            formatFail("model exceeds the maximum total index count (" + std::to_string(kMaxTotalIndices) + ")");
        }
        totalIndices += static_cast<uint64_t>(jindices.size());
        p.mesh.indices.reserve(jindices.size());
        for (size_t ii = 0; ii < jindices.size(); ++ii) {
            p.mesh.indices.push_back(
                asUInt32(jindices[ii], mctx + ".indices[" + std::to_string(ii) + "]"));
        }

        p.material = asInt32(field(jp, "material", pctx), pctx + ".material");
        p.collision = collisionFromJson(field(jp, "collision", pctx), pctx + ".collision");
        p.visible = asBool(field(jp, "visible", pctx), pctx + ".visible");
        p.locked = asBool(field(jp, "locked", pctx), pctx + ".locked");
        p.marker = asBool(field(jp, "marker", pctx), pctx + ".marker");
        // Optional editor appearance / primitive metadata (older projects lack them).
        if (const auto it = jp.find("editorColor"); it != jp.end()) {
            p.editorColor = vec3FromJson(*it, pctx + ".editorColor");
        }
        if (const auto it = jp.find("editorOpacity"); it != jp.end()) {
            p.editorOpacity = asFloat(*it, pctx + ".editorOpacity");
            if (!(p.editorOpacity >= 0.0f && p.editorOpacity <= 1.0f)) {
                formatFail(pctx + ".editorOpacity must be in range [0, 1]");
            }
        }
        if (const auto it = jp.find("editorWireframe"); it != jp.end()) {
            p.editorWireframe = asBool(*it, pctx + ".editorWireframe");
        }
        if (const auto it = jp.find("excludedFromExport"); it != jp.end()) {
            p.excludedFromExport = asBool(*it, pctx + ".excludedFromExport");
        }
        if (const auto it = jp.find("primitiveType"); it != jp.end()) {
            p.primitiveType = asString(*it, pctx + ".primitiveType");
        }
        if (const auto it = jp.find("primitiveSegments"); it != jp.end()) {
            p.primitiveSegments = asInt32(*it, pctx + ".primitiveSegments");
        }
        if (const auto it = jp.find("primitivePolygons"); it != jp.end()) {
            p.primitivePolygons = asInt32(*it, pctx + ".primitivePolygons");
        }
        model.pieces.push_back(std::move(p));
    }

    PieceId maxPieceId = kInvalidPiece;
    for (const Piece& piece : model.pieces) {
        if (piece.id > maxPieceId) maxPieceId = piece.id;
    }
    if (model.nextPieceId == kInvalidPiece || model.nextPieceId <= maxPieceId) {
        formatFail("model.nextPieceId (" + std::to_string(model.nextPieceId) +
                   ") must be greater than every piece id (maximum " +
                   std::to_string(maxPieceId) + ")");
    }

    // S3O properties
    const Json& js3o = field(jm, "s3o", "model");
    requireObject(js3o, "model.s3o");
    const std::string sctx = "model.s3o";
    model.s3o.radius = asFloat(field(js3o, "radius", sctx), sctx + ".radius");
    model.s3o.height = asFloat(field(js3o, "height", sctx), sctx + ".height");
    model.s3o.mid = vec3FromJson(field(js3o, "mid", sctx), sctx + ".mid");
    model.s3o.autoFit = asBool(field(js3o, "autoFit", sctx), sctx + ".autoFit");
    model.s3o.manualBounds = asBool(field(js3o, "manualBounds", sctx), sctx + ".manualBounds");
    model.s3o.boundsOverride =
        boundsFromJson(field(js3o, "boundsOverride", sctx), sctx + ".boundsOverride");

    model.unitCollision = collisionFromJson(field(jm, "unitCollision", "model"), "model.unitCollision");
    model.selectionCollision =
        collisionFromJson(field(jm, "selectionCollision", "model"), "model.selectionCollision");
    model.usePieceCollisionVolumes =
        asBool(field(jm, "usePieceCollisionVolumes", "model"), "model.usePieceCollisionVolumes");
    model.usePieceSelectionVolumes =
        asBool(field(jm, "usePieceSelectionVolumes", "model"), "model.usePieceSelectionVolumes");

    // Animations
    const Json& janimations = field(jm, "animations", "model");
    requireArray(janimations, "model.animations");
    if (janimations.size() > kMaxAnimations) {
        formatFail("model has too many animations (" + std::to_string(janimations.size()) + ")");
    }
    uint64_t totalTracks = 0;
    uint64_t totalKeyframes = 0;
    model.animations.reserve(janimations.size());
    for (size_t ai = 0; ai < janimations.size(); ++ai) {
        const std::string actx = "model.animations[" + std::to_string(ai) + "]";
        const Json& ja = janimations[ai];
        requireObject(ja, actx);
        Animation anim;
        anim.name = asString(field(ja, "name", actx), actx + ".name");
        anim.duration = asDouble(field(ja, "duration", actx), actx + ".duration");
        anim.loop = asBool(field(ja, "loop", actx), actx + ".loop");
        const Json& jtracks = field(ja, "tracks", actx);
        requireArray(jtracks, actx + ".tracks");
        for (size_t ti = 0; ti < jtracks.size(); ++ti) {
            if (totalTracks >= kMaxTracks) {
                formatFail("model exceeds the maximum total animation track count (" +
                           std::to_string(kMaxTracks) + ")");
            }
            ++totalTracks;
            const std::string trctx = actx + ".tracks[" + std::to_string(ti) + "]";
            const Json& jtr = jtracks[ti];
            requireObject(jtr, trctx);
            AnimationTrack tr;
            tr.piece = asUInt32(field(jtr, "piece", trctx), trctx + ".piece");
            tr.channel = static_cast<AnimationChannel>(
                asInt32(field(jtr, "channel", trctx), trctx + ".channel"));
            const Json& jkeys = field(jtr, "keyframes", trctx);
            requireArray(jkeys, trctx + ".keyframes");
            if (static_cast<uint64_t>(jkeys.size()) > kMaxKeyframes - totalKeyframes) {
                formatFail("model exceeds the maximum total animation keyframe count (" +
                           std::to_string(kMaxKeyframes) + ")");
            }
            totalKeyframes += static_cast<uint64_t>(jkeys.size());
            tr.keyframes.reserve(jkeys.size());
            for (size_t ki = 0; ki < jkeys.size(); ++ki) {
                const std::string kctx = trctx + ".keyframes[" + std::to_string(ki) + "]";
                const Json& jk = jkeys[ki];
                requireObject(jk, kctx);
                Keyframe k;
                k.time = asDouble(field(jk, "time", kctx), kctx + ".time");
                k.value = vec3FromJson(field(jk, "value", kctx), kctx + ".value");
                tr.keyframes.push_back(k);
            }
            anim.tracks.push_back(std::move(tr));
        }
        model.animations.push_back(std::move(anim));
    }

    model.exportSettings = exportSettingsFromJson(field(jm, "exportSettings", "model"), "model.exportSettings");
    if (const auto scriptingIt = jm.find("scripting"); scriptingIt != jm.end()) {
        model.scripting = scriptingFromJson(*scriptingIt);
    }

    const std::vector<ValidationIssue> issues = validateModel(model);
    if (hasValidationErrors(issues)) {
        formatFail("deserialized model failed validation:\n" + formatValidationIssues(issues));
    }
    return model;
}

Result<Model> deserializeProjectImpl(const uint8_t* data, size_t size) {
    using Out = Result<Model>;
    try {
        if (data == nullptr && size > 0) {
            return Out::failure("invalid project data: null data pointer");
        }
        Result<std::vector<ZipEntry>> zip = readZip(data, size);
        if (!zip) {
            return failureWithDiagnostics<Model>(std::move(zip.diagnostics), "failed to read project archive");
        }
        const ZipEntry* manifestEntry = nullptr;
        std::unordered_map<std::string, const ZipEntry*> entriesByName;
        entriesByName.reserve(zip->size());
        for (const ZipEntry& e : *zip) {
            if (e.name == kManifestEntryName) manifestEntry = &e;
            entriesByName.emplace(e.name, &e);
        }
        if (manifestEntry == nullptr) {
            return Out::failure("invalid .rmodel archive: missing manifest.json");
        }
        if (manifestEntry->data.empty()) {
            return Out::failure("invalid .rmodel archive: manifest.json is empty");
        }
        if (manifestEntry->data.size() > kMaxManifestBytes) {
            return Out::failure("invalid .rmodel archive: manifest.json exceeds the 256 MiB limit");
        }
        Json root;
        try {
            const char* begin = reinterpret_cast<const char*>(manifestEntry->data.data());
            const char* end = begin + manifestEntry->data.size();
            root = Json::parse(begin, end);
        } catch (const Json::parse_error& e) {
            return Out::failure(std::string("malformed manifest.json: ") + e.what());
        }
        Model model = modelFromJson(root, entriesByName);
        return Out::success(std::move(model));
    } catch (const FormatError& e) {
        return Out::failure(e.what());
    } catch (const Json::exception& e) {
        return Out::failure(std::string("invalid manifest.json: ") + e.what());
    } catch (const std::bad_alloc&) {
        return Out::failure("out of memory while deserializing project");
    } catch (const std::exception& e) {
        return Out::failure(std::string("failed to deserialize project: ") + e.what());
    } catch (...) {
        return Out::failure("failed to deserialize project: unknown error");
    }
}

std::string jsonStringField(const Json& obj, const char* key) {
    if (!obj.is_object()) return {};
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

bool parseJsonBytes(const std::vector<uint8_t>& bytes, Json& out) {
    if (bytes.empty()) return false;
    const char* begin = reinterpret_cast<const char*>(bytes.data());
    out = Json::parse(begin, begin + bytes.size(), nullptr, false);
    return !out.is_discarded();
}

} // namespace

// ---------------------------------------------------------------------------
// Public project API
// ---------------------------------------------------------------------------

Result<std::vector<uint8_t>> serializeProject(const Model& model) {
    return serializeProjectImpl(model, nullptr, nullptr);
}

Result<Model> deserializeProject(const uint8_t* data, size_t size) {
    return deserializeProjectImpl(data, size);
}

Result<Model> deserializeProject(const std::vector<uint8_t>& bytes) {
    return deserializeProjectImpl(bytes.data(), bytes.size());
}

Status saveProjectFile(const Model& model, const std::string& path) {
    if (path.empty()) return Status::failure("cannot save project: file path is empty");
    Result<std::vector<uint8_t>> bytes = serializeProject(model);
    if (!bytes) {
        return statusFailureWithDiagnostics(std::move(bytes.diagnostics), "failed to serialize project");
    }
    return writeFileAtomic(path, *bytes);
}

Result<Model> loadProjectFile(const std::string& path) {
    Result<std::vector<uint8_t>> bytes = readFileBytes(path, kMaxProjectFileBytes, "project");
    if (!bytes) {
        return failureWithDiagnostics<Model>(std::move(bytes.diagnostics), "failed to read project file");
    }
    return deserializeProject(*bytes);
}

// ---------------------------------------------------------------------------
// RecoveryStore
// ---------------------------------------------------------------------------

RecoveryStore::RecoveryStore(std::string directory) : directory_(directory.empty() ? "." : std::move(directory)) {}

std::string RecoveryStore::autosavePath() const {
    return joinPath(directory_, "autosave.rmodel");
}

std::string RecoveryStore::metaPath() const {
    return joinPath(directory_, "autosave.meta.json");
}

Status RecoveryStore::writeAutosave(const Model& model, const std::string& originalProjectPath) {
    try {
        const fs::path dirPath(directory_);
        std::error_code ec;
        fs::create_directories(dirPath, ec);
        if (ec) {
            std::error_code ec2;
            if (!fs::is_directory(dirPath, ec2)) {
                return Status::failure("cannot create autosave directory '" + directory_ + "': " + ec.message());
            }
        }
        const std::string timestamp = utcTimestampNow();
        if (timestamp.empty()) return Status::failure("failed to format current UTC timestamp");

        Result<std::vector<uint8_t>> bytes =
            serializeProjectImpl(model, &originalProjectPath, &timestamp);
        if (!bytes) {
            return statusFailureWithDiagnostics(std::move(bytes.diagnostics), "failed to serialize autosave");
        }

        const std::string projectPathOnDisk = autosavePath();
        Status writeStatus = writeFileAtomic(projectPathOnDisk, *bytes);
        if (!writeStatus) return writeStatus;

        Json meta = Json::object();
        meta["originalProjectPath"] = originalProjectPath;
        meta["timestamp"] = timestamp;
        meta["modelName"] = model.name;
        meta["autosavePath"] = projectPathOnDisk;
        const std::string metaText = meta.dump();
        const std::string metaFile = metaPath();
        Status metaStatus =
            writeFileAtomic(metaFile, reinterpret_cast<const uint8_t*>(metaText.data()), metaText.size());
        if (!metaStatus) {
            // Keep recovery usable through the embedded manifest metadata.
            std::error_code removeEc;
            fs::remove(fs::path(metaFile), removeEc);
            return metaStatus;
        }
        return Status::successStatus();
    } catch (const std::exception& e) {
        return Status::failure(std::string("failed to write autosave: ") + e.what());
    } catch (...) {
        return Status::failure("failed to write autosave");
    }
}

std::optional<RecoveryInfo> RecoveryStore::recoveryInfo() const {
    try {
        const std::string projectPathOnDisk = autosavePath();
        std::error_code ec;
        const fs::file_status st = fs::status(fs::path(projectPathOnDisk), ec);
        if (ec || !fs::is_regular_file(st)) return std::nullopt;

        // Verify that the autosave is a readable project archive and extract
        // the metadata embedded in its manifest (fallback when meta is absent).
        Result<std::vector<uint8_t>> bytes =
            readFileBytes(projectPathOnDisk, kMaxProjectFileBytes, "autosave");
        if (!bytes) return std::nullopt;
        Result<std::vector<ZipEntry>> zip = readZip(*bytes);
        if (!zip) return std::nullopt;
        Json manifest;
        bool haveManifest = false;
        for (const ZipEntry& e : *zip) {
            if (e.name != kManifestEntryName) continue;
            if (parseJsonBytes(e.data, manifest) && manifest.is_object()) haveManifest = true;
            break;
        }
        if (!haveManifest) return std::nullopt;

        RecoveryInfo info;
        info.autosavePath = projectPathOnDisk;
        const auto autoIt = manifest.find("autosave");
        if (autoIt != manifest.end() && autoIt->is_object()) {
            info.originalProjectPath = jsonStringField(*autoIt, "originalProjectPath");
            info.timestamp = jsonStringField(*autoIt, "timestamp");
            info.modelName = jsonStringField(*autoIt, "modelName");
        }
        if (info.modelName.empty()) {
            const auto modelIt = manifest.find("model");
            if (modelIt != manifest.end() && modelIt->is_object()) {
                info.modelName = jsonStringField(*modelIt, "name");
            }
        }

        // Prefer the sidecar metadata when it is present and valid.
        Result<std::vector<uint8_t>> metaBytes = readFileBytes(metaPath(), kMaxMetaBytes, "autosave metadata");
        if (metaBytes) {
            Json meta;
            if (parseJsonBytes(*metaBytes, meta) && meta.is_object()) {
                auto readField = [&](const char* key, std::string& out) {
                    const auto it = meta.find(key);
                    if (it != meta.end() && it->is_string()) {
                        out = it->get<std::string>();
                        return true;
                    }
                    return false;
                };
                readField("originalProjectPath", info.originalProjectPath);
                readField("timestamp", info.timestamp);
                readField("modelName", info.modelName);
            }
        }
        return info;
    } catch (...) {
        return std::nullopt;
    }
}

Result<Model> RecoveryStore::loadRecovery() const {
    using Out = Result<Model>;
    try {
        Result<std::vector<uint8_t>> bytes =
            readFileBytes(autosavePath(), kMaxProjectFileBytes, "autosave");
        if (!bytes) {
            return failureWithDiagnostics<Model>(std::move(bytes.diagnostics), "failed to read autosave");
        }
        return deserializeProject(*bytes);
    } catch (const std::exception& e) {
        return Out::failure(std::string("failed to load recovery: ") + e.what());
    } catch (...) {
        return Out::failure("failed to load recovery");
    }
}

bool RecoveryStore::clearRecovery() const {
    try {
        auto removeIfPresent = [](const std::string& p) {
            try {
                std::error_code ec;
                fs::remove(fs::path(p), ec);
                std::error_code existsEc;
                return !fs::exists(fs::path(p), existsEc);
            } catch (...) {
                return false;
            }
        };
        const bool projectRemoved = removeIfPresent(autosavePath());
        const bool metaRemoved = removeIfPresent(metaPath());
        return projectRemoved && metaRemoved;
    } catch (...) {
        return false;
    }
}

// ---------------------------------------------------------------------------
// RecentProjects
// ---------------------------------------------------------------------------

RecentProjects::RecentProjects(std::string filePath) : filePath_(std::move(filePath)) {
    reload();
}

void RecentProjects::reload() {
    entries_.clear();
    if (filePath_.empty()) return;
    try {
        Result<std::vector<uint8_t>> bytes = readFileBytes(filePath_, kMaxRecentFileBytes, "recent projects");
        if (!bytes) return;
        Json root;
        if (!parseJsonBytes(*bytes, root) || !root.is_object()) return;
        const auto it = root.find("recentProjects");
        if (it == root.end() || !it->is_array()) return;
        for (const Json& item : *it) {
            if (!item.is_string()) continue;
            entries_.push_back(item.get<std::string>());
            if (entries_.size() >= kMaxRecentEntries) break;
        }
    } catch (...) {
        entries_.clear();
    }
}

bool RecentProjects::add(const std::string& path, size_t maxEntries) {
    if (path.empty()) return false;
    try {
        entries_.erase(std::remove(entries_.begin(), entries_.end(), path), entries_.end());
        entries_.insert(entries_.begin(), path);
        const size_t limit = std::max<size_t>(1, maxEntries);
        if (entries_.size() > limit) entries_.resize(limit);
        return save();
    } catch (...) {
        return false;
    }
}

bool RecentProjects::remove(const std::string& path) {
    try {
        const auto oldSize = entries_.size();
        entries_.erase(std::remove(entries_.begin(), entries_.end(), path), entries_.end());
        if (entries_.size() == oldSize) return false;
        return save();
    } catch (...) {
        return false;
    }
}

bool RecentProjects::clear() {
    try {
        entries_.clear();
        return save();
    } catch (...) {
        return false;
    }
}

bool RecentProjects::save() const {
    if (filePath_.empty()) return true;
    try {
        Json root = Json::object();
        Json arr = Json::array();
        for (const std::string& entry : entries_) arr.push_back(entry);
        root["recentProjects"] = std::move(arr);
        const std::string text = root.dump();
        Status st = writeFileAtomic(filePath_, reinterpret_cast<const uint8_t*>(text.data()), text.size());
        return st.ok();
    } catch (...) {
        return false;
    }
}

} // namespace rme::project
