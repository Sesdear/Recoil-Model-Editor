#include "cli/Commands.h"

#include "cli/CliSupport.h"
#include "cli/OptionParser.h"

#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"
#include "core/Validation.h"
#include "optimization/Optimizer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef RME_VERSION
#define RME_VERSION "unknown"
#endif

namespace rme::cli {

namespace {

namespace fs = std::filesystem;

int usageError(const std::string& message) {
    std::cerr << "[ERROR] " << message << "\nRun 'rmodel --help' for usage.\n";
    return kExitUsage;
}

void addImportOptionSpecs(std::vector<OptionSpec>& specs) {
    specs.push_back(valueOption("scale"));
    specs.push_back(valueOption("unit"));
    specs.push_back(valueOption("axis"));
    specs.push_back(flagOption("invert-x"));
    specs.push_back(flagOption("invert-y"));
    specs.push_back(flagOption("invert-z"));
    specs.push_back(flagOption("no-triangulate"));
    specs.push_back(flagOption("recompute-normals"));
    specs.push_back(flagOption("weld"));
    specs.push_back(flagOption("merge-pieces", {"merge"}));
    specs.push_back(flagOption("no-textures"));
}

std::string compactOptionToken(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        char ch = static_cast<char>(c);
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        if (ch == '-' || ch == '_' || ch == ' ' || ch == '\t') continue;
        out.push_back(ch);
    }
    return out;
}

bool parseImportOptions(const ParsedOptions& parsed, ImportOptions& out, std::string& error) {
    out = ImportOptions{};
    if (parsed.has("scale")) {
        const std::string& raw = parsed.values("scale").front();
        float value = 0.0f;
        if (!parseFloatStrict(raw, value) || !(value > 0.0f)) {
            error = "Invalid value for --scale: '" + raw + "' (expected a positive finite number)";
            return false;
        }
        out.scale = value;
    }
    if (parsed.has("unit")) {
        const std::string& raw = parsed.values("unit").front();
        const std::string key = compactOptionToken(raw);
        if (key == "model" || key == "modelunits" || key == "units" || key == "none") {
            out.unit = ImportOptions::LengthUnit::ModelUnits;
        } else if (key == "m" || key == "meter" || key == "meters") {
            out.unit = ImportOptions::LengthUnit::Meters;
        } else if (key == "cm" || key == "centimeter" || key == "centimeters") {
            out.unit = ImportOptions::LengthUnit::Centimeters;
        } else if (key == "mm" || key == "millimeter" || key == "millimeters") {
            out.unit = ImportOptions::LengthUnit::Millimeters;
        } else if (key == "in" || key == "inch" || key == "inches") {
            out.unit = ImportOptions::LengthUnit::Inches;
        } else if (key == "ft" || key == "foot" || key == "feet") {
            out.unit = ImportOptions::LengthUnit::Feet;
        } else {
            error = "Invalid value for --unit: '" + raw +
                    "' (expected model, meters, centimeters, millimeters, inches, or feet)";
            return false;
        }
    }
    if (parsed.has("axis")) {
        const std::string& raw = parsed.values("axis").front();
        const std::string key = compactOptionToken(raw);
        if (key == "none") {
            out.axisConversion = ImportOptions::AxisConversion::None;
        } else if (key == "zuptoyup" || key == "zup2yup") {
            out.axisConversion = ImportOptions::AxisConversion::ZUpToYUp;
        } else if (key == "yuptozup" || key == "yup2zup") {
            out.axisConversion = ImportOptions::AxisConversion::YUpToZUp;
        } else {
            error = "Invalid value for --axis: '" + raw + "' (expected none, z-up-to-y-up, or y-up-to-z-up)";
            return false;
        }
    }
    out.invertX = parsed.has("invert-x");
    out.invertY = parsed.has("invert-y");
    out.invertZ = parsed.has("invert-z");
    out.triangulate = !parsed.has("no-triangulate");
    out.recomputeNormals = parsed.has("recompute-normals");
    out.weldVertices = parsed.has("weld");
    out.mergePieces = parsed.has("merge-pieces");
    out.loadTextures = !parsed.has("no-textures");
    return true;
}

std::string axisName(Axis axis) {
    switch (axis) {
        case Axis::X: return "X";
        case Axis::Y: return "Y";
        case Axis::Z: return "Z";
    }
    return "Y";
}

std::string materialDisplayName(const Model& model, int materialIndex) {
    if (materialIndex < 0) return "(none)";
    if (static_cast<size_t>(materialIndex) >= model.materials.size()) {
        return "<missing #" + std::to_string(materialIndex) + ">";
    }
    const std::string& name = model.materials[materialIndex].name;
    return name.empty() ? "(unnamed)" : name;
}

std::string severityName(Severity severity) {
    switch (severity) {
        case Severity::Error: return "error";
        case Severity::Warning: return "warning";
        case Severity::Info: return "info";
    }
    return "info";
}

void writeVec3Json(JsonWriter& writer, const Vec3& value) {
    writer.beginArray();
    writer.valueFloat(value.x);
    writer.valueFloat(value.y);
    writer.valueFloat(value.z);
    writer.endArray();
}

void writeCollisionJson(JsonWriter& writer, const CollisionVolume& volume) {
    writer.beginObject();
    writer.key("type");
    writer.valueString(collisionTypeDisplayName(volume));
    writer.key("enabled");
    writer.valueBool(volume.enabled());
    writer.key("scales");
    writeVec3Json(writer, volume.scales);
    writer.key("offsets");
    writeVec3Json(writer, volume.offsets);
    writer.key("axis");
    writer.valueString(axisName(volume.axis));
    writer.endObject();
}

void writeCollisionHuman(std::ostream& os, const CollisionVolume& volume) {
    os << collisionTypeDisplayName(volume) << " scales=" << formatVec3(volume.scales, 4)
       << " offsets=" << formatVec3(volume.offsets, 4) << " axis=" << axisName(volume.axis);
}

void writeValidationIssueJson(JsonWriter& writer, const ValidationIssue& issue) {
    writer.beginObject();
    writer.key("severity");
    writer.valueString(severityName(issue.severity));
    writer.key("code");
    writer.valueString(issue.code);
    writer.key("message");
    writer.valueString(issue.message);
    writer.key("piece");
    if (issue.piece == kInvalidPiece) {
        writer.valueNull();
    } else {
        writer.valueInt(issue.piece);
    }
    writer.endObject();
}

struct ValidationCounts {
    size_t errors = 0;
    size_t warnings = 0;
    size_t infos = 0;
};

ValidationCounts countValidationIssues(const std::vector<ValidationIssue>& issues) {
    ValidationCounts counts;
    for (const auto& issue : issues) {
        switch (issue.severity) {
            case Severity::Error: ++counts.errors; break;
            case Severity::Warning: ++counts.warnings; break;
            case Severity::Info: ++counts.infos; break;
        }
    }
    return counts;
}

void writePieceJson(JsonWriter& writer, const Model& model, PieceId id, std::set<PieceId>& visited) {
    const Piece* piece = model.findPiece(id);
    if (!piece) {
        writer.beginObject();
        writer.key("id");
        writer.valueInt(id);
        writer.key("name");
        writer.valueString("(missing)");
        writer.key("missing");
        writer.valueBool(true);
        writer.endObject();
        return;
    }
    if (!visited.insert(id).second) {
        writer.beginObject();
        writer.key("id");
        writer.valueInt(piece->id);
        writer.key("name");
        writer.valueString(piece->name);
        writer.key("cycle");
        writer.valueBool(true);
        writer.endObject();
        return;
    }

    writer.beginObject();
    writer.key("id");
    writer.valueInt(piece->id);
    writer.key("name");
    writer.valueString(piece->name);
    writer.key("parent");
    if (piece->parent == kInvalidPiece) {
        writer.valueNull();
    } else {
        writer.valueInt(piece->parent);
    }
    writer.key("vertices");
    writer.valueSize(piece->mesh.vertices.size());
    writer.key("triangles");
    writer.valueSize(piece->mesh.triangleCount());
    writer.key("offset");
    writeVec3Json(writer, piece->transform.position);
    writer.key("material");
    if (piece->material >= 0 && static_cast<size_t>(piece->material) < model.materials.size()) {
        writer.valueString(model.materials[piece->material].name);
    } else {
        writer.valueNull();
    }
    writer.key("materialIndex");
    writer.valueInt(piece->material);
    writer.key("collision");
    writeCollisionJson(writer, piece->collision);
    writer.key("visible");
    writer.valueBool(piece->visible);
    writer.key("locked");
    writer.valueBool(piece->locked);
    writer.key("marker");
    writer.valueBool(piece->marker);
    writer.key("children");
    writer.beginArray();
    for (PieceId child : piece->children) {
        writePieceJson(writer, model, child, visited);
    }
    writer.endArray();
    writer.endObject();
}

void printPieceHuman(std::ostream& os, const Model& model, PieceId id, int depth,
                     std::set<PieceId>& visited, bool unreachableTag) {
    const std::string indent(static_cast<size_t>(depth) * 2, ' ');
    const Piece* piece = model.findPiece(id);
    if (!piece) {
        os << indent << "(missing piece id " << id << ")\n";
        return;
    }
    if (!visited.insert(id).second) {
        os << indent << piece->name << " [cycle]\n";
        return;
    }
    os << indent << piece->name;
    if (piece->id == kRootPieceId) os << " [root]";
    if (unreachableTag) os << " [unreachable]";
    os << " id=" << piece->id << " verts=" << piece->mesh.vertices.size()
       << " tris=" << piece->mesh.triangleCount() << " offset=" << formatVec3(piece->transform.position, 4)
       << " material=" << materialDisplayName(model, piece->material)
       << " collision=" << collisionTypeDisplayName(piece->collision);
    if (!piece->visible) os << " hidden";
    if (piece->locked) os << " locked";
    if (piece->marker) os << " marker";
    os << '\n';
    for (PieceId child : piece->children) {
        printPieceHuman(os, model, child, depth + 1, visited, false);
    }
}

void printOptimizationReport(const OptimizationReport& report, std::ostream& os) {
    os << "Optimization report:\n";
    os << "  Pieces: " << report.piecesBefore << " -> " << report.piecesAfter << "\n";
    os << "  Vertices: " << report.verticesBefore << " -> " << report.verticesAfter << "\n";
    os << "  Triangles: " << report.trianglesBefore << " -> " << report.trianglesAfter << "\n";
    os << "  Degenerate triangles removed: " << report.degenerateTrianglesRemoved << "\n";
    os << "  Textures optimized: " << report.texturesOptimized << "\n";
    os << "  Textures removed: " << report.texturesRemoved << "\n";
}

void printLodReport(const ModelStats& before, const ModelStats& after, float targetRatio,
                    const std::string& lodPath, std::ostream& os) {
    const double actualRatio =
        before.triangles > 0 ? static_cast<double>(after.triangles) / static_cast<double>(before.triangles) : 0.0;
    os << "LOD simplified copy: " << lodPath << "\n";
    os << "  Target ratio: " << formatFloat(targetRatio, 4) << "\n";
    os << "  Pieces: " << before.pieces << " -> " << after.pieces << "\n";
    os << "  Vertices: " << before.vertices << " -> " << after.vertices << "\n";
    os << "  Triangles: " << before.triangles << " -> " << after.triangles << " (actual ratio "
       << formatFloat(static_cast<float>(actualRatio), 4) << ")\n";
}

bool pathIsWithin(const fs::path& path, const fs::path& base) {
    const fs::path rel = path.lexically_relative(base);
    if (rel.empty()) return false;
    if (rel == fs::path(".")) return true;
    return rel.begin()->string() != "..";
}

fs::path absoluteNormalized(const fs::path& path) {
    std::error_code ec;
    fs::path result = fs::weakly_canonical(path, ec);
    if (!ec && !result.empty()) return result;
    ec.clear();
    result = fs::absolute(path, ec);
    if (!ec && !result.empty()) return result.lexically_normal();
    return path.lexically_normal();
}

} // namespace

// ---------------------------------------------------------------------------
// Global help / version
// ---------------------------------------------------------------------------

bool isCommandName(const std::string& name) {
    return name == "convert" || name == "package" || name == "info" || name == "validate" ||
           name == "optimize" || name == "batch";
}

bool printVersion(std::ostream& os) {
    os << "rmodel " << RME_VERSION << "\n";
    return true;
}

void printMainHelp(std::ostream& os) {
    os << R"(rmodel - Recoil Model Editor command-line tool

Usage:
  rmodel <command> [arguments] [options]
  rmodel --help
  rmodel --version

Commands:
  convert <input> <output>       Convert/import a model; target is selected by output extension
                                 (.s3o, .rmodel) or --package <dir>.
  package <input> <output-dir>   Export a complete Recoil package (S3O, textures, Lua scripts).
  info <file>                    Show model metadata, piece tree, stats and validation summary.
  validate <file>                Validate a model and report issues.
  optimize <input> [output]      Optimize a model and optionally save a simplified LOD copy.
  batch <input-dir> <output-dir> Convert all supported models recursively (default target .s3o).

Input formats:
  .s3o, .rmodel, .obj, .fbx, .stl, .gltf, .glb, .dae (case-insensitive extensions)

Global options:
  -h, --help                     Show this help; '<command> --help' shows command help.
  -V, --version                  Show version information.

Exit codes:
  0  Success
  1  Runtime, conversion, or validation failure
  2  Invalid command-line usage

Run 'rmodel <command> --help' for command-specific options.
)";
}

bool printCommandHelp(const std::string& command, std::ostream& os) {
    if (command == "convert") {
        os << R"(Usage:
  rmodel convert <input> <output> [options]
  rmodel convert <input> [<output>] --package <dir> [options]

Imports <input> (.s3o, .rmodel, .obj, .fbx, .stl, .gltf, .glb, .dae) and exports:
  <output> ending in .s3o     Binary S3O file (exportS3OToFile)
  <output> ending in .rmodel  Recoil project file with embedded textures
  --package <dir>, -p <dir>   Full Recoil package (S3O, textures, Lua scripts)

Output files ending in .lua are rejected; Lua files are generated by --package.
The model name defaults to the output stem (input stem when --package has no output);
exportSettings.unitName is sanitized to lower-case letters/digits/underscores and
objectName is set to <unitName>.s3o. Existing outputs are not replaced unless
--overwrite is given. With --package, <output> is optional and only used as the
default name source.

Import options:
  --scale <factor>         Additional uniform scale (positive finite number)
  --unit <unit>            model|meters|centimeters|millimeters|inches|feet
  --axis <conversion>      none|z-up-to-y-up|y-up-to-z-up
  --invert-x               Mirror the X axis
  --invert-y               Mirror the Y axis
  --invert-z               Mirror the Z axis
  --no-triangulate         Reject non-triangular polygons instead of triangulating
  --recompute-normals      Recompute smooth vertex normals
  --weld                   Weld identical vertices within each mesh
  --merge-pieces           Merge geometry per material under the root
  --no-textures            Do not load/embed textures (also disables package textures)

Export options:
  --name <name>            Override model/unit name (alias: --unit-name)
  --side <side>            Set UnitDef side (e.g. ARM, CORE)
  --overwrite              Replace existing output files (and package model/textures)
  --force-scripts          Allow replacing existing Lua scripts in a package
  -h, --help               Show this help

Exit codes: 0 success, 1 runtime error, 2 usage error.
)";
        return true;
    }
    if (command == "package") {
        os << R"(Usage:
  rmodel package <input> <output-dir> [options]

Imports <input> (.s3o, .rmodel, .obj, .fbx, .stl, .gltf, .glb, .dae) and exports a
complete Recoil package to <output-dir> (objects3d/<unit>.s3o, unittextures/*,
units/<unit>.lua, scripts/<unit>.lua, scripts/generated/<unit>_collision.lua).
The default model/unit name comes from the input stem; exportSettings.unitName is
sanitized to lower-case letters/digits/underscores.

Import options:
  --scale <factor>         Additional uniform scale (positive finite number)
  --unit <unit>            model|meters|centimeters|millimeters|inches|feet
  --axis <conversion>      none|z-up-to-y-up|y-up-to-z-up
  --invert-x               Mirror the X axis
  --invert-y               Mirror the Y axis
  --invert-z               Mirror the Z axis
  --no-triangulate         Reject non-triangular polygons instead of triangulating
  --recompute-normals      Recompute smooth vertex normals
  --weld                   Weld identical vertices within each mesh
  --merge-pieces           Merge geometry per material under the root
  --no-textures            Do not load textures and disable package texture export

Package options:
  --name <name>            Override model/unit name (alias: --unit-name)
  --side <side>            Set UnitDef side (e.g. ARM, CORE)
  --overwrite              Allow replacing existing package model/texture files
  --force-scripts          Allow replacing existing Lua scripts
  -h, --help               Show this help

Exit codes: 0 success, 1 runtime error, 2 usage error.
)";
        return true;
    }
    if (command == "info") {
        os << R"(Usage:
  rmodel info <file> [options]

Loads .s3o, .rmodel or any importable model and prints the model name, format,
S3O metadata (radius, height, mid, autoFit, textures), piece tree with vertex and
triangle counts/offsets/materials/collision, statistics, collision and selection
settings, materials, textures, animations and a validation summary.
Import warnings and informational diagnostics are printed to stderr.

Options:
  --json       Print machine-readable JSON to stdout
  -h, --help   Show this help

Exit codes: 0 success, 1 failed to load the model, 2 usage error.
)";
        return true;
    }
    if (command == "validate") {
        os << R"(Usage:
  rmodel validate <file> [options]

Loads and validates a model: runs validateModel, S3O export compatibility checks,
and reports import diagnostics. Issues are printed to stdout; loading failures are
printed to stderr.

Options:
  --strict     Treat warnings as failures (exit code 1)
  --json       Print machine-readable JSON to stdout
  -h, --help   Show this help

Exit codes:
  0  No errors (warnings allowed unless --strict)
  1  Validation errors, warnings with --strict, or failed load
  2  Usage error
)";
        return true;
    }
    if (command == "optimize") {
        os << R"(Usage:
  rmodel optimize <input> [output] [options]

Imports <input> (.s3o, .rmodel, .obj, .fbx, .stl, .gltf, .glb, .dae), optimizes it
and saves the result to <output> (.s3o or .rmodel). If <output> is omitted, the
input is overwritten in place; this is only allowed for .s3o and .rmodel inputs,
other formats require an explicit output. Existing outputs are not replaced unless
--overwrite is given (in-place optimization of <input> is always allowed).

Optimization options:
  --no-weld                 Disable vertex welding
  --no-degenerate           Keep degenerate triangles
  --no-unused               Keep unused vertices
  --no-reorder              Do not rebuild/reorder index buffers
  --recompute-normals       Recompute smooth vertex normals
  --merge                   Merge compatible sibling meshes (aliases: --merge-compatible, --merge-pieces)
  --optimize-textures       Downscale textures to --max-texture-size (alias: --textures [max-size])
  --textures [max-size]     Enable texture optimization; optional size overrides max size
  --max-texture-size <N>    Maximum texture dimension (1-65536; default 1024; also enables
                            texture optimization)
  --remove-unused-textures  Remove textures not referenced by materials
  --lod <ratio> <path>      Also save a simplified copy via makeSimplifiedCopy with 0 < ratio < 1;
                            <path> must end in .s3o or .rmodel and differ from input/output
  --overwrite               Replace existing output/LOD files
  -h, --help                Show this help

The optimization report (piece/vertex/triangle counts, degenerate triangles,
textures) and LOD ratio statistics are printed to stdout. Diagnostics go to stderr.

Exit codes: 0 success, 1 runtime error, 2 usage error.
)";
        return true;
    }
    if (command == "batch") {
        os << R"(Usage:
  rmodel batch <input-dir> <output-dir> [options]

Recursively finds supported models under <input-dir> (deterministic sorted order),
imports them and writes each to <output-dir> preserving relative paths. Output names
are <stem>.s3o (default) or <stem>.rmodel with --format. An output directory nested
inside <input-dir> is skipped while scanning. Unsupported files count as skipped.
One failed file does not stop the batch; failures are logged with their path and the
command exits with code 1 if any file failed.

Options:
  --format <s3o|rmodel>    Output format (default: s3o)
  --overwrite              Replace existing output files; otherwise they are skipped
  --scale <factor>         Additional uniform scale (positive finite number)
  --unit <unit>            model|meters|centimeters|millimeters|inches|feet
  --axis <conversion>      none|z-up-to-y-up|y-up-to-z-up
  --invert-x               Mirror the X axis
  --invert-y               Mirror the Y axis
  --invert-z               Mirror the Z axis
  --no-triangulate         Reject non-triangular polygons instead of triangulating
  --recompute-normals      Recompute smooth vertex normals
  --weld                   Weld identical vertices within each mesh
  --merge-pieces           Merge geometry per material under the root
  --no-textures            Do not load/embed textures
  -h, --help               Show this help

A summary (converted/skipped/failed) is printed to stdout; logs go to stderr.
Exit codes: 0 when no file failed, 1 if any file failed, 2 usage error.
)";
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// convert
// ---------------------------------------------------------------------------

int runConvert(const std::vector<std::string>& args, size_t start) {
    std::vector<OptionSpec> specs = {
        valueOption("name", 1, {"unit-name"}),
        valueOption("side"),
        valueOption("package", 1, {"-p"}),
        flagOption("force-scripts"),
        flagOption("overwrite"),
        flagOption("help", {"-h"}),
    };
    addImportOptionSpecs(specs);

    ParsedOptions parsed;
    std::string error;
    if (!parseOptions(args, start, specs, parsed, error)) return usageError(error);
    if (parsed.has("help")) {
        printCommandHelp("convert", std::cout);
        return kExitOk;
    }

    const bool packageMode = parsed.has("package");
    const auto& pos = parsed.positionals();
    if (packageMode) {
        if (pos.empty() || pos.size() > 2) {
            return usageError("convert --package expects <input> and optional [<output>]");
        }
    } else if (pos.size() != 2) {
        return usageError("convert expects <input> and <output>");
    }

    const std::string input = pos[0];
    const std::string output = pos.size() >= 2 ? pos[1] : std::string();
    if (!output.empty() && isLuaPath(output)) {
        return usageError(
            "Output file ending in .lua is not supported; Lua files are generated inside a package "
            "(use --package <dir> or 'rmodel package')");
    }

    std::string packageDir;
    std::optional<ExportFormat> targetFormat;
    if (packageMode) {
        packageDir = parsed.values("package").front();
        if (packageDir.empty()) return usageError("Option '--package' requires a non-empty output directory");
    } else {
        targetFormat = exportFormatFromPath(output);
        if (!targetFormat) {
            const std::string ext = lowerExtension(output);
            return usageError("Unsupported output format '" + (ext.empty() ? std::string("(no extension)") : ext) +
                              "' for '" + output + "' (expected .s3o, .rmodel, or --package <dir>)");
        }
    }

    ImportOptions importOptions;
    if (!parseImportOptions(parsed, importOptions, error)) return usageError(error);

    std::string explicitName;
    if (parsed.has("name")) {
        explicitName = parsed.values("name").front();
        if (explicitName.empty()) return usageError("Option '--name' requires a non-empty value");
    }
    std::string side;
    if (parsed.has("side")) {
        side = parsed.values("side").front();
        if (side.empty()) return usageError("Option '--side' requires a non-empty value");
    }
    const bool overwrite = parsed.has("overwrite");
    const bool forceScripts = parsed.has("force-scripts");

    std::string baseName;
    if (!explicitName.empty()) {
        baseName = explicitName;
    } else {
        if (!output.empty()) baseName = pathStem(output);
        if (baseName.empty()) baseName = pathStem(input);
        if (baseName.empty()) baseName = "unit";
    }

    if (!packageMode && pathExists(output) && !overwrite) {
        std::cerr << "[ERROR] Output already exists: " << output << " (use --overwrite to replace)\n";
        return kExitFailure;
    }

    auto loadedResult = loadModelFile(input, importOptions, false);
    printDiagnostics(loadedResult.diagnostics, std::cerr);
    if (!loadedResult.ok()) return kExitFailure;

    Model model = std::move(loadedResult.value->model);
    applyModelIdentity(model, baseName);
    if (!side.empty()) model.exportSettings.side = side;

    if (packageMode) {
        auto exported = exportPackageToDirectory(model, packageDir, forceScripts, overwrite,
                                                 !parsed.has("no-textures"));
        printDiagnostics(exported.diagnostics, std::cerr);
        if (!exported.ok()) return kExitFailure;
        for (const auto& file : exported->filesWritten) {
            std::cerr << "[INFO] Wrote " << (fs::path(packageDir) / file).lexically_normal().string() << '\n';
        }
        return kExitOk;
    }

    auto saved = saveModelToFile(model, *targetFormat, output);
    printDiagnostics(saved.diagnostics, std::cerr);
    if (!saved.ok()) return kExitFailure;
    for (const auto& file : saved->filesWritten) std::cerr << "[INFO] Wrote " << file << '\n';
    return kExitOk;
}

// ---------------------------------------------------------------------------
// package
// ---------------------------------------------------------------------------

int runPackage(const std::vector<std::string>& args, size_t start) {
    std::vector<OptionSpec> specs = {
        valueOption("name", 1, {"unit-name"}),
        valueOption("side"),
        flagOption("force-scripts"),
        flagOption("overwrite"),
        flagOption("help", {"-h"}),
    };
    addImportOptionSpecs(specs);

    ParsedOptions parsed;
    std::string error;
    if (!parseOptions(args, start, specs, parsed, error)) return usageError(error);
    if (parsed.has("help")) {
        printCommandHelp("package", std::cout);
        return kExitOk;
    }
    const auto& pos = parsed.positionals();
    if (pos.size() != 2) return usageError("package expects <input> and <output-dir>");
    const std::string input = pos[0];
    const std::string outputDir = pos[1];
    if (outputDir.empty()) return usageError("Output directory must not be empty");

    ImportOptions importOptions;
    if (!parseImportOptions(parsed, importOptions, error)) return usageError(error);

    std::string baseName;
    if (parsed.has("name")) {
        baseName = parsed.values("name").front();
        if (baseName.empty()) return usageError("Option '--name' requires a non-empty value");
    } else {
        baseName = pathStem(input);
        if (baseName.empty()) baseName = "unit";
    }
    std::string side;
    if (parsed.has("side")) {
        side = parsed.values("side").front();
        if (side.empty()) return usageError("Option '--side' requires a non-empty value");
    }

    const bool overwrite = parsed.has("overwrite");
    const bool forceScripts = parsed.has("force-scripts");

    auto loadedResult = loadModelFile(input, importOptions, false);
    printDiagnostics(loadedResult.diagnostics, std::cerr);
    if (!loadedResult.ok()) return kExitFailure;

    Model model = std::move(loadedResult.value->model);
    applyModelIdentity(model, baseName);
    if (!side.empty()) model.exportSettings.side = side;

    auto exported = exportPackageToDirectory(model, outputDir, forceScripts, overwrite,
                                             !parsed.has("no-textures"));
    printDiagnostics(exported.diagnostics, std::cerr);
    if (!exported.ok()) return kExitFailure;

    std::cout << "Package exported to " << outputDir << " (" << exported->filesWritten.size()
              << " file(s)):\n";
    for (const auto& file : exported->filesWritten) {
        std::cout << "  " << (fs::path(outputDir) / file).lexically_normal().string() << '\n';
    }
    return kExitOk;
}

// ---------------------------------------------------------------------------
// info
// ---------------------------------------------------------------------------

int runInfo(const std::vector<std::string>& args, size_t start) {
    std::vector<OptionSpec> specs = {
        flagOption("json"),
        flagOption("help", {"-h"}),
    };
    ParsedOptions parsed;
    std::string error;
    if (!parseOptions(args, start, specs, parsed, error)) return usageError(error);
    if (parsed.has("help")) {
        printCommandHelp("info", std::cout);
        return kExitOk;
    }
    const auto& pos = parsed.positionals();
    if (pos.size() != 1) return usageError("info expects exactly one <file> argument");

    const bool json = parsed.has("json");
    const std::string& file = pos[0];
    auto loadedResult = loadModelFile(file, ImportOptions{}, true);
    if (!loadedResult.ok()) {
        if (json) {
            JsonWriter writer;
            writer.beginObject();
            writer.key("file");
            writer.valueString(file);
            writer.key("ok");
            writer.valueBool(false);
            writer.key("error");
            writer.valueString(firstErrorMessage(loadedResult.diagnostics, "Failed to load model"));
            writer.endObject();
            std::cout << writer.str() << '\n';
        }
        printDiagnostics(loadedResult.diagnostics, std::cerr);
        return kExitFailure;
    }
    printDiagnostics(loadedResult.diagnostics, std::cerr);

    const Model& model = loadedResult->model;
    const ModelStats stats = computeStats(model);
    const std::vector<ValidationIssue> issues = validateModel(model);
    const ValidationCounts counts = countValidationIssues(issues);

    float radius = model.s3o.radius;
    float height = model.s3o.height;
    Vec3 mid = model.s3o.mid;
    std::string texture1 = model.texture1;
    std::string texture2 = model.texture2;
    std::optional<int32_t> s3oVersion;
    if (loadedResult->rawS3O) {
        const RawS3OHeader& raw = *loadedResult->rawS3O;
        s3oVersion = raw.version;
        radius = raw.radius;
        height = raw.height;
        mid = raw.mid;
        texture1 = raw.texture1;
        texture2 = raw.texture2;
    }

    if (json) {
        JsonWriter writer;
        writer.beginObject();
        writer.key("file");
        writer.valueString(file);
        writer.key("name");
        writer.valueString(model.name);
        writer.key("format");
        writer.valueString(loadedResult->format);
        writer.key("sourceFormat");
        writer.valueString(model.sourceFormat);

        writer.key("s3o");
        writer.beginObject();
        writer.key("version");
        if (s3oVersion) {
            writer.valueInt(*s3oVersion);
        } else {
            writer.valueNull();
        }
        writer.key("radius");
        writer.valueFloat(radius);
        writer.key("height");
        writer.valueFloat(height);
        writer.key("mid");
        writeVec3Json(writer, mid);
        writer.key("autoFit");
        writer.valueBool(model.s3o.autoFit);
        writer.key("manualBounds");
        writer.valueBool(model.s3o.manualBounds);
        writer.key("texture1");
        writer.valueString(texture1);
        writer.key("texture2");
        writer.valueString(texture2);
        writer.endObject();

        writer.key("stats");
        writer.beginObject();
        writer.key("pieces");
        writer.valueSize(stats.pieces);
        writer.key("meshPieces");
        writer.valueSize(stats.meshPieces);
        writer.key("markerPieces");
        writer.valueSize(stats.markerPieces);
        writer.key("hiddenPieces");
        writer.valueSize(stats.hiddenPieces);
        writer.key("vertices");
        writer.valueSize(stats.vertices);
        writer.key("triangles");
        writer.valueSize(stats.triangles);
        writer.key("materials");
        writer.valueSize(stats.materials);
        writer.key("textures");
        writer.valueSize(stats.textures);
        writer.key("animations");
        writer.valueSize(stats.animations);
        writer.key("keyframes");
        writer.valueSize(stats.keyframes);
        writer.key("estimatedS3OBytes");
        writer.valueSize(stats.estimatedS3OBytes);
        writer.key("estimatedMemoryBytes");
        writer.valueSize(stats.estimatedMemoryBytes);
        writer.endObject();

        writer.key("pieces");
        writer.beginArray();
        std::set<PieceId> visited;
        if (model.findPiece(kRootPieceId)) writePieceJson(writer, model, kRootPieceId, visited);
        for (const auto& piece : model.pieces) {
            if (!visited.count(piece.id)) writePieceJson(writer, model, piece.id, visited);
        }
        writer.endArray();

        writer.key("materials");
        writer.beginArray();
        for (const auto& material : model.materials) {
            writer.beginObject();
            writer.key("name");
            writer.valueString(material.name);
            writer.key("colorTexture");
            writer.valueString(material.colorTexture);
            writer.key("otherTexture");
            writer.valueString(material.otherTexture);
            writer.key("diffuse");
            writeVec3Json(writer, material.diffuse);
            writer.key("specular");
            writeVec3Json(writer, material.specular);
            writer.key("shininess");
            writer.valueFloat(material.shininess);
            writer.key("opacity");
            writer.valueFloat(material.opacity);
            writer.endObject();
        }
        writer.endArray();

        writer.key("textures");
        writer.beginArray();
        for (const auto& texture : model.textures) {
            writer.beginObject();
            writer.key("name");
            writer.valueString(texture.name);
            writer.key("originalPath");
            writer.valueString(texture.originalPath);
            writer.key("format");
            writer.valueString(texture.format);
            writer.key("width");
            writer.valueSize(texture.width);
            writer.key("height");
            writer.valueSize(texture.height);
            writer.key("bytes");
            writer.valueSize(texture.data.size());
            writer.endObject();
        }
        writer.endArray();

        writer.key("collision");
        writer.beginObject();
        writer.key("unit");
        writeCollisionJson(writer, model.unitCollision);
        writer.key("selection");
        writeCollisionJson(writer, model.selectionCollision);
        writer.key("usePieceCollisionVolumes");
        writer.valueBool(model.usePieceCollisionVolumes);
        writer.key("usePieceSelectionVolumes");
        writer.valueBool(model.usePieceSelectionVolumes);
        writer.endObject();

        writer.key("exportSettings");
        writer.beginObject();
        writer.key("unitName");
        writer.valueString(model.exportSettings.unitName);
        writer.key("side");
        writer.valueString(model.exportSettings.side);
        writer.key("objectName");
        writer.valueString(model.exportSettings.objectName);
        writer.key("scriptName");
        writer.valueString(model.exportSettings.scriptName);
        writer.endObject();

        writer.key("animations");
        writer.beginArray();
        for (const auto& animation : model.animations) {
            size_t keyframes = 0;
            for (const auto& track : animation.tracks) keyframes += track.keyframes.size();
            writer.beginObject();
            writer.key("name");
            writer.valueString(animation.name);
            writer.key("duration");
            writer.valueDouble(animation.duration);
            writer.key("loop");
            writer.valueBool(animation.loop);
            writer.key("tracks");
            writer.valueSize(animation.tracks.size());
            writer.key("keyframes");
            writer.valueSize(keyframes);
            writer.endObject();
        }
        writer.endArray();

        writer.key("validation");
        writer.beginObject();
        writer.key("ok");
        writer.valueBool(counts.errors == 0);
        writer.key("errors");
        writer.valueSize(counts.errors);
        writer.key("warnings");
        writer.valueSize(counts.warnings);
        writer.key("infos");
        writer.valueSize(counts.infos);
        writer.key("issues");
        writer.beginArray();
        for (const auto& issue : issues) writeValidationIssueJson(writer, issue);
        writer.endArray();
        writer.endObject();

        writer.endObject();
        std::cout << writer.str() << '\n';
        return kExitOk;
    }

    std::ostream& os = std::cout;
    os << "Model: " << model.name << "\n";
    os << "File: " << file << "\n";
    os << "Format: " << loadedResult->format << "\n";
    if (!model.sourceFormat.empty()) os << "Source format: " << model.sourceFormat << "\n";

    os << "S3O metadata:\n";
    if (s3oVersion) os << "  Version: " << *s3oVersion << "\n";
    os << "  Radius: " << formatFloat(radius, 6) << "\n";
    os << "  Height: " << formatFloat(height, 6) << "\n";
    os << "  Mid: " << formatVec3(mid, 6) << "\n";
    os << "  Auto-fit: " << (model.s3o.autoFit ? "yes" : "no") << "\n";
    os << "  Texture 1: " << (texture1.empty() ? "(none)" : texture1) << "\n";
    os << "  Texture 2: " << (texture2.empty() ? "(none)" : texture2) << "\n";

    os << "Statistics:\n";
    os << "  Pieces: " << stats.pieces << " (" << stats.meshPieces << " with geometry, "
       << stats.markerPieces << " markers, " << stats.hiddenPieces << " hidden)\n";
    os << "  Vertices: " << stats.vertices << "\n";
    os << "  Triangles: " << stats.triangles << "\n";
    os << "  Materials: " << stats.materials << "\n";
    os << "  Textures: " << stats.textures << "\n";
    os << "  Animations: " << stats.animations << " (" << stats.keyframes << " keyframes)\n";
    os << "  Estimated S3O size: " << formatByteSize(stats.estimatedS3OBytes) << " ("
       << stats.estimatedS3OBytes << " bytes)\n";
    os << "  Estimated memory: " << formatByteSize(stats.estimatedMemoryBytes) << " ("
       << stats.estimatedMemoryBytes << " bytes)\n";

    os << "Piece tree:\n";
    {
        std::set<PieceId> visited;
        if (model.findPiece(kRootPieceId)) printPieceHuman(os, model, kRootPieceId, 0, visited, false);
        for (const auto& piece : model.pieces) {
            if (!visited.count(piece.id)) printPieceHuman(os, model, piece.id, 0, visited, true);
        }
        if (model.pieces.empty()) os << "  (no pieces)\n";
    }

    os << "Materials:\n";
    if (model.materials.empty()) os << "  (none)\n";
    for (size_t i = 0; i < model.materials.size(); ++i) {
        const Material& material = model.materials[i];
        os << "  [" << i << "] " << (material.name.empty() ? "(unnamed)" : material.name)
           << " diffuse=" << formatVec3(material.diffuse, 3)
           << " specular=" << formatVec3(material.specular, 3)
           << " shininess=" << formatFloat(material.shininess, 4)
           << " opacity=" << formatFloat(material.opacity, 4)
           << " colorTexture=" << (material.colorTexture.empty() ? "(none)" : material.colorTexture)
           << " otherTexture=" << (material.otherTexture.empty() ? "(none)" : material.otherTexture) << "\n";
    }

    os << "Textures:\n";
    if (model.textures.empty()) os << "  (none)\n";
    for (size_t i = 0; i < model.textures.size(); ++i) {
        const TextureAsset& texture = model.textures[i];
        os << "  [" << i << "] " << (texture.name.empty() ? "(unnamed)" : texture.name) << " "
           << texture.width << "x" << texture.height << " " << (texture.format.empty() ? "?" : texture.format)
           << " " << formatByteSize(texture.data.size());
        if (!texture.originalPath.empty()) os << " (source: " << texture.originalPath << ")";
        os << "\n";
    }

    os << "Collision / selection:\n";
    os << "  Unit collision: ";
    writeCollisionHuman(os, model.unitCollision);
    os << "\n";
    os << "  Selection volume: ";
    writeCollisionHuman(os, model.selectionCollision);
    os << "\n";
    os << "  Use piece collision volumes: " << (model.usePieceCollisionVolumes ? "yes" : "no") << "\n";
    os << "  Use piece selection volumes: " << (model.usePieceSelectionVolumes ? "yes" : "no") << "\n";

    os << "Animations:\n";
    if (model.animations.empty()) os << "  (none)\n";
    for (size_t i = 0; i < model.animations.size(); ++i) {
        const Animation& animation = model.animations[i];
        size_t keyframes = 0;
        for (const auto& track : animation.tracks) keyframes += track.keyframes.size();
        os << "  [" << i << "] " << (animation.name.empty() ? "(unnamed)" : animation.name)
           << " duration=" << formatFloat(static_cast<float>(animation.duration), 6) << "s"
           << " loop=" << (animation.loop ? "yes" : "no") << " tracks=" << animation.tracks.size()
           << " keyframes=" << keyframes << "\n";
    }

    os << "Validation:\n";
    os << "  " << counts.errors << " error(s), " << counts.warnings << " warning(s), " << counts.infos
       << " info(s) - " << (counts.errors == 0 ? "OK" : "FAILED") << "\n";
    for (const auto& issue : issues) {
        os << "  " << severityTag(issue.severity) << " " << issue.code << ": " << issue.message;
        if (issue.piece != kInvalidPiece) os << " (piece " << issue.piece << ")";
        os << "\n";
    }
    return kExitOk;
}

// ---------------------------------------------------------------------------
// validate
// ---------------------------------------------------------------------------

int runValidate(const std::vector<std::string>& args, size_t start) {
    std::vector<OptionSpec> specs = {
        flagOption("strict"),
        flagOption("json"),
        flagOption("help", {"-h"}),
    };
    ParsedOptions parsed;
    std::string error;
    if (!parseOptions(args, start, specs, parsed, error)) return usageError(error);
    if (parsed.has("help")) {
        printCommandHelp("validate", std::cout);
        return kExitOk;
    }
    const auto& pos = parsed.positionals();
    if (pos.size() != 1) return usageError("validate expects exactly one <file> argument");
    const bool strict = parsed.has("strict");
    const bool json = parsed.has("json");
    const std::string& file = pos[0];

    // S3O is validated by the strict parser; raw inspection avoids import-time
    // texture resolution warnings that are unrelated to model validity.
    const bool rawS3O = lowerExtension(file) == ".s3o";
    auto loadedResult = loadModelFile(file, ImportOptions{}, rawS3O);
    if (!loadedResult.ok()) {
        if (json) {
            JsonWriter writer;
            writer.beginObject();
            writer.key("file");
            writer.valueString(file);
            writer.key("ok");
            writer.valueBool(false);
            writer.key("error");
            writer.valueString(firstErrorMessage(loadedResult.diagnostics, "Failed to load model"));
            writer.endObject();
            std::cout << writer.str() << '\n';
        }
        printDiagnostics(loadedResult.diagnostics, std::cerr);
        return kExitFailure;
    }

    const Model& model = loadedResult->model;
    std::vector<ValidationIssue> issues = validateModel(model);
    std::set<std::string> seen;
    auto issueKey = [](Severity severity, const std::string& code, const std::string& message, PieceId piece) {
        return std::to_string(static_cast<int>(severity)) + "\x1f" + code + "\x1f" + message + "\x1f" +
               std::to_string(piece);
    };
    for (const auto& issue : issues) seen.insert(issueKey(issue.severity, issue.code, issue.message, issue.piece));
    auto addIssue = [&](Severity severity, std::string code, std::string message, PieceId piece) {
        std::string key = issueKey(severity, code, message, piece);
        if (!seen.insert(key).second) return;
        issues.push_back(ValidationIssue{severity, std::move(code), std::move(message), piece});
    };

    // Format-specific checks: S3O export compatibility.
    std::vector<Diagnostic> formatDiagnostics;
    auto exportCheck = s3o::exportModel(model, &formatDiagnostics);
    if (!exportCheck.ok() && !hasErrorDiagnostic(formatDiagnostics)) {
        formatDiagnostics.push_back(Diagnostic::error("S3O export compatibility check failed"));
    }
    for (const auto& diagnostic : formatDiagnostics) {
        addIssue(diagnostic.severity, "s3o.export", diagnostic.message, kInvalidPiece);
    }

    // Import diagnostics are part of validation as well.
    for (const auto& diagnostic : loadedResult->diagnostics) {
        addIssue(diagnostic.severity, "import", diagnostic.message, kInvalidPiece);
    }

    const ValidationCounts counts = countValidationIssues(issues);
    const bool ok = counts.errors == 0 && (!strict || counts.warnings == 0);

    if (json) {
        JsonWriter writer;
        writer.beginObject();
        writer.key("file");
        writer.valueString(file);
        writer.key("ok");
        writer.valueBool(ok);
        writer.key("strict");
        writer.valueBool(strict);
        writer.key("errors");
        writer.valueSize(counts.errors);
        writer.key("warnings");
        writer.valueSize(counts.warnings);
        writer.key("infos");
        writer.valueSize(counts.infos);
        writer.key("issues");
        writer.beginArray();
        for (const auto& issue : issues) writeValidationIssueJson(writer, issue);
        writer.endArray();
        writer.endObject();
        std::cout << writer.str() << '\n';
    } else {
        if (!issues.empty()) {
            std::cout << formatValidationIssues(issues);
        } else {
            std::cout << "No validation issues found.\n";
        }
        std::cout << "Validation summary: " << counts.errors << " error(s), " << counts.warnings
                  << " warning(s), " << counts.infos << " info(s) - " << (ok ? "OK" : "FAILED") << "\n";
    }
    return ok ? kExitOk : kExitFailure;
}

// ---------------------------------------------------------------------------
// optimize
// ---------------------------------------------------------------------------

int runOptimize(const std::vector<std::string>& args, size_t start) {
    std::vector<OptionSpec> specs = {
        flagOption("no-weld"),
        flagOption("no-degenerate"),
        flagOption("no-unused"),
        flagOption("no-reorder"),
        flagOption("recompute-normals"),
        flagOption("merge", {"merge-compatible", "merge-pieces"}),
        optionalNumberOption("optimize-textures", {"textures"}),
        valueOption("max-texture-size"),
        flagOption("remove-unused-textures"),
        valueOption("lod", 2),
        flagOption("overwrite"),
        flagOption("help", {"-h"}),
    };
    ParsedOptions parsed;
    std::string error;
    if (!parseOptions(args, start, specs, parsed, error)) return usageError(error);
    if (parsed.has("help")) {
        printCommandHelp("optimize", std::cout);
        return kExitOk;
    }
    const auto& pos = parsed.positionals();
    if (pos.empty() || pos.size() > 2) return usageError("optimize expects <input> and optional [output]");

    OptimizeOptions optimizeOptions;
    optimizeOptions.weldVertices = !parsed.has("no-weld");
    optimizeOptions.removeDegenerateTriangles = !parsed.has("no-degenerate");
    optimizeOptions.removeUnusedVertices = !parsed.has("no-unused");
    optimizeOptions.rebuildIndices = !parsed.has("no-reorder");
    optimizeOptions.recomputeNormals = parsed.has("recompute-normals");
    optimizeOptions.mergeCompatibleMeshes = parsed.has("merge");
    optimizeOptions.removeUnusedTextures = parsed.has("remove-unused-textures");

    bool optimizeTextures = parsed.has("optimize-textures");
    int maxTextureSize = 1024;
    if (parsed.has("optimize-textures") && !parsed.values("optimize-textures").empty()) {
        const std::string& raw = parsed.values("optimize-textures").front();
        int value = 0;
        if (!parsePositiveIntStrict(raw, 1, 65536, value)) {
            return usageError("Invalid texture size '" + raw + "' (expected an integer between 1 and 65536)");
        }
        maxTextureSize = value;
        optimizeTextures = true;
    }
    if (parsed.has("max-texture-size")) {
        const std::string& raw = parsed.values("max-texture-size").front();
        int value = 0;
        if (!parsePositiveIntStrict(raw, 1, 65536, value)) {
            return usageError("Invalid --max-texture-size '" + raw + "' (expected an integer between 1 and 65536)");
        }
        maxTextureSize = value;
        optimizeTextures = true;
    }
    optimizeOptions.optimizeTextures = optimizeTextures;
    optimizeOptions.maxTextureSize = maxTextureSize;

    const bool hasLod = parsed.has("lod");
    float lodRatio = 0.0f;
    std::string lodPath;
    std::optional<ExportFormat> lodFormat;
    if (hasLod) {
        const auto& values = parsed.values("lod");
        if (values.size() < 2) return usageError("--lod requires <ratio> and <path>");
        if (!parseFloatStrict(values[0], lodRatio) || !(lodRatio > 0.0f && lodRatio < 1.0f)) {
            return usageError("Invalid --lod ratio '" + values[0] +
                              "' (expected a number strictly between 0 and 1)");
        }
        lodPath = values[1];
        if (lodPath.empty()) return usageError("--lod requires a non-empty output path");
        if (isLuaPath(lodPath)) {
            return usageError("LOD output cannot be a .lua file; expected .s3o or .rmodel");
        }
        lodFormat = exportFormatFromPath(lodPath);
        if (!lodFormat) {
            return usageError("Unsupported LOD output format for '" + lodPath + "' (expected .s3o or .rmodel)");
        }
    }

    const std::string input = pos[0];
    std::string output;
    if (pos.size() == 2) {
        output = pos[1];
        if (isLuaPath(output)) {
            return usageError("Output .lua file is not supported; expected .s3o or .rmodel");
        }
        if (!exportFormatFromPath(output)) {
            return usageError("Unsupported output format for '" + output + "' (expected .s3o or .rmodel)");
        }
    } else {
        const std::string inputExt = lowerExtension(input);
        if (inputExt != ".s3o" && inputExt != ".rmodel") {
            return usageError(
                "optimize requires <output> when input is not .s3o or .rmodel "
                "(in-place optimization is only possible for those formats)");
        }
        output = input;
    }
    const auto outFormat = exportFormatFromPath(output);
    if (!outFormat) return usageError("Unsupported output format for '" + output + "'");

    const bool inPlace = samePathLexically(input, output);
    if (!inPlace && pathExists(output) && !parsed.has("overwrite")) {
        std::cerr << "[ERROR] Output already exists: " << output << " (use --overwrite to replace)\n";
        return kExitFailure;
    }
    if (hasLod) {
        if (samePathLexically(lodPath, output)) {
            return usageError("--lod output path must differ from the optimized output path");
        }
        if (samePathLexically(lodPath, input)) {
            return usageError("--lod output path must differ from the input path");
        }
        if (pathExists(lodPath) && !parsed.has("overwrite")) {
            std::cerr << "[ERROR] LOD output already exists: " << lodPath << " (use --overwrite to replace)\n";
            return kExitFailure;
        }
    }

    auto loadedResult = loadModelFile(input, ImportOptions{}, false);
    printDiagnostics(loadedResult.diagnostics, std::cerr);
    if (!loadedResult.ok()) return kExitFailure;

    Model model = std::move(loadedResult.value->model);
    auto optimizeResult = optimizeModel(model, optimizeOptions);
    std::vector<Diagnostic> optimizeDiagnostics = std::move(optimizeResult.diagnostics);
    if (!optimizeResult.ok()) {
        printDiagnostics(optimizeDiagnostics, std::cerr);
        return kExitFailure;
    }
    OptimizationReport report = std::move(*optimizeResult.value);
    // optimizeModel returns report diagnostics in both places; keep one copy.
    report.diagnostics.clear();
    printDiagnostics(optimizeDiagnostics, std::cerr);
    printOptimizationReport(report, std::cout);

    std::optional<Model> lodModel;
    if (hasLod) {
        std::vector<Diagnostic> lodNotes;
        auto lodResult = makeSimplifiedCopy(model, lodRatio, &lodNotes);
        std::vector<Diagnostic> lodDiagnostics = std::move(lodNotes);
        if (lodDiagnostics.empty()) lodDiagnostics = std::move(lodResult.diagnostics);
        printDiagnostics(lodDiagnostics, std::cerr);
        if (!lodResult.ok()) return kExitFailure;
        lodModel = std::move(*lodResult.value);
    }

    auto saved = saveModelToFile(model, *outFormat, output);
    printDiagnostics(saved.diagnostics, std::cerr);
    if (!saved.ok()) return kExitFailure;
    std::cout << "Optimized model saved to: " << output << "\n";

    if (hasLod) {
        auto savedLod = saveModelToFile(*lodModel, *lodFormat, lodPath);
        printDiagnostics(savedLod.diagnostics, std::cerr);
        if (!savedLod.ok()) return kExitFailure;
        const ModelStats before = computeStats(model);
        const ModelStats after = computeStats(*lodModel);
        printLodReport(before, after, lodRatio, lodPath, std::cout);
    }
    return kExitOk;
}

// ---------------------------------------------------------------------------
// batch
// ---------------------------------------------------------------------------

int runBatch(const std::vector<std::string>& args, size_t start) {
    std::vector<OptionSpec> specs = {
        valueOption("format"),
        flagOption("overwrite"),
        flagOption("help", {"-h"}),
    };
    addImportOptionSpecs(specs);

    ParsedOptions parsed;
    std::string error;
    if (!parseOptions(args, start, specs, parsed, error)) return usageError(error);
    if (parsed.has("help")) {
        printCommandHelp("batch", std::cout);
        return kExitOk;
    }
    const auto& pos = parsed.positionals();
    if (pos.size() != 2) return usageError("batch expects <input-dir> and <output-dir>");

    std::string formatName = "s3o";
    if (parsed.has("format")) {
        const std::string& raw = parsed.values("format").front();
        std::string value = toLowerAscii(raw);
        if (!value.empty() && value.front() == '.') value.erase(value.begin());
        if (value == "s3o" || value == "rmodel") {
            formatName = value;
        } else {
            return usageError("Invalid --format '" + raw + "' (expected s3o or rmodel)");
        }
    }
    ImportOptions importOptions;
    if (!parseImportOptions(parsed, importOptions, error)) return usageError(error);
    const bool overwrite = parsed.has("overwrite");
    const ExportFormat targetFormat = formatName == "s3o" ? ExportFormat::S3O : ExportFormat::RModel;
    const std::string targetExtension = std::string(".") + formatName;

    const fs::path inputDir = absoluteNormalized(fs::path(pos[0]));
    const fs::path outputDir = absoluteNormalized(fs::path(pos[1]));
    std::error_code ec;
    if (!fs::exists(inputDir, ec) || ec || !fs::is_directory(inputDir, ec)) {
        std::cerr << "[ERROR] Input directory does not exist or is not a directory: " << pos[0] << "\n";
        return kExitFailure;
    }
    if (fs::exists(outputDir, ec) && !ec && !fs::is_directory(outputDir, ec)) {
        std::cerr << "[ERROR] Output path exists and is not a directory: " << pos[1] << "\n";
        return kExitFailure;
    }
    ec.clear();
    fs::create_directories(outputDir, ec);
    if (ec || !fs::is_directory(outputDir)) {
        std::cerr << "[ERROR] Cannot create output directory '" << pos[1] << "'"
                  << (ec ? ": " + ec.message() : "") << "\n";
        return kExitFailure;
    }

    std::vector<fs::path> relativeFiles;
    const bool skipOutputTree = outputDir != inputDir && pathIsWithin(outputDir, inputDir);
    std::error_code iterError;
    fs::recursive_directory_iterator iterator(inputDir, fs::directory_options::skip_permission_denied, iterError);
    if (iterError) {
        std::cerr << "[ERROR] Cannot read input directory '" << pos[0] << "': " << iterError.message() << "\n";
        return kExitFailure;
    }
    const fs::recursive_directory_iterator end;
    while (iterator != end) {
        const fs::directory_entry& entry = *iterator;
        std::error_code entryError;
        const fs::path entryPath = entry.path().lexically_normal();
        if (entry.is_directory(entryError)) {
            if (skipOutputTree && pathIsWithin(entryPath, outputDir)) {
                iterator.disable_recursion_pending();
            }
        } else if (entry.is_regular_file(entryError)) {
            if (!(skipOutputTree && pathIsWithin(entryPath, outputDir))) {
                std::error_code relativeError;
                fs::path relative = fs::relative(entryPath, inputDir, relativeError);
                if (relativeError || relative.empty()) relative = entryPath.lexically_relative(inputDir);
                if (!relative.empty()) relativeFiles.push_back(relative.lexically_normal());
            }
        }
        iterator.increment(iterError);
        if (iterError) {
            std::cerr << "[ERROR] Error while scanning input directory: " << iterError.message() << "\n";
            return kExitFailure;
        }
    }
    std::sort(relativeFiles.begin(), relativeFiles.end(), [](const fs::path& a, const fs::path& b) {
        return a.generic_string() < b.generic_string();
    });

    std::set<std::string> supportedExtensions;
    supportedExtensions.insert(".s3o");
    supportedExtensions.insert(".rmodel");
    for (const std::string& ext : supportedImportExtensions()) supportedExtensions.insert(toLowerAscii(ext));

    std::map<std::string, std::string> targetOwners;
    size_t total = relativeFiles.size();
    size_t converted = 0;
    size_t skipped = 0;
    size_t failed = 0;

    enum class Outcome { Converted, Skipped, Failed };
    for (const fs::path& relative : relativeFiles) {
        const std::string relativeStr = relative.generic_string();
        Outcome outcome = Outcome::Failed;
        try {
            const std::string ext = lowerExtension(relative.filename().string());
            if (!supportedExtensions.count(ext)) {
                std::cerr << "[INFO] " << relativeStr << ": skipped (unsupported file type)\n";
                outcome = Outcome::Skipped;
            } else {
                const fs::path targetRelative = relative.parent_path() / (relative.stem().string() + targetExtension);
                const std::string targetRelativeStr = targetRelative.generic_string();
                const auto owner = targetOwners.find(targetRelativeStr);
                if (owner != targetOwners.end()) {
                    std::cerr << "[ERROR] " << relativeStr << ": duplicate output target '" << targetRelativeStr
                              << "' (already mapped from " << owner->second << ")\n";
                    outcome = Outcome::Failed;
                } else {
                    targetOwners.emplace(targetRelativeStr, relativeStr);
                    const fs::path sourcePath = inputDir / relative;
                    const fs::path targetPath = outputDir / targetRelative;
                    std::error_code existsError;
                    const bool targetExists = fs::exists(targetPath, existsError);
                    if (existsError) {
                        std::cerr << "[ERROR] " << relativeStr << ": cannot check output '"
                                  << targetRelativeStr << "': " << existsError.message() << "\n";
                        outcome = Outcome::Failed;
                    } else if (targetExists && !overwrite) {
                        std::cerr << "[WARN] " << relativeStr << ": skipped (output exists: "
                                  << targetRelativeStr << "; use --overwrite to replace)\n";
                        outcome = Outcome::Skipped;
                    } else {
                        auto loadedResult = loadModelFile(sourcePath.string(), importOptions, false);
                        if (!loadedResult.ok()) {
                            printDiagnostics(loadedResult.diagnostics, std::cerr, relativeStr);
                            outcome = Outcome::Failed;
                        } else {
                            printDiagnostics(loadedResult.diagnostics, std::cerr, relativeStr);
                            Model model = std::move(loadedResult.value->model);
                            std::string stem = fs::path(targetRelativeStr).stem().string();
                            if (stem.empty()) stem = "unit";
                            applyModelIdentity(model, stem);
                            auto saved = saveModelToFile(model, targetFormat, targetPath.string());
                            printDiagnostics(saved.diagnostics, std::cerr, relativeStr);
                            if (!saved.ok()) {
                                outcome = Outcome::Failed;
                            } else {
                                std::cerr << "[INFO] " << relativeStr << " -> " << targetRelativeStr << "\n";
                                outcome = Outcome::Converted;
                            }
                        }
                    }
                }
            }
        } catch (const std::exception& exception) {
            std::cerr << "[ERROR] " << relativeStr << ": " << exception.what() << "\n";
            outcome = Outcome::Failed;
        } catch (...) {
            std::cerr << "[ERROR] " << relativeStr << ": unknown error\n";
            outcome = Outcome::Failed;
        }

        switch (outcome) {
            case Outcome::Converted: ++converted; break;
            case Outcome::Skipped: ++skipped; break;
            case Outcome::Failed: ++failed; break;
        }
    }

    std::cout << "Batch summary: " << converted << " converted, " << skipped << " skipped, " << failed
              << " failed (" << total << " file(s))\n";
    return failed == 0 ? kExitOk : kExitFailure;
}

} // namespace rme::cli
