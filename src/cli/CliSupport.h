#pragma once

#include "core/Model.h"
#include "core/Result.h"
#include "exporters/PackageExporter.h"
#include "formats/s3o/S3OFormat.h"
#include "importers/Importers.h"

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rme::cli {

inline constexpr int kExitOk = 0;
inline constexpr int kExitFailure = 1;
inline constexpr int kExitUsage = 2;

std::string toLowerAscii(std::string text);
bool endsWithIgnoreCase(const std::string& text, const std::string& suffix);
/// Lower-case extension including the leading dot (e.g. ".s3o"), or empty.
std::string lowerExtension(const std::string& path);
bool isLuaPath(const std::string& path);
std::string pathStem(const std::string& path);
/// Lower-case ASCII letters/digits/underscore identifier for filenames and Lua.
std::string normalizeUnitName(const std::string& raw);

/// Formats a float without trailing noise and never emits nan/inf.
std::string formatFloat(float value, int precision = 6);
std::string formatVec3(const Vec3& value, int precision = 4);

bool parseFloatStrict(const std::string& text, float& out);
bool parsePositiveIntStrict(const std::string& text, int minValue, int maxValue, int& out);

const char* severityTag(Severity severity);
void printDiagnostics(const std::vector<Diagnostic>& diagnostics, std::ostream& os,
                      const std::string& context = {});
std::string firstErrorMessage(const std::vector<Diagnostic>& diagnostics,
                              const std::string& fallback = "Unknown error");
bool hasErrorDiagnostic(const std::vector<Diagnostic>& diagnostics);

template <typename T>
Result<T> failureWithDiagnostics(std::vector<Diagnostic> diagnostics, std::string fallback) {
    bool hasError = false;
    for (const auto& d : diagnostics) {
        if (d.severity == Severity::Error) {
            hasError = true;
            break;
        }
    }
    if (!hasError) diagnostics.push_back(Diagnostic::error(std::move(fallback)));
    Result<T> result;
    result.diagnostics = std::move(diagnostics);
    return result;
}

/// Small hand-written JSON writer so the CLI has no dependency on private
/// rme_core link dependencies.
class JsonWriter {
public:
    explicit JsonWriter(bool pretty = true);

    void beginObject();
    void endObject();
    void beginArray();
    void endArray();
    void key(std::string_view key);
    void valueString(std::string_view value);
    void valueInt(long long value);
    void valueSize(size_t value);
    void valueFloat(float value);
    void valueDouble(double value);
    void valueBool(bool value);
    void valueNull();

    const std::string& str() const noexcept { return out_; }

private:
    struct Scope {
        bool isArray = false;
        bool first = true;
    };

    void beforeValue();
    void newlineAndIndent(size_t depth);
    static std::string escape(std::string_view text);

    std::string out_;
    std::vector<Scope> scopes_;
    bool pretty_ = true;
    bool afterKey_ = false;
};

struct RawS3OHeader {
    int32_t version = 0;
    float radius = 0.0f;
    float height = 0.0f;
    Vec3 mid{0.0f, 0.0f, 0.0f};
    std::string texture1;
    std::string texture2;
};

struct LoadedModel {
    Model model;
    std::vector<Diagnostic> diagnostics;
    std::string format; // lower-case format name without dot
    std::optional<RawS3OHeader> rawS3O;
};

bool isSupportedInputExtension(const std::string& extensionLower);
bool isSupportedInputPath(const std::string& path);

/// Loads .rmodel via project::loadProjectFile and importable formats
/// (.s3o, .obj, .fbx, .stl, .gltf, .glb, .dae) via importModelFile. When
/// captureRawS3O is true, .s3o files are inspected through s3o::importFile and
/// s3o::readFile instead (used by `info`). Diagnostics are returned on both
/// success and failure.
Result<LoadedModel> loadModelFile(const std::string& path, const ImportOptions& importOptions,
                                  bool captureRawS3O = false);

enum class ExportFormat { S3O, RModel };

std::optional<ExportFormat> exportFormatFromPath(const std::string& path);
const char* exportFormatExtension(ExportFormat format);

/// Writes either a single binary S3O file (exportS3OToFile) or a .rmodel
/// project file (project::saveProjectFile). All diagnostics are returned in
/// the Result; payload diagnostics are empty.
Result<PackageExportResult> saveModelToFile(const Model& model, ExportFormat format,
                                            const std::string& path);

Result<PackageExportResult> exportPackageToDirectory(const Model& model, const std::string& directory,
                                                     bool overwriteScripts, bool overwriteModelAndTextures,
                                                     bool exportTextures);

/// Sets model.name and derived exportSettings identity fields.
void applyModelIdentity(Model& model, const std::string& displayName);

bool pathExists(const std::string& path);
bool samePathLexically(const std::string& a, const std::string& b);

} // namespace rme::cli
