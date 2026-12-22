#include "scripting/ScriptTypes.h"

#include "scripting/UnitModes.h"

#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"
#include "core/Model.h"
#include "exporters/ExportUtils.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>

namespace rme {

namespace {

using export_detail::asciiLower;
using export_detail::endsWithIgnoreCase;
using export_detail::resolveExportIdentity;
using export_detail::sanitizeBaseFileName;
using export_detail::sanitizeIdentifier;
using export_detail::startsWithIgnoreCase;
using export_detail::stripLuaSuffix;
using export_detail::trimCopy;

std::string normalizedForSearch(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        if (c >= 'A' && c <= 'Z') out.push_back(static_cast<char>(c - 'A' + 'a'));
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

bool containsToken(const std::string& lower, const char* token) {
    return lower.find(token) != std::string::npos;
}

void appendFloat(std::string& out, float value) {
    if (!std::isfinite(value)) {
        out += "nan";
        return;
    }
    char buffer[64];
    const int written = std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(value));
    if (written > 0) out.append(buffer, static_cast<size_t>(written));
}

void appendInt(std::string& out, long long value) {
    out += std::to_string(value);
}

void appendBool(std::string& out, bool value) {
    out += value ? "1" : "0";
}

void appendString(std::string& out, std::string_view value) {
    out += std::to_string(value.size());
    out.push_back(':');
    out.append(value.data(), value.size());
    out.push_back(';');
}

void appendVec3(std::string& out, const Vec3& v) {
    appendFloat(out, v.x);
    out.push_back(',');
    appendFloat(out, v.y);
    out.push_back(',');
    appendFloat(out, v.z);
    out.push_back(';');
}

void appendCollision(std::string& out, const CollisionVolume& c) {
    appendInt(out, static_cast<int>(c.type));
    out.push_back(',');
    appendInt(out, static_cast<int>(c.axis));
    out.push_back(',');
    appendVec3(out, c.scales);
    appendVec3(out, c.offsets);
}

uint64_t fnv1a(const std::string& text) {
    uint64_t hash = 1469598103934665603ull;
    for (unsigned char c : text) {
        hash ^= static_cast<uint64_t>(c);
        hash *= 1099511628211ull;
    }
    return hash;
}

} // namespace

const char* pieceRoleKey(PieceRole role) {
    switch (role) {
        case PieceRole::None: return "none";
        case PieceRole::Hull: return "hull";
        case PieceRole::Turret: return "turret";
        case PieceRole::Barrel: return "barrel";
        case PieceRole::Wheel: return "wheel";
        case PieceRole::Radar: return "radar";
        case PieceRole::Track: return "track";
        case PieceRole::EffectSpawn: return "effect_spawn";
        case PieceRole::FirePoint: return "fire_point";
    }
    return "none";
}

const char* pieceRoleLabelRu(PieceRole role) {
    switch (role) {
        case PieceRole::None: return "Не назначена";
        case PieceRole::Hull: return "Корпус";
        case PieceRole::Turret: return "Башня";
        case PieceRole::Barrel: return "Ствол";
        case PieceRole::Wheel: return "Колесо";
        case PieceRole::Radar: return "Радар";
        case PieceRole::Track: return "Гусеница";
        case PieceRole::EffectSpawn: return "Точка появления эффекта";
        case PieceRole::FirePoint: return "Точка выстрела";
    }
    return "Не назначена";
}

bool parsePieceRoleKey(const std::string& key, PieceRole& out) {
    const std::string lower = normalizedForSearch(trimCopy(key));
    if (lower == "none" || lower.empty()) { out = PieceRole::None; return true; }
    if (lower == "hull" || lower == "body" || lower == "корпус") { out = PieceRole::Hull; return true; }
    if (lower == "turret" || lower == "башня") { out = PieceRole::Turret; return true; }
    if (lower == "barrel" || lower == "gun" || lower == "ствол") { out = PieceRole::Barrel; return true; }
    if (lower == "wheel" || lower == "wheels" || lower == "колесо") { out = PieceRole::Wheel; return true; }
    if (lower == "radar" || lower == "радар") { out = PieceRole::Radar; return true; }
    if (lower == "track" || lower == "tracks" || lower == "гусеница") { out = PieceRole::Track; return true; }
    if (lower == "effect_spawn" || lower == "effectspawn" || lower == "effect" ||
        lower == "точка появления эффекта") {
        out = PieceRole::EffectSpawn;
        return true;
    }
    if (lower == "fire_point" || lower == "firepoint" || lower == "muzzle" ||
        lower == "точка выстрела") {
        out = PieceRole::FirePoint;
        return true;
    }
    return false;
}

std::vector<PieceRole> allPieceRoles() {
    return {PieceRole::None, PieceRole::Hull, PieceRole::Turret, PieceRole::Barrel,
            PieceRole::Wheel, PieceRole::Radar, PieceRole::Track, PieceRole::EffectSpawn,
            PieceRole::FirePoint};
}

PieceRole inferPieceRoleFromName(const std::string& pieceName) {
    const std::string lower = normalizedForSearch(pieceName);
    if (lower.empty()) return PieceRole::None;
    if (containsToken(lower, "turret") || containsToken(lower, "башн")) return PieceRole::Turret;
    if (containsToken(lower, "barrel") || containsToken(lower, "cannon") || containsToken(lower, "gun") ||
        containsToken(lower, "ствол") || containsToken(lower, "пушк")) {
        return PieceRole::Barrel;
    }
    if (containsToken(lower, "wheel") || containsToken(lower, "колес") || containsToken(lower, "колес")) {
        return PieceRole::Wheel;
    }
    if (containsToken(lower, "radar") || containsToken(lower, "antenna") || containsToken(lower, "радар") ||
        containsToken(lower, "антенн")) {
        return PieceRole::Radar;
    }
    if (containsToken(lower, "track") || containsToken(lower, "tread") || containsToken(lower, "гусен")) {
        return PieceRole::Track;
    }
    if (containsToken(lower, "muzzle") || containsToken(lower, "fire") || containsToken(lower, "launcher") ||
        lower == "aim" || containsToken(lower, "ствол_выстрел")) {
        return PieceRole::FirePoint;
    }
    if (containsToken(lower, "fx") || containsToken(lower, "effect") || containsToken(lower, "smoke") ||
        containsToken(lower, "spawn") || containsToken(lower, "эффект")) {
        return PieceRole::EffectSpawn;
    }
    if (containsToken(lower, "hull") || lower == "base" || lower == "body" || lower == "root" ||
        containsToken(lower, "корпус")) {
        return PieceRole::Hull;
    }
    return PieceRole::None;
}

const char* scriptFileKindKey(ScriptFileKind kind) {
    switch (kind) {
        case ScriptFileKind::UnitDef: return "unit_def";
        case ScriptFileKind::UnitScript: return "unit_script";
        case ScriptFileKind::WeaponDefs: return "weapon_defs";
        case ScriptFileKind::Collision: return "collision";
        case ScriptFileKind::Animations: return "animations";
        case ScriptFileKind::FeatureDefs: return "feature_defs";
        case ScriptFileKind::Other: return "other";
    }
    return "other";
}

const char* scriptFileKindLabelRu(ScriptFileKind kind) {
    switch (kind) {
        case ScriptFileKind::UnitDef: return "UnitDef — конфигурация юнита";
        case ScriptFileKind::UnitScript: return "Unit Script — управление моделью и анимациями";
        case ScriptFileKind::WeaponDefs: return "WeaponDefs — конфигурация игрового вооружения";
        case ScriptFileKind::Collision: return "Collision — конфигурация коллизий отдельных частей";
        case ScriptFileKind::Animations: return "Animations — скрипты анимаций";
        case ScriptFileKind::FeatureDefs: return "FeatureDefs — конфигурация игровых объектов и обломков";
        case ScriptFileKind::Other: return "Другие файлы";
    }
    return "Другие файлы";
}

bool parseScriptFileKindKey(const std::string& key, ScriptFileKind& out) {
    const std::string lower = normalizedForSearch(trimCopy(key));
    if (lower == "unit_def" || lower == "unitdef" || lower == "unitdefs") { out = ScriptFileKind::UnitDef; return true; }
    if (lower == "unit_script" || lower == "unitscript") { out = ScriptFileKind::UnitScript; return true; }
    if (lower == "weapon_defs" || lower == "weapondefs") { out = ScriptFileKind::WeaponDefs; return true; }
    if (lower == "collision" || lower == "collisions") { out = ScriptFileKind::Collision; return true; }
    if (lower == "animations" || lower == "animation") { out = ScriptFileKind::Animations; return true; }
    if (lower == "feature_defs" || lower == "featuredefs" || lower == "feature") { out = ScriptFileKind::FeatureDefs; return true; }
    if (lower == "other" || lower == "custom") { out = ScriptFileKind::Other; return true; }
    return false;
}

std::vector<ScriptFileKind> allScriptFileKinds() {
    return {ScriptFileKind::UnitDef, ScriptFileKind::UnitScript, ScriptFileKind::WeaponDefs,
            ScriptFileKind::Collision, ScriptFileKind::Animations, ScriptFileKind::FeatureDefs,
            ScriptFileKind::Other};
}

void sanitizeUnitConfig(UnitConfig& config) {
    if (!std::isfinite(config.health) || config.health < 0.1f) config.health = 0.1f;
    if (!std::isfinite(config.metalCost) || config.metalCost < 0.0f) config.metalCost = 0.0f;
    if (!std::isfinite(config.energyCost) || config.energyCost < 0.0f) config.energyCost = 0.0f;
    if (!std::isfinite(config.buildTime) || config.buildTime <= 0.0f) config.buildTime = 100.0f;
    if (config.footprintX < 1) config.footprintX = 1;
    if (config.footprintZ < 1) config.footprintZ = 1;
    if (config.footprintX > 64) config.footprintX = 64;
    if (config.footprintZ > 64) config.footprintZ = 64;
    if (!std::isfinite(config.sightDistance) || config.sightDistance < 0.0f) config.sightDistance = 0.0f;
    if (!std::isfinite(config.speed) || config.speed < 0.0f) config.speed = 0.0f;
    if (!std::isfinite(config.rSpeed) || config.rSpeed < 0.0f) config.rSpeed = 0.0f;
    if (!std::isfinite(config.maxAcc) || config.maxAcc < 0.0f) config.maxAcc = 0.0f;
    if (!std::isfinite(config.maxDec) || config.maxDec < 0.0f) config.maxDec = 0.0f;
    if (!std::isfinite(config.turnRate) || config.turnRate < 0.0f) config.turnRate = 0.0f;
    config.internalName = sanitizeIdentifier(config.internalName, "unit");
    switch (config.mode) {
        case UnitMode::Building:
        case UnitMode::CombatUnit:
        case UnitMode::NonCombatUnit:
        case UnitMode::Builder:
        case UnitMode::Aircraft:
        case UnitMode::NavalUnit:
        case UnitMode::Custom:
            break;
        default:
            config.mode = UnitMode::Custom;
            break;
    }
}

ScriptFile* findScriptFile(ScriptingState& state, const std::string& path) {
    for (ScriptFile& file : state.files) {
        if (file.path == path) return &file;
    }
    return nullptr;
}

const ScriptFile* findScriptFile(const ScriptingState& state, const std::string& path) {
    for (const ScriptFile& file : state.files) {
        if (file.path == path) return &file;
    }
    return nullptr;
}

ScriptFile& ensureScriptFile(ScriptingState& state, const std::string& path, ScriptFileKind kind) {
    if (ScriptFile* existing = findScriptFile(state, path)) {
        if (existing->kind == ScriptFileKind::Other && kind != ScriptFileKind::Other) existing->kind = kind;
        return *existing;
    }
    ScriptFile file;
    file.path = path;
    file.kind = kind;
    state.files.push_back(std::move(file));
    return state.files.back();
}

bool removeScriptFile(ScriptingState& state, const std::string& path) {
    const auto it = std::find_if(state.files.begin(), state.files.end(),
                                 [&](const ScriptFile& f) { return f.path == path; });
    if (it == state.files.end()) return false;
    state.files.erase(it);
    if (state.selectedFile == path) state.selectedFile.clear();
    return true;
}

std::string computeModelFingerprint(const Model& model) {
    std::string data;
    data.reserve(4096);

    appendString(data, model.name);
    appendString(data, model.sourceFormat);
    appendString(data, model.texture1);
    appendString(data, model.texture2);

    // S3O header and manual bounds.
    appendFloat(data, model.s3o.radius);
    appendFloat(data, model.s3o.height);
    appendVec3(data, model.s3o.mid);
    appendBool(data, model.s3o.autoFit);
    appendBool(data, model.s3o.manualBounds);
    appendBool(data, model.s3o.boundsOverride.valid);
    if (model.s3o.boundsOverride.valid) {
        appendVec3(data, model.s3o.boundsOverride.min);
        appendVec3(data, model.s3o.boundsOverride.max);
    }

    // Materials and textures (bytes not needed for generator inputs; names and
    // references are what the Lua configuration depends on).
    appendInt(data, static_cast<long long>(model.materials.size()));
    for (const Material& m : model.materials) {
        appendString(data, m.name);
        appendString(data, m.colorTexture);
        appendString(data, m.otherTexture);
    }
    appendInt(data, static_cast<long long>(model.textures.size()));
    for (const TextureAsset& t : model.textures) {
        appendString(data, t.name);
        appendString(data, t.format);
        appendInt(data, t.width);
        appendInt(data, t.height);
    }

    // Pieces in preorder (Lua indices depend on hierarchy/order).
    const std::vector<PieceId> preorder = preorderPieces(model);
    appendInt(data, static_cast<long long>(preorder.size()));
    for (PieceId id : preorder) {
        const Piece* piece = model.findPiece(id);
        if (!piece) continue;
        appendInt(data, id);
        appendString(data, piece->name);
        appendInt(data, piece->parent);
        appendBool(data, piece->marker);
        appendBool(data, piece->excludedFromExport);
        appendVec3(data, piece->transform.position);
        appendVec3(data, piece->transform.scale);
        appendFloat(data, piece->transform.rotation.w);
        appendFloat(data, piece->transform.rotation.x);
        appendFloat(data, piece->transform.rotation.y);
        appendFloat(data, piece->transform.rotation.z);
        appendVec3(data, piece->restOriginLocal);
        appendCollision(data, piece->collision);
        const auto roleIt = model.scripting.pieceRoles.find(id);
        appendString(data, roleIt != model.scripting.pieceRoles.end()
                               ? pieceRoleKey(roleIt->second)
                               : pieceRoleKey(PieceRole::None));
    }

    appendCollision(data, model.unitCollision);
    appendCollision(data, model.selectionCollision);
    appendBool(data, model.usePieceCollisionVolumes);
    appendBool(data, model.usePieceSelectionVolumes);

    // Animations.
    appendInt(data, static_cast<long long>(model.animations.size()));
    for (const Animation& anim : model.animations) {
        appendString(data, anim.name);
        appendFloat(data, static_cast<float>(anim.duration));
        appendBool(data, anim.loop);
        appendInt(data, static_cast<long long>(anim.tracks.size()));
        for (const AnimationTrack& track : anim.tracks) {
            appendInt(data, track.piece);
            appendInt(data, static_cast<int>(track.channel));
            appendInt(data, static_cast<long long>(track.keyframes.size()));
            for (const Keyframe& key : track.keyframes) {
                appendFloat(data, static_cast<float>(key.time));
                appendVec3(data, key.value);
            }
        }
    }

    // Export settings relevant to generated paths/names.
    const ExportSettings& es = model.exportSettings;
    appendString(data, es.unitName);
    appendString(data, es.side);
    appendString(data, es.objectName);
    appendString(data, es.scriptName);
    appendString(data, es.modelRelativePath);
    appendString(data, es.textureDir);
    appendString(data, es.unitDefRelativePath);
    appendString(data, es.scriptRelativePath);
    appendString(data, es.collisionLuaRelativePath);
    appendBool(data, es.exportCollisionLua);
    appendBool(data, es.exportAnimationLua);
    appendBool(data, es.exportTextures);
    appendBool(data, es.useExistingScripts);

    // Unit configuration (even if not initialized, persist defaults).
    const UnitConfig u = effectiveUnitConfig(model);
    appendString(data, u.internalName);
    appendString(data, u.displayName);
    appendString(data, u.description);
    appendString(data, u.modelName);
    appendString(data, u.scriptName);
    appendString(data, u.icon);
    appendString(data, u.category);
    appendFloat(data, u.health);
    appendFloat(data, u.metalCost);
    appendFloat(data, u.energyCost);
    appendFloat(data, u.buildTime);
    appendInt(data, u.footprintX);
    appendInt(data, u.footprintZ);
    appendFloat(data, u.sightDistance);
    appendBool(data, u.canMove);
    appendString(data, u.movementClass);
    appendFloat(data, u.speed);
    appendFloat(data, u.rSpeed);
    appendFloat(data, u.maxAcc);
    appendFloat(data, u.maxDec);
    appendFloat(data, u.turnRate);
    appendBool(data, u.turnInPlace);
    appendBool(data, u.canAttack);
    appendBool(data, u.canGuard);
    appendBool(data, u.canPatrol);
    appendBool(data, u.builder);
    appendBool(data, u.reclaimable);
    appendBool(data, u.repairable);
    // Keep fingerprints of legacy/default Custom projects identical to older
    // builds while still tracking any explicit non-Custom mode change.
    if (u.mode != UnitMode::Custom) appendString(data, unitModeKey(u.mode));
    appendString(data, model.scripting.initialized ? "1" : "0");

    char hashText[40];
    const uint64_t h1 = fnv1a(data);
    const uint64_t h2 = fnv1a(std::string("rme-salt:") + data);
    std::snprintf(hashText, sizeof(hashText), "%016llx%016llx",
                  static_cast<unsigned long long>(h1), static_cast<unsigned long long>(h2));
    return std::string(hashText);
}

bool scriptFileIsStale(const Model& model, const ScriptFile& file) {
    if (!file.autoGenerated || file.excludedFromGeneration) return false;
    if (file.sourceFingerprint.empty()) return true;
    return file.sourceFingerprint != computeModelFingerprint(model);
}

bool hasStaleScriptFiles(const Model& model, const ScriptingState& scripting) {
    for (const ScriptFile& file : scripting.files) {
        if (scriptFileIsStale(model, file)) return true;
    }
    return false;
}

UnitConfig effectiveUnitConfig(const Model& model) {
    UnitConfig config = model.scripting.unit;
    if (!model.scripting.initialized) {
        // Derive identity fields from export settings just like the legacy
        // UnitDef generator did. Numeric defaults stay as UnitConfig defaults.
        const export_detail::ExportIdentity id = resolveExportIdentity(model, false);
        config.internalName = id.unitName;
        config.displayName = id.humanName;
        config.modelName = id.objectName;
        config.scriptName = id.scriptLuaPath;
    }
    if (trimCopy(config.internalName).empty()) {
        const export_detail::ExportIdentity id = resolveExportIdentity(model, false);
        config.internalName = id.unitName;
    }
    if (trimCopy(config.displayName).empty()) {
        config.displayName = effectiveUnitDisplayName(model);
    }
    if (trimCopy(config.modelName).empty()) {
        const export_detail::ExportIdentity id = resolveExportIdentity(model, false);
        config.modelName = id.objectName;
    }
    if (trimCopy(config.scriptName).empty()) {
        const export_detail::ExportIdentity id = resolveExportIdentity(model, false);
        config.scriptName = id.scriptLuaPath;
    }
    return config;
}

std::string effectiveUnitId(const Model& model) {
    const UnitConfig config = effectiveUnitConfig(model);
    if (!trimCopy(config.internalName).empty()) return sanitizeIdentifier(config.internalName, "unit");
    const export_detail::ExportIdentity id = resolveExportIdentity(model, false);
    return id.unitName;
}

std::string effectiveUnitDisplayName(const Model& model) {
    const UnitConfig& u = model.scripting.unit;
    if (model.scripting.initialized && !trimCopy(u.displayName).empty()) return trimCopy(u.displayName);
    if (!trimCopy(model.name).empty()) return export_detail::prettifyDisplayName(model.name);
    const export_detail::ExportIdentity id = resolveExportIdentity(model, false);
    return id.humanName;
}

bool normalizeScriptPath(const std::string& raw, std::string& out, std::string* error) {
    std::string text = trimCopy(raw);
    std::replace(text.begin(), text.end(), '\\', '/');
    if (text.empty()) {
        if (error) *error = "path is empty";
        return false;
    }
    if (text.find('\0') != std::string::npos) {
        if (error) *error = "path contains NUL byte";
        return false;
    }
    if (text.front() == '/') {
        if (error) *error = "absolute paths are not allowed";
        return false;
    }
    if (text.size() >= 2 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':') {
        if (error) *error = "absolute paths are not allowed";
        return false;
    }
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t slash = text.find('/', start);
        const std::string comp = slash == std::string::npos ? text.substr(start)
                                                             : text.substr(start, slash - start);
        start = slash == std::string::npos ? text.size() + 1 : slash + 1;
        if (comp.empty() || comp == ".") continue;
        if (comp == "..") {
            if (error) *error = "path must not contain '..'";
            return false;
        }
        parts.push_back(comp);
    }
    if (parts.empty()) {
        if (error) *error = "path does not name a file";
        return false;
    }
    out.clear();
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('/');
        out += parts[i];
    }
    return true;
}

std::string defaultScriptPathForKind(ScriptFileKind kind, const Model& model,
                                     const ScriptingState& scripting) {
    (void)scripting;
    const export_detail::ExportIdentity id = resolveExportIdentity(model, false);
    const std::string unit = id.unitName;
    const ExportSettings& es = model.exportSettings;

    switch (kind) {
        case ScriptFileKind::UnitDef: {
            std::string path = trimCopy(es.unitDefRelativePath);
            if (path.empty()) path = "units/" + unit + ".lua";
            if (!endsWithIgnoreCase(path, ".lua")) path += ".lua";
            return path;
        }
        case ScriptFileKind::UnitScript: {
            std::string path = trimCopy(es.scriptRelativePath);
            if (path.empty()) path = "scripts/" + id.scriptBaseName + ".lua";
            if (!endsWithIgnoreCase(path, ".lua")) path += ".lua";
            return path;
        }
        case ScriptFileKind::WeaponDefs:
            return "weapons/" + unit + "_weapons.lua";
        case ScriptFileKind::Collision: {
            std::string path = trimCopy(es.collisionLuaRelativePath);
            if (path.empty()) path = "scripts/generated/" + unit + "_collision.lua";
            if (!endsWithIgnoreCase(path, ".lua")) path += ".lua";
            return path;
        }
        case ScriptFileKind::Animations:
            return "scripts/generated/" + unit + "_animations.lua";
        case ScriptFileKind::FeatureDefs:
            return "features/" + unit + "_feature.lua";
        case ScriptFileKind::Other:
            return "scripts/" + sanitizeBaseFileName(unit + "_custom.lua", "custom.lua");
    }
    return "scripts/" + sanitizeBaseFileName(unit + ".lua", "unit.lua");
}

} // namespace rme
