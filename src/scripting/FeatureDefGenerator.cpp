#include "scripting/FeatureDefGenerator.h"

#include "collision/CollisionVolumes.h"
#include "exporters/ExportUtils.h"
#include "exporters/LuaExport.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace rme {
namespace {

constexpr float kDefaultHealth = 100.0f;
constexpr float kDefaultMetalCost = 100.0f;
constexpr float kDefaultEnergyCost = 1000.0f;

void addDiagnostic(std::vector<Diagnostic>* diagnostics, Diagnostic diagnostic) {
    if (diagnostics != nullptr) diagnostics->push_back(std::move(diagnostic));
}

float finiteNonNegative(float value, float fallback, const char* field,
                        std::vector<Diagnostic>* diagnostics) {
    if (!std::isfinite(value)) {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(std::string("Unit ") + field +
                                          " is non-finite; using " + luaNumber(fallback) + "."));
        return fallback;
    }
    return std::max(0.0f, value);
}

bool hasScaleBelowOne(const Vec3& scales) {
    return scales.x < 1.0f || scales.y < 1.0f || scales.z < 1.0f;
}

std::string formatVec3ForDiagnostic(const Vec3& value) {
    return "(" + luaNumber(value.x) + ", " + luaNumber(value.y) + ", " + luaNumber(value.z) + ")";
}

void appendVec3Field(std::ostringstream& out, const std::string& name, const Vec3& value) {
    out << "    " << name << " = { " << luaNumber(value.x) << ", " << luaNumber(value.y) << ", "
        << luaNumber(value.z) << " },\n";
}

int footprintFromExtent(float extent, int fallback) {
    const int safeFallback = std::clamp(fallback, 1, 254);
    if (!std::isfinite(extent) || extent <= 0.0f) return safeFallback;
    const float cells = std::ceil(extent / 8.0f);
    if (cells < 1.0f) return 1;
    if (cells > 254.0f) return 254;
    return static_cast<int>(cells);
}

void appendVolumeFields(std::ostringstream& out, const std::string& keyPrefix,
                        const CollisionVolume& volume, const char* label,
                        std::vector<Diagnostic>* diagnostics) {
    if (!volume.enabled()) {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(
                          std::string(label) + " is disabled, but Recoil FeatureDef has no "
                          "documented disabled volume type; " + keyPrefix +
                          "* keys are omitted. Enable the volume or handle collision in game-side "
                          "Lua."));
        return;
    }
    if (!volume.isFinite()) {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(
                          std::string(label) + " contains non-finite values; " + keyPrefix +
                          "* keys are omitted from the generated FeatureDef."));
        return;
    }
    if (hasScaleBelowOne(volume.scales)) {
        addDiagnostic(diagnostics,
                      Diagnostic::warning(
                          std::string(label) + " scales " +
                          formatVec3ForDiagnostic(volume.scales) +
                          " are below 1; Recoil clamps volume scales to at least 1 when loading."));
    }
    out << "    " << keyPrefix << "Type = " << luaQuote(collisionTypeDisplayName(volume))
        << ",\n";
    appendVec3Field(out, keyPrefix + "Scales", volume.scales);
    appendVec3Field(out, keyPrefix + "Offsets", volume.offsets);
}

} // namespace

std::string generateFeatureDefsLua(const Model& model, const ScriptingState& scripting,
                                   std::vector<Diagnostic>* diagnostics) {
    (void)scripting;
    const UnitConfig config = effectiveUnitConfig(model);
    const std::string unitId = effectiveUnitId(model);
    const std::string featureName = unitId + "_feature";

    std::string displayName = export_detail::trimCopy(config.displayName);
    if (displayName.empty()) displayName = effectiveUnitDisplayName(model);
    if (displayName.empty()) displayName = unitId;
    const std::string description = displayName + " Debris";

    const export_detail::ExportIdentity identity =
        export_detail::resolveExportIdentity(model, true);
    std::string objectRaw = export_detail::trimCopy(config.modelName);
    if (objectRaw.empty()) objectRaw = identity.objectName;
    const std::string objectName =
        export_detail::ensureS3oExtension(export_detail::sanitizeBaseFileName(
            objectRaw, export_detail::sanitizeBaseFileName(identity.objectName, unitId + ".s3o")));

    const float baseHealth =
        finiteNonNegative(config.health, kDefaultHealth, "health", diagnostics);
    const float baseMetal =
        finiteNonNegative(config.metalCost, kDefaultMetalCost, "metalCost", diagnostics);
    const float baseEnergy =
        finiteNonNegative(config.energyCost, kDefaultEnergyCost, "energyCost", diagnostics);

    const float health = std::max(0.1f, baseHealth * 0.5f);
    const float metal = std::max(0.0f, baseMetal * 0.4f);
    const float energy = std::max(0.0f, baseEnergy * 0.6f);
    const double reclaimRaw = (static_cast<double>(metal) + static_cast<double>(energy)) * 6.0;
    const float reclaimTime = static_cast<float>(std::clamp(reclaimRaw, 1.0, 1.0e9));
    // Matches the engine default mass formula (metal * 0.4 + health * 0.1).
    const float mass = std::max(0.1f, metal * 0.4f + health * 0.1f);
    const int smokeTime = std::clamp(static_cast<int>(std::lround(health * 0.2f)), 1, 60);

    int footprintX = std::clamp(config.footprintX, 1, 254);
    int footprintZ = std::clamp(config.footprintZ, 1, 254);
    const BoundingBox bounds = effectiveBounds(model);
    if (bounds.valid && isFinite(bounds.size())) {
        const Vec3 size = bounds.size();
        footprintX = footprintFromExtent(size.x, footprintX);
        footprintZ = footprintFromExtent(size.z, footprintZ);
    }

    std::ostringstream out;
    out << "-- Generated by Recoil Model Editor.\n";
    out << "-- Minimal Recoil FeatureDefs file for unit '" << unitId << "'.\n";
    out << "-- Recoil loads features/*.lua files as tables mapping feature names to FeatureDefs.\n";
    out << "-- Values below are editable placeholders derived from model/unit configuration.\n";
    out << "-- >>> RME AUTO-GENERATED BEGIN (feature_defs_" << unitId << ")\n";
    out << "local featureDef = {\n";
    out << "    description = " << luaQuote(description) << ",\n";
    out << "    object = " << luaQuote(objectName) << ",\n";
    out << "    blocking = true,\n";
    out << "    noselect = false,\n";
    out << "    flammable = false,\n";
    out << "    indestructible = false,\n";
    out << "    reclaimable = true,\n";
    out << "    autoreclaimable = false,\n";
    out << "    resurrectable = false,\n";
    out << "    floating = false,\n";
    out << "    geoThermal = false,\n";
    out << "    metal = " << luaNumber(metal) << ",\n";
    out << "    energy = " << luaNumber(energy) << ",\n";
    out << "    health = " << luaNumber(health) << ",\n";
    out << "    reclaimTime = " << luaNumber(reclaimTime) << ",\n";
    out << "    smokeTime = " << smokeTime << ",\n";
    out << "    mass = " << luaNumber(mass) << ",\n";
    out << "    crushResistance = " << luaNumber(mass) << ",\n";
    out << "    footprintX = " << footprintX << ",\n";
    out << "    footprintZ = " << footprintZ << ",\n";
    appendVolumeFields(out, "collisionVolume", model.unitCollision, "Feature collision volume",
                       diagnostics);
    appendVolumeFields(out, "selectionVolume", model.selectionCollision, "Feature selection volume",
                       diagnostics);
    out << "}\n\n";
    out << "return { [" << luaQuote(featureName) << "] = featureDef }\n";
    out << "-- <<< RME AUTO-GENERATED END\n";

    addDiagnostic(diagnostics,
                  Diagnostic::warning(
                      "Generated FeatureDef is minimal: add game-specific tuning (corpse/wreck "
                      "configuration, death feature, sounds, etc.) as needed."));
    return out.str();
}

} // namespace rme
