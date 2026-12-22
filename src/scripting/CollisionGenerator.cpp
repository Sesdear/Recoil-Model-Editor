#include "scripting/CollisionGenerator.h"

#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"
#include "exporters/ExportUtils.h"
#include "exporters/LuaExport.h"
#include "scripting/ScriptProtection.h"

#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace rme {
namespace {

void addDiagnostic(std::vector<Diagnostic>* diagnostics, Diagnostic diagnostic) {
    if (diagnostics != nullptr) diagnostics->push_back(std::move(diagnostic));
}

bool hasScaleBelowOne(const Vec3& scales) {
    return scales.x < 1.0f || scales.y < 1.0f || scales.z < 1.0f;
}

std::string formatVec3ForDiagnostic(const Vec3& value) {
    return "(" + luaNumber(value.x) + ", " + luaNumber(value.y) + ", " + luaNumber(value.z) + ")";
}

std::string axisName(Axis axis) {
    switch (axis) {
        case Axis::X: return "X";
        case Axis::Y: return "Y";
        case Axis::Z: return "Z";
    }
    return "Y";
}

/// Documented UnitDef volume type string for an enabled volume. Never returns
/// "Disabled" because Recoil would interpret it as a Sphere.
std::string unitDefVolumeType(const CollisionVolume& volume) {
    switch (volume.type) {
        case CollisionType::Box: return "Box";
        case CollisionType::Sphere: return "Sphere";
        case CollisionType::Ellipsoid: return "Ellipsoid";
        case CollisionType::Cylinder: return "Cylinder" + axisName(volume.axis);
        case CollisionType::Disabled: break;
    }
    return "Box";
}

std::string resolveUnitId(const Model& model, const ScriptingState& scripting) {
    const std::string configured = export_detail::trimCopy(scripting.unit.internalName);
    if (!configured.empty() && (scripting.initialized || configured != "unit")) {
        return export_detail::sanitizeIdentifier(configured, "unit");
    }
    return effectiveUnitId(model);
}

void appendVec3Field(std::ostringstream& out, const char* indent, const char* name,
                     const Vec3& value) {
    out << indent << name << " = { " << luaNumber(value.x) << ", " << luaNumber(value.y) << ", "
        << luaNumber(value.z) << " },\n";
}

void appendUnitDefVolumeFields(std::ostringstream& out, const CollisionVolume& volume,
                               const char* label, const char* prefix, bool isCollision,
                               std::vector<Diagnostic>* diagnostics) {
    if (!volume.enabled()) {
        if (isCollision) {
            addDiagnostic(
                diagnostics,
                Diagnostic::warning(
                    "Unit collision volume is disabled, but Recoil UnitDef has no documented "
                    "disabled collision volume type; collisionVolume* keys are omitted. Enable "
                    "usePieceCollisionVolumes and disable pieces via "
                    "Spring.SetUnitPieceCollisionVolumeData, or handle collision in game-side Lua."));
        } else {
            addDiagnostic(
                diagnostics,
                Diagnostic::warning(
                    "Selection volume is disabled, but Recoil UnitDef cannot disable "
                    "selectionVolume; selectionVolume* keys are omitted and the engine falls back "
                    "to the collision volume/default selection volume."));
        }
        return;
    }
    if (!volume.isFinite()) {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(
                          std::string(label) +
                          " contains non-finite values; " + prefix +
                          "* keys are omitted from the generated collision configuration."));
        return;
    }
    if (hasScaleBelowOne(volume.scales)) {
        addDiagnostic(
            diagnostics,
            Diagnostic::warning(
                std::string(label) + " scales " + formatVec3ForDiagnostic(volume.scales) +
                " are below 1; Recoil clamps UnitDef " +
                (isCollision ? "collision" : "selection") +
                " scales to at least 1 when loading (all <= 1 selects the engine default volume)."));
    }

    out << "    " << prefix << "Type = " << luaQuote(unitDefVolumeType(volume)) << ",\n";
    const std::string scalesName = std::string(prefix) + "Scales";
    const std::string offsetsName = std::string(prefix) + "Offsets";
    appendVec3Field(out, "    ", scalesName.c_str(), volume.scales);
    appendVec3Field(out, "    ", offsetsName.c_str(), volume.offsets);
}

void appendPieceEntry(std::ostringstream& out, const Piece& piece, uint32_t index,
                      std::vector<Diagnostic>* diagnostics) {
    const CollisionVolume& volume = piece.collision;
    const bool finite = volume.isFinite();
    const bool enabled = volume.enabled() && finite;
    if (!finite) {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(
                          "Piece '" + piece.name +
                          "' has a non-finite collision volume; exported with enabled = false and "
                          "safe fallback values."));
    }

    const Vec3 scales = finite ? volume.scales : Vec3(1.0f, 1.0f, 1.0f);
    const Vec3 offsets = finite ? volume.offsets : Vec3(0.0f, 0.0f, 0.0f);
    const std::string type = enabled ? unitDefVolumeType(volume) : "Box";
    const std::string axis = axisName(volume.axis);

    out << "    {\n";
    out << "        index = " << index << ",\n";
    out << "        name = " << luaQuote(piece.name) << ",\n";
    out << "        enabled = " << (enabled ? "true" : "false") << ",\n";
    out << "        type = " << luaQuote(type) << ",\n";
    out << "        axis = " << luaQuote(axis) << ",\n";
    appendVec3Field(out, "        ", "scales", scales);
    appendVec3Field(out, "        ", "offsets", offsets);
    out << "    },\n";
}

} // namespace

std::string generateCollisionConfigLua(const Model& model, const ScriptingState& scripting,
                                       std::vector<Diagnostic>* diagnostics) {
    const std::string unitId = resolveUnitId(model, scripting);

    std::ostringstream body;
    body << "-- Per-piece collision volumes in S3O/engine preorder (1-based indices).\n";
    body << "-- These values are applied by the unit script via\n";
    body << "-- Spring.SetUnitPieceCollisionVolumeData(unitID, index, enabled, ...).\n";
    body << "local pieceCollisionVolumes = {\n";
    const std::vector<PieceId> preorder = preorderPieces(model);
    for (size_t i = 0; i < preorder.size(); ++i) {
        const Piece* piece = model.findPiece(preorder[i]);
        if (piece == nullptr) continue;
        appendPieceEntry(body, *piece, static_cast<uint32_t>(i + 1), diagnostics);
    }
    body << "}\n\n";

    body << "-- Documented flat UnitDef collision/selection fields. Merge this returned\n";
    body << "-- table into an existing UnitDef (it contains no UnitDef identity fields).\n";
    body << "local collision = {\n";
    appendUnitDefVolumeFields(body, model.unitCollision, "Unit collision volume", "collisionVolume",
                              true, diagnostics);
    body << "    usePieceCollisionVolumes = "
         << (model.usePieceCollisionVolumes ? "true" : "false") << ",\n";
    body << "    usePieceSelectionVolumes = "
         << (model.usePieceSelectionVolumes ? "true" : "false") << ",\n";
    if (model.usePieceSelectionVolumes) {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(
                          "usePieceSelectionVolumes is enabled, but this editor does not export "
                          "per-piece selection volumes (no Recoil Lua API for them was found); "
                          "Recoil will use its default piece selection volumes."));
    }
    appendUnitDefVolumeFields(body, model.selectionCollision, "Selection volume", "selectionVolume",
                              false, diagnostics);
    body << "}\n\n";
    body << "return collision\n";

    std::ostringstream out;
    out << "-- Generated by Recoil Model Editor.\n";
    out << "-- Collision configuration for unit '" << unitId
        << "' (scripts/generated/" << unitId << "_collision.lua).\n";
    out << "-- UnitDef flat collision/selection fragment plus local per-piece collision table.\n";
    out << "-- The table returned at the end merges into a UnitDef; pieceCollisionVolumes is\n";
    out << "-- the local source for Spring.SetUnitPieceCollisionVolumeData in the unit script.\n\n";
    out << wrapAutoBlock(body.str(), "collision_" + unitId);
    return out.str();
}

} // namespace rme
