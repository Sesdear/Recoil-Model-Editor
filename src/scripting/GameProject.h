#pragma once

#include "core/Model.h"
#include "core/Result.h"
#include "scripting/ScriptTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace rme {

/// Detected layout/casing of a target Recoil game project. Existing top-level
/// directories are matched case-insensitively and reused; missing ones use
/// default lowercase Recoil conventions. Loader files are only inspected and
/// never modified by the exporter.
struct GameProjectLayout {
    std::string root;
    bool rootExists = false;
    bool looksLikeGameProject = false;
    std::string unitsDir = "units";
    std::string scriptsDir = "scripts";
    std::string weaponsDir = "weapons";
    std::string featuresDir = "features";
    std::string objectsDir = "objects3d";
    std::string texturesDir = "unittextures";
    std::vector<std::string> loaderFiles; // relative paths, read-only
    std::vector<Diagnostic> diagnostics;
};

Result<GameProjectLayout> detectGameProjectLayout(const std::string& targetDirectory,
                                                   const Model& model);

/// Maps a canonical path ("units/...", "scripts/...", "weapons/...",
/// "features/...", "objects3d/...", "unittextures/...") to the detected
/// layout casing/directories. Other paths are returned normalized unchanged.
std::string mapCanonicalToGamePath(const GameProjectLayout& layout,
                                   const std::string& canonicalPath);

struct UnitExportOptions {
    std::string unitName;
    std::string internalId;
    std::string targetDirectory;
    bool exportModel = true;
    bool exportTextures = true;
    bool exportScripts = true;
    bool createDirectories = true;
    bool backupOverwritten = true;
    /// Must be true (explicit user confirmation) to overwrite differing
    /// existing files during applyUnitExportPlan().
    bool overwriteExisting = false;
    /// Generate missing required script categories in the plan.
    bool generateMissingScripts = true;
    /// Empty means all applicable categories.
    std::vector<ScriptFileKind> categories;
    /// Empty means all workspace script files; otherwise restrict to these
    /// canonical workspace paths.
    std::vector<std::string> scriptPaths;
};

struct PlannedGameFile {
    std::string canonicalPath; // canonical/workspace path
    std::string relativePath;  // mapped path inside target game directory
    std::string source;        // "script", "model", "texture"
    ScriptFileKind kind = ScriptFileKind::Other;
    bool text = false;
    std::vector<uint8_t> bytes;
    std::string oldText;
    std::string newText;
    bool exists = false;
    bool changed = false;
    bool directoriesNeeded = false;
    bool overwrittenByMerge = false; // script content updated from merge/protection
};

struct UnitExportPlan {
    GameProjectLayout layout;
    std::vector<PlannedGameFile> files;
    std::vector<std::string> directoriesToCreate;
    std::vector<Diagnostic> diagnostics;
    bool needsOverwriteConfirmation = false;
    bool hasErrors = false;
};

struct UnitExportApplyResult {
    std::vector<std::string> filesWritten; // relative to target game root
    std::vector<std::string> backupFiles;  // relative to target game root
    std::vector<std::string> directoriesCreated;
    std::vector<Diagnostic> diagnostics;
};

/// Builds the complete unit package plan without writing anything:
/// model S3O, textures and Lua scripts (workspace files + missing applicable
/// categories) mapped into the detected target game structure. Existing files
/// are compared to produce diff previews; game loaders are never modified.
Result<UnitExportPlan> buildUnitExportPlan(const Model& model,
                                           const ScriptingState& scripting,
                                           const UnitExportOptions& options);

/// Applies a previously built plan. Preflights all overwrite/create-directory
/// restrictions before writing; refuses to write partially. Creates backups
/// of overwritten files under <gameRoot>/.rme_backups/<timestamp>/ when
/// options.backupOverwritten is enabled. Never modifies loader files.
Result<UnitExportApplyResult> applyUnitExportPlan(const UnitExportPlan& plan,
                                                  const UnitExportOptions& options);

/// Human-readable plan/diff preview (file list + unified diff for text files).
std::string formatUnitExportPlanPreview(const UnitExportPlan& plan);

} // namespace rme
