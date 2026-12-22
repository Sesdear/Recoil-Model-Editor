#include "exporters/LuaExport.h"

#include "exporters/ExportUtils.h"
#include "core/Geometry.h"
#include "scripting/ScriptProtection.h"
#include "scripting/ScriptTypes.h"
#include "scripting/UnitModes.h"

#include <charconv>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace rme {

std::string luaQuote(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (unsigned char c : text) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c == 0x7F) {
                    out.push_back('\\');
                    out.push_back(static_cast<char>('0' + (c / 100)));
                    out.push_back(static_cast<char>('0' + ((c / 10) % 10)));
                    out.push_back(static_cast<char>('0' + (c % 10)));
                } else {
                    // Printable ASCII and bytes >= 0x80 (UTF-8) pass through.
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string luaNumber(float value) {
    if (!std::isfinite(value)) return "0";
    if (value == 0.0f) return "0"; // also normalizes -0.0f

    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (result.ec == std::errc()) {
        return std::string(buffer, result.ptr);
    }
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(9) << value;
    return os.str();
}

namespace {

using export_detail::ensureS3oExtension;
using export_detail::normalizeScriptValue;
using export_detail::resolveExportIdentity;
using export_detail::trimCopy;

bool isLuaIdentifier(std::string_view text) {
    if (text.empty()) return false;
    auto isStart = [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    };
    auto isRest = [&](unsigned char c) {
        return isStart(c) || (c >= '0' && c <= '9');
    };
    if (!isStart(static_cast<unsigned char>(text[0]))) return false;
    for (size_t i = 1; i < text.size(); ++i) {
        if (!isRest(static_cast<unsigned char>(text[i]))) return false;
    }
    static constexpr std::string_view kKeywords[] = {
        "and", "break", "do", "else", "elseif", "end", "false", "for", "function",
        "goto", "if", "in", "local", "nil", "not", "or", "repeat", "return",
        "then", "true", "until", "while",
    };
    for (std::string_view keyword : kKeywords) {
        if (text == keyword) return false;
    }
    return true;
}

/// Converts a collision volume type to the documented Recoil UnitDef string.
/// "Disabled" is never produced; callers must only use this for enabled volumes.
std::string unitDefCollisionType(const CollisionVolume& volume) {
    switch (volume.type) {
        case CollisionType::Box: return "Box";
        case CollisionType::Sphere: return "Sphere";
        case CollisionType::Ellipsoid: return "Ellipsoid";
        case CollisionType::Cylinder:
            switch (volume.axis) {
                case Axis::X: return "CylinderX";
                case Axis::Y: return "CylinderY";
                case Axis::Z: return "CylinderZ";
            }
            return "CylinderY";
        case CollisionType::Disabled: break;
    }
    return "Box";
}

std::string formatVec3ForDiagnostic(const Vec3& value) {
    return "(" + luaNumber(value.x) + ", " + luaNumber(value.y) + ", " + luaNumber(value.z) + ")";
}

bool hasScaleBelowOne(const Vec3& scales) {
    return scales.x < 1.0f || scales.y < 1.0f || scales.z < 1.0f;
}

void appendVec3Field(std::ostringstream& out, const char* name, const Vec3& value) {
    out << "    " << name << " = { " << luaNumber(value.x) << ", " << luaNumber(value.y) << ", "
        << luaNumber(value.z) << " },\n";
}

void addDiagnostic(std::vector<Diagnostic>* diagnostics, Diagnostic diagnostic) {
    if (diagnostics != nullptr) diagnostics->push_back(std::move(diagnostic));
}

std::string commentSafe(std::string text) {
    for (char& c : text) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) c = ' ';
    }
    return text;
}

/// Emits the documented flat UnitDef collision/selection keys and appends the
/// corresponding limitations/notes to diagnostics. Disabled editor volumes are
/// omitted because Recoil has no disabled UnitDef volume type.
void appendCollisionFields(std::ostringstream& out, const Model& model,
                           std::vector<Diagnostic>* diagnostics) {
    const CollisionVolume& unit = model.unitCollision;
    if (unit.enabled()) {
        if (!unit.isFinite()) {
            addDiagnostic(diagnostics,
                          Diagnostic::error("Unit collision volume contains non-finite values; "
                                            "non-finite components are written as 0."));
            if (hasScaleBelowOne(unit.scales)) {
                addDiagnostic(diagnostics,
                              Diagnostic::warning(
                                  "Unit collision volume scales " + formatVec3ForDiagnostic(unit.scales) +
                                  " are below 1; Recoil clamps UnitDef volume scales to at least 1."));
            }
        } else if (hasScaleBelowOne(unit.scales)) {
            addDiagnostic(diagnostics,
                          Diagnostic::warning(
                              "Unit collision volume scales " + formatVec3ForDiagnostic(unit.scales) +
                              " are below 1; Recoil clamps UnitDef collision scales to at least 1 when "
                              "loading (all <= 1 selects the engine default collision volume)."));
        }
        out << "    collisionVolumeType = " << luaQuote(unitDefCollisionType(unit)) << ",\n";
        appendVec3Field(out, "collisionVolumeScales", unit.scales);
        appendVec3Field(out, "collisionVolumeOffsets", unit.offsets);
    } else {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(
                          "Unit collision volume is disabled, but Recoil UnitDef has no documented "
                          "disabled collision volume type; collisionVolume* keys are omitted. Enable "
                          "usePieceCollisionVolumes and disable pieces via "
                          "Spring.SetUnitPieceCollisionVolumeData, or handle collision in game-side Lua."));
    }

    out << "    usePieceCollisionVolumes = " << (model.usePieceCollisionVolumes ? "true" : "false")
        << ",\n";
    out << "    usePieceSelectionVolumes = " << (model.usePieceSelectionVolumes ? "true" : "false")
        << ",\n";

    if (model.usePieceSelectionVolumes) {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(
                          "usePieceSelectionVolumes is enabled, but this editor does not export "
                          "per-piece selection volumes (no Recoil Lua API for them was found); "
                          "Recoil will use its default piece selection volumes."));
    }

    const CollisionVolume& selection = model.selectionCollision;
    if (selection.enabled()) {
        if (!selection.isFinite()) {
            addDiagnostic(diagnostics,
                          Diagnostic::error("Selection volume contains non-finite values; "
                                            "non-finite components are written as 0."));
            if (hasScaleBelowOne(selection.scales)) {
                addDiagnostic(diagnostics,
                              Diagnostic::warning(
                                  "Selection volume scales " + formatVec3ForDiagnostic(selection.scales) +
                                  " are below 1; Recoil clamps UnitDef volume scales to at least 1."));
            }
        } else if (hasScaleBelowOne(selection.scales)) {
            addDiagnostic(diagnostics,
                          Diagnostic::warning(
                              "Selection volume scales " + formatVec3ForDiagnostic(selection.scales) +
                              " are below 1; Recoil clamps UnitDef selection scales to at least 1 when "
                              "loading (all <= 1 selects the engine default selection volume)."));
        }
        out << "    selectionVolumeType = " << luaQuote(unitDefCollisionType(selection)) << ",\n";
        appendVec3Field(out, "selectionVolumeScales", selection.scales);
        appendVec3Field(out, "selectionVolumeOffsets", selection.offsets);
    } else {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(
                          "Selection volume is disabled, but Recoil UnitDef cannot disable "
                          "selectionVolume; selectionVolume* keys are omitted and the engine falls "
                          "back to the collision volume/default selection volume."));
    }
}

} // namespace

std::string generateUnitDefLua(const Model& model, std::vector<Diagnostic>* diagnostics) {
    const export_detail::ExportIdentity id = resolveExportIdentity(model, false);

    UnitConfig config = effectiveUnitConfig(model);
    sanitizeUnitConfig(config);

    const std::string unitId = config.internalName;
    std::string displayName = trimCopy(config.displayName);
    if (displayName.empty()) displayName = id.humanName;
    std::string modelName = trimCopy(config.modelName);
    if (modelName.empty()) {
        modelName = id.objectName;
    } else {
        modelName = ensureS3oExtension(modelName);
    }
    std::string scriptName = trimCopy(config.scriptName);
    if (scriptName.empty()) {
        scriptName = id.scriptLuaPath;
    } else {
        scriptName = normalizeScriptValue(scriptName, id.scriptBaseName);
    }
    const UnitModeVisibility visibility = unitModeVisibility(config.mode);
    const std::string movementClass = trimCopy(config.movementClass);
    const std::string icon = trimCopy(config.icon);
    const std::string category = trimCopy(config.category);

    std::ostringstream out;
    out << "-- Generated by Recoil Model Editor.\n";
    out << "-- Minimal Recoil UnitDef for unit '" << unitId << "'.\n";
    out << "-- Recoil loads units/*.lua files as tables mapping unit names to UnitDefs.\n";
    out << "-- Fields inside the RME AUTO-GENERATED block are synchronized from the visual\n";
    out << "-- editor; add manual game-specific fields (weapons, sounds, etc.) outside the\n";
    out << "-- block or after it, or merge collision fields into an existing UnitDef.\n";
    {
        const S3OProperties s3o = model.s3o.autoFit ? computeAutoS3O(model) : model.s3o;
        const BoundingBox bounds = effectiveBounds(model);
        out << "-- Model data: name='" << commentSafe(model.name) << "', object='"
            << commentSafe(modelName) << "', pieces=" << preorderPieces(model).size() << ".\n";
        out << "-- S3O bounds: radius=" << luaNumber(s3o.radius) << ", height="
            << luaNumber(s3o.height) << ", mid=(" << luaNumber(s3o.mid.x) << ", "
            << luaNumber(s3o.mid.y) << ", " << luaNumber(s3o.mid.z) << ").\n";
        if (bounds.valid) {
            out << "-- Bounding box: min=(" << luaNumber(bounds.min.x) << ", "
                << luaNumber(bounds.min.y) << ", " << luaNumber(bounds.min.z) << "), max=("
                << luaNumber(bounds.max.x) << ", " << luaNumber(bounds.max.y) << ", "
                << luaNumber(bounds.max.z) << ").\n";
        }
        out << "-- Textures: texture1=" << luaQuote(model.texture1)
            << ", texture2=" << luaQuote(model.texture2) << ".\n\n";
    }
    out << "local unitDef = {\n";
    out << "    " << kAutoBeginPrefix << " (unit_def_" << unitId << ")\n";
    out << "    name = " << luaQuote(unitId) << ",\n";
    out << "    humanName = " << luaQuote(displayName) << ",\n";
    out << "    description = " << luaQuote(config.description) << ",\n";
    out << "    side = " << luaQuote(id.side) << ",\n";
    out << "    objectname = " << luaQuote(modelName) << ",\n";
    out << "    -- Recoil prepends \"scripts/\" to this value; keep it relative to scripts/.\n";
    out << "    script = " << luaQuote(scriptName) << ",\n";
    out << "    buildPic = " << luaQuote(icon) << ",\n";
    out << "    category = " << luaQuote(category) << ",\n";
    out << "    health = " << luaNumber(config.health) << ",\n";
    out << "    metalCost = " << luaNumber(config.metalCost) << ",\n";
    out << "    energyCost = " << luaNumber(config.energyCost) << ",\n";
    out << "    buildTime = " << luaNumber(config.buildTime) << ",\n";
    out << "    footprintX = " << config.footprintX << ",\n";
    out << "    footprintZ = " << config.footprintZ << ",\n";
    out << "    sightDistance = " << luaNumber(config.sightDistance) << ",\n";
    out << "    canMove = " << (config.canMove ? "true" : "false") << ",\n";
    if (visibility.movementDetails) {
        if (!movementClass.empty()) {
            out << "    movementClass = " << luaQuote(movementClass) << ",\n";
        }
        out << "    speed = " << luaNumber(config.speed) << ",\n";
        out << "    rSpeed = " << luaNumber(config.rSpeed) << ",\n";
        out << "    maxAcc = " << luaNumber(config.maxAcc) << ",\n";
        out << "    maxDec = " << luaNumber(config.maxDec) << ",\n";
        out << "    turnRate = " << luaNumber(config.turnRate) << ",\n";
        out << "    turnInPlace = " << (config.turnInPlace ? "true" : "false") << ",\n";
    }
    if (visibility.canAttack) {
        out << "    canAttack = " << (config.canAttack ? "true" : "false") << ",\n";
    }
    if (visibility.canGuard) {
        out << "    canGuard = " << (config.canGuard ? "true" : "false") << ",\n";
    }
    if (visibility.canPatrol) {
        out << "    canPatrol = " << (config.canPatrol ? "true" : "false") << ",\n";
    }
    if (visibility.builder) {
        out << "    builder = " << (config.builder ? "true" : "false") << ",\n";
    }
    if (visibility.reclaimable) {
        out << "    reclaimable = " << (config.reclaimable ? "true" : "false") << ",\n";
    }
    if (visibility.repairable) {
        out << "    repairable = " << (config.repairable ? "true" : "false") << ",\n";
    }
    appendCollisionFields(out, model, diagnostics);
    out << "    " << kAutoEndMarker << "\n";
    out << "}\n\n";
    if (isLuaIdentifier(unitId)) {
        out << "return { " << unitId << " = unitDef }\n";
    } else {
        out << "return { [" << luaQuote(unitId) << "] = unitDef }\n";
    }

    if (config.mode == UnitMode::Aircraft || config.mode == UnitMode::NavalUnit) {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(
                          std::string("Unit mode '") + unitModeDisplayName(config.mode) +
                          "' only emits verified common UnitDef fields; mode-specific fields are "
                          "not supported by this editor yet and were not generated."));
    }
    addDiagnostic(diagnostics,
                  Diagnostic::warning(
                      "Generated UnitDef is minimal: add game-specific fields (builder, buildPic, "
                      "costs, weapons, movement, sounds, etc.) or merge these fields into an "
                      "existing unit definition."));
    if (model.texture1.empty()) {
        if (model.texture2.empty() && model.textures.empty()) {
            addDiagnostic(diagnostics,
                          Diagnostic::warning(
                              "Model has no texture1/texture2 references and no texture assets; the "
                              "unit may render untextured unless the game supplies textures."));
        } else {
            addDiagnostic(diagnostics,
                          Diagnostic::warning(
                              "Model has no primary texture1 reference; the unit may render "
                              "untextured unless the game supplies a texture."));
        }
    }
    return out.str();
}

std::string generateCollisionFragmentLua(const Model& model,
                                         std::vector<Diagnostic>* diagnostics) {
    const export_detail::ExportIdentity id = resolveExportIdentity(model, false);
    const std::string unitId = effectiveUnitId(model);

    std::ostringstream out;
    out << "-- Generated by Recoil Model Editor.\n";
    out << "-- UnitDef collision/selection fragment for unit '" << id.unitName << "'.\n";
    out << "-- Merge these documented UnitDef keys into an existing unit definition.\n";
    out << "-- Per-piece collision volumes are applied by the unit script with\n";
    out << "-- Spring.SetUnitPieceCollisionVolumeData (see the generated unit script).\n\n";
    out << "return {\n";
    out << "    " << kAutoBeginPrefix << " (collision_" << unitId << ")\n";
    appendCollisionFields(out, model, diagnostics);
    out << "    " << kAutoEndMarker << "\n";
    out << "}\n";
    return out.str();
}

} // namespace rme
