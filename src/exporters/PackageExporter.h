#pragma once

#include "core/Model.h"
#include "core/Result.h"

#include <string>
#include <vector>

namespace rme {

struct PackageExportOptions {
    std::string outputDirectory;
    /// Existing Lua scripts must never be overwritten unless this is true.
    /// The GUI asks the user explicitly and passes the decision here; the CLI
    /// requires --force-scripts.
    bool overwriteExistingScripts = false;
    bool overwriteModelAndTextures = true;
    /// Write units/<unit>.lua, scripts/<unit>.lua and
    /// scripts/generated/<unit>_collision.lua.
    bool exportScripts = true;
    bool exportTextures = true;
    std::string teamColorTexture; // optional second texture override
};

struct PackageExportResult {
    std::vector<std::string> filesWritten;
    std::vector<Diagnostic> diagnostics;
};

/// Exports the binary S3O model and, when exportTextures is enabled, converts
/// and writes its used textures next to the model package (under the configured
/// textureDir relative to the package root). Output directories are created
/// when needed; target files are overwritten atomically.
Result<PackageExportResult> exportS3OToFile(const Model& model, const std::string& outputPath);

/// Exports a complete Recoil package: objects3d/<object>.s3o,
/// unittextures/*, units/<unit>.lua, scripts/<unit>.lua and
/// scripts/generated/<unit>_collision.lua.
Result<PackageExportResult> exportFullPackage(const Model& model, const PackageExportOptions& options);
/// Same as above using model.exportSettings (fullPackage is implied).
Result<PackageExportResult> exportFullPackage(const Model& model, const std::string& outputDirectory,
                                              bool overwriteExistingScripts = false);

} // namespace rme
