#include <gtest/gtest.h>

#include "TestUtils.h"

#include "animation/Animation.h"
#include "core/CollisionVolume.h"
#include "core/Geometry.h"
#include "core/Model.h"
#include "exporters/LuaExport.h"
#include "materials/Texture.h"
#include "project/ProjectIO.h"
#include "project/ZipArchive.h"
#include "scripting/AnimationGenerator.h"
#include "scripting/CollisionGenerator.h"
#include "scripting/FeatureDefGenerator.h"
#include "scripting/GameProject.h"
#include "scripting/LuaCompletion.h"
#include "scripting/LuaSyntax.h"
#include "scripting/ScriptGenerator.h"
#include "scripting/ScriptProtection.h"
#include "scripting/ScriptTypes.h"
#include "scripting/ScriptValidator.h"
#include "scripting/UnitDefLua.h"
#include "scripting/UnitModes.h"
#include "scripting/UnitScriptGenerator.h"
#include "scripting/WeaponDefGenerator.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

// ---------------------------------------------------------------------------
// Small local helpers
// ---------------------------------------------------------------------------

std::string trimStr(std::string text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

std::string stripLineCommentOutsideStrings(const std::string& line) {
    bool inSingle = false;
    bool inDouble = false;
    bool escaped = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (escaped) {
            escaped = false;
            continue;
        }
        if ((inSingle || inDouble) && c == '\\') {
            escaped = true;
            continue;
        }
        if (!inDouble && c == '\'') {
            inSingle = !inSingle;
            continue;
        }
        if (!inSingle && c == '"') {
            inDouble = !inDouble;
            continue;
        }
        if (!inSingle && !inDouble && c == '-' && i + 1 < line.size() && line[i + 1] == '-') {
            return line.substr(0, i);
        }
    }
    return line;
}

/// Returns the right-hand side of a single-line Lua table field assignment
/// `<key> = <value>,` (ignoring comments).
std::optional<std::string> luaFieldValue(const std::string& code, const std::string& key) {
    size_t pos = 0;
    while (pos <= code.size()) {
        size_t end = code.find('\n', pos);
        if (end == std::string::npos) end = code.size();
        std::string line = code.substr(pos, end - pos);
        pos = end + 1;
        line = stripLineCommentOutsideStrings(line);
        line = trimStr(line);
        if (line.rfind(key, 0) != 0) continue;
        if (line.size() > key.size()) {
            const char next = line[key.size()];
            if (!(std::isspace(static_cast<unsigned char>(next)) || next == '=')) continue;
        }
        const size_t eq = line.find('=', key.size());
        if (eq == std::string::npos) continue;
        std::string value = trimStr(line.substr(eq + 1));
        if (!value.empty() && value.back() == ',') {
            value.pop_back();
            value = trimStr(value);
        }
        return value;
    }
    return std::nullopt;
}

bool hasLuaField(const std::string& code, const std::string& key) {
    return luaFieldValue(code, key).has_value();
}

std::optional<std::string> luaStringField(const std::string& code, const std::string& key) {
    const auto value = luaFieldValue(code, key);
    if (!value || value->size() < 2) return std::nullopt;
    if (value->front() != '"' || value->back() != '"') return std::nullopt;
    return value->substr(1, value->size() - 2);
}

std::optional<double> luaNumberField(const std::string& code, const std::string& key) {
    const auto value = luaFieldValue(code, key);
    if (!value || value->empty()) return std::nullopt;
    try {
        size_t consumed = 0;
        const double result = std::stod(*value, &consumed);
        while (consumed < value->size() &&
               std::isspace(static_cast<unsigned char>((*value)[consumed]))) {
            ++consumed;
        }
        if (consumed != value->size()) return std::nullopt;
        return result;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<bool> luaBoolField(const std::string& code, const std::string& key) {
    const auto value = luaFieldValue(code, key);
    if (!value) return std::nullopt;
    if (*value == "true") return true;
    if (*value == "false") return false;
    return std::nullopt;
}

bool expectLuaNumberNear(const std::string& code, const std::string& key, double expected,
                         double eps = 1e-3) {
    const auto value = luaNumberField(code, key);
    if (!value) {
        ADD_FAILURE() << "missing numeric Lua field '" << key << "'";
        return false;
    }
    EXPECT_NEAR(*value, expected, eps) << "field " << key;
    return true;
}

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

TextureAsset makeTestTexture(const std::string& name, uint8_t r = 200, uint8_t g = 80,
                             uint8_t b = 40) {
    TextureImage image;
    image.width = 4;
    image.height = 4;
    image.rgba.resize(4 * 4 * 4);
    for (size_t i = 0; i < 16; ++i) {
        image.rgba[i * 4 + 0] = r;
        image.rgba[i * 4 + 1] = g;
        image.rgba[i * 4 + 2] = b;
        image.rgba[i * 4 + 3] = 255;
    }
    auto result = makeTextureAsset(name, image);
    EXPECT_TRUE(result.ok());
    return result.ok() ? *result : TextureAsset{};
}

struct ScriptingFixture {
    Model model;
    PieceId turret = kInvalidPiece;
    PieceId barrel = kInvalidPiece;
    PieceId wheel = kInvalidPiece;
    PieceId radar = kInvalidPiece;
    PieceId marker = kInvalidPiece;
};

ScriptingFixture makeScriptingFixture() {
    ScriptingFixture f;
    f.model = Model::makeDefault("tank");
    f.model.root().name = "base";
    f.model.root().mesh = makeCubeMesh(1.0f);
    f.model.root().material = 0;

    Transform turretT;
    turretT.position = Vec3(0.0f, 0.5f, 0.0f);
    f.turret = addTestPiece(f.model, kRootPieceId, "turret", makeQuadMesh(1.0f, 1.0f), turretT, 0);

    Transform barrelT;
    barrelT.position = Vec3(0.0f, 0.2f, 1.0f);
    f.barrel = addTestPiece(f.model, f.turret, "barrel", makeQuadMesh(0.2f, 0.2f), barrelT, 0);

    Transform wheelT;
    wheelT.position = Vec3(1.0f, -0.5f, 0.0f);
    f.wheel = addTestPiece(f.model, kRootPieceId, "wheel_l", makeQuadMesh(0.5f, 0.5f), wheelT, 0);

    Transform radarT;
    radarT.position = Vec3(0.0f, 1.0f, -0.5f);
    f.radar = addTestPiece(f.model, f.turret, "radar", makeQuadMesh(0.3f, 0.1f), radarT, 0);

    Transform markerT;
    markerT.position = Vec3(0.0f, 0.0f, 1.5f);
    f.marker = addTestPiece(f.model, f.barrel, "fire_point", Mesh{}, markerT, -1, true);

    f.model.unitCollision.type = CollisionType::Box;
    f.model.unitCollision.axis = Axis::Y;
    f.model.unitCollision.scales = Vec3(4.0f, 2.0f, 6.0f);
    f.model.unitCollision.offsets = Vec3(0.0f, 1.0f, 0.0f);
    f.model.selectionCollision.type = CollisionType::Sphere;
    f.model.selectionCollision.axis = Axis::Y;
    f.model.selectionCollision.scales = Vec3(3.0f, 3.0f, 3.0f);
    f.model.selectionCollision.offsets = Vec3(0.0f, 0.0f, 0.0f);
    f.model.usePieceCollisionVolumes = true;
    f.model.usePieceSelectionVolumes = false;

    f.model.findPiece(f.turret)->collision.type = CollisionType::Box;
    f.model.findPiece(f.turret)->collision.scales = Vec3(2.0f, 1.5f, 2.0f);
    f.model.findPiece(f.turret)->collision.offsets = Vec3(0.0f, 0.5f, 0.0f);
    f.model.findPiece(f.barrel)->collision.type = CollisionType::Cylinder;
    f.model.findPiece(f.barrel)->collision.axis = Axis::X;
    f.model.findPiece(f.barrel)->collision.scales = Vec3(0.4f, 0.4f, 1.5f);
    f.model.findPiece(f.barrel)->collision.offsets = Vec3(0.0f, 0.0f, 0.75f);
    f.model.findPiece(f.radar)->collision.type = CollisionType::Sphere;
    f.model.findPiece(f.radar)->collision.scales = Vec3(0.6f, 0.6f, 0.6f);
    f.model.findPiece(f.radar)->collision.offsets = Vec3(0.0f, 0.2f, 0.0f);
    // wheel_l keeps Disabled per-piece collision.

    f.model.textures.push_back(makeTestTexture("unittextures/tank.png"));
    f.model.texture1 = "unittextures/tank.png";
    f.model.materials[0].colorTexture = f.model.texture1;

    Animation spin;
    spin.name = "spin";
    spin.duration = 2.0;
    spin.loop = true;
    setKeyframe(spin, f.turret, AnimationChannel::Rotation, 0.0, Vec3(0.0f, 0.0f, 0.0f));
    setKeyframe(spin, f.turret, AnimationChannel::Rotation, 2.0, Vec3(0.0f, 180.0f, 0.0f));
    f.model.animations.push_back(spin);

    ExportSettings& es = f.model.exportSettings;
    es.unitName = "tank";
    es.side = "ARM";
    es.objectName = "tank.s3o";
    es.scriptName = "tank";
    es.textureDir = "unittextures";

    ScriptingState& scripting = f.model.scripting;
    scripting.initialized = true;
    UnitConfig& u = scripting.unit;
    u.internalName = "tank";
    u.displayName = "Tank Prime";
    u.description = "Heavy tank";
    u.modelName = "tank.s3o";
    u.scriptName = "tank.lua";
    u.icon = "tank_icon";
    u.category = "ARM_TANK";
    u.health = 1234.5f;
    u.metalCost = 321.0f;
    u.energyCost = 4567.0f;
    u.buildTime = 789.0f;
    u.footprintX = 3;
    u.footprintZ = 4;
    u.sightDistance = 333.0f;
    u.canMove = true;
    u.movementClass = "TANK";
    u.speed = 42.5f;
    u.rSpeed = 180.0f;
    u.maxAcc = 2.5f;
    u.maxDec = 3.5f;
    u.turnRate = 220.0f;
    u.turnInPlace = true;
    u.canAttack = true;
    u.canGuard = false;
    u.canPatrol = true;
    u.builder = true;
    u.reclaimable = false;
    u.repairable = true;

    scripting.pieceRoles.clear();
    scripting.pieceRoles[kRootPieceId] = PieceRole::Hull;
    scripting.pieceRoles[f.turret] = PieceRole::Turret;
    scripting.pieceRoles[f.barrel] = PieceRole::Barrel;
    scripting.pieceRoles[f.wheel] = PieceRole::Wheel;
    scripting.pieceRoles[f.radar] = PieceRole::Radar;
    scripting.pieceRoles[f.marker] = PieceRole::FirePoint;
    return f;
}

void expectScriptingStateEqual(const ScriptingState& expected, const ScriptingState& actual) {
    EXPECT_EQ(actual.initialized, expected.initialized);
    EXPECT_EQ(actual.unit.internalName, expected.unit.internalName);
    EXPECT_EQ(actual.unit.displayName, expected.unit.displayName);
    EXPECT_EQ(actual.unit.description, expected.unit.description);
    EXPECT_EQ(actual.unit.modelName, expected.unit.modelName);
    EXPECT_EQ(actual.unit.scriptName, expected.unit.scriptName);
    EXPECT_EQ(actual.unit.icon, expected.unit.icon);
    EXPECT_EQ(actual.unit.category, expected.unit.category);
    EXPECT_NEAR(actual.unit.health, expected.unit.health, 1e-4f);
    EXPECT_NEAR(actual.unit.metalCost, expected.unit.metalCost, 1e-4f);
    EXPECT_NEAR(actual.unit.energyCost, expected.unit.energyCost, 1e-4f);
    EXPECT_NEAR(actual.unit.buildTime, expected.unit.buildTime, 1e-4f);
    EXPECT_EQ(actual.unit.footprintX, expected.unit.footprintX);
    EXPECT_EQ(actual.unit.footprintZ, expected.unit.footprintZ);
    EXPECT_NEAR(actual.unit.sightDistance, expected.unit.sightDistance, 1e-4f);
    EXPECT_EQ(actual.unit.canMove, expected.unit.canMove);
    EXPECT_EQ(actual.unit.movementClass, expected.unit.movementClass);
    EXPECT_NEAR(actual.unit.speed, expected.unit.speed, 1e-4f);
    EXPECT_NEAR(actual.unit.rSpeed, expected.unit.rSpeed, 1e-4f);
    EXPECT_NEAR(actual.unit.maxAcc, expected.unit.maxAcc, 1e-4f);
    EXPECT_NEAR(actual.unit.maxDec, expected.unit.maxDec, 1e-4f);
    EXPECT_NEAR(actual.unit.turnRate, expected.unit.turnRate, 1e-4f);
    EXPECT_EQ(actual.unit.turnInPlace, expected.unit.turnInPlace);
    EXPECT_EQ(actual.unit.canAttack, expected.unit.canAttack);
    EXPECT_EQ(actual.unit.canGuard, expected.unit.canGuard);
    EXPECT_EQ(actual.unit.canPatrol, expected.unit.canPatrol);
    EXPECT_EQ(actual.unit.builder, expected.unit.builder);
    EXPECT_EQ(actual.unit.reclaimable, expected.unit.reclaimable);
    EXPECT_EQ(actual.unit.repairable, expected.unit.repairable);
    EXPECT_EQ(actual.unit.mode, expected.unit.mode);

    ASSERT_EQ(actual.pieceRoles.size(), expected.pieceRoles.size());
    for (const auto& [id, role] : expected.pieceRoles) {
        const auto it = actual.pieceRoles.find(id);
        ASSERT_NE(it, actual.pieceRoles.end()) << "piece id " << id;
        EXPECT_EQ(it->second, role);
    }

    ASSERT_EQ(actual.files.size(), expected.files.size());
    for (size_t i = 0; i < expected.files.size(); ++i) {
        SCOPED_TRACE("scripting file " + std::to_string(i));
        EXPECT_EQ(actual.files[i].path, expected.files[i].path);
        EXPECT_EQ(actual.files[i].kind, expected.files[i].kind);
        EXPECT_EQ(actual.files[i].content, expected.files[i].content);
        EXPECT_EQ(actual.files[i].lastGeneratedContent, expected.files[i].lastGeneratedContent);
        EXPECT_EQ(actual.files[i].sourceFingerprint, expected.files[i].sourceFingerprint);
        EXPECT_EQ(actual.files[i].excludedFromGeneration, expected.files[i].excludedFromGeneration);
        EXPECT_EQ(actual.files[i].autoGenerated, expected.files[i].autoGenerated);
        EXPECT_EQ(actual.files[i].hasManualEdits, expected.files[i].hasManualEdits);
    }
    ASSERT_EQ(actual.backups.size(), expected.backups.size());
    for (size_t i = 0; i < expected.backups.size(); ++i) {
        EXPECT_EQ(actual.backups[i].path, expected.backups[i].path);
        EXPECT_EQ(actual.backups[i].content, expected.backups[i].content);
        EXPECT_EQ(actual.backups[i].timestamp, expected.backups[i].timestamp);
    }
    EXPECT_EQ(actual.generator.targetGameDirectory, expected.generator.targetGameDirectory);
    EXPECT_EQ(actual.generator.targetRecoilVersion, expected.generator.targetRecoilVersion);
    EXPECT_EQ(actual.generator.exportModel, expected.generator.exportModel);
    EXPECT_EQ(actual.generator.exportTextures, expected.generator.exportTextures);
    EXPECT_EQ(actual.generator.exportScripts, expected.generator.exportScripts);
    EXPECT_EQ(actual.generator.createDirectories, expected.generator.createDirectories);
    EXPECT_EQ(actual.generator.backupOverwritten, expected.generator.backupOverwritten);
    EXPECT_EQ(actual.generator.updateOnlyAutoBlocks, expected.generator.updateOnlyAutoBlocks);
    EXPECT_EQ(actual.selectedFile, expected.selectedFile);
    EXPECT_EQ(actual.selectedCategory, expected.selectedCategory);
}

std::vector<uint8_t> modifyManifest(const std::vector<uint8_t>& archive,
                                    const std::function<std::string(std::string)>& transform,
                                    bool* foundOut = nullptr) {
    auto entries = project::readZip(archive);
    if (!entries.ok()) return {};
    std::vector<project::ZipEntry> modified = *entries;
    bool found = false;
    for (project::ZipEntry& entry : modified) {
        if (entry.name != "manifest.json") continue;
        std::string text(entry.data.begin(), entry.data.end());
        text = transform(text);
        entry.data.assign(text.begin(), text.end());
        found = true;
    }
    if (foundOut) *foundOut = found;
    auto built = project::buildZip(modified);
    return built.ok() ? *built : std::vector<uint8_t>{};
}

std::string replaceAllText(std::string text, const std::string& from, const std::string& to) {
    if (from.empty()) return text;
    size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        text.replace(pos, from.size(), to);
        pos += to.size();
    }
    return text;
}

size_t skipJsonString(const std::string& text, size_t pos) {
    if (pos >= text.size() || text[pos] != '"') return pos;
    ++pos;
    while (pos < text.size()) {
        if (text[pos] == '\\') {
            pos += 2;
            continue;
        }
        if (text[pos] == '"') return pos + 1;
        ++pos;
    }
    return pos;
}

size_t skipJsonValue(const std::string& text, size_t pos) {
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) ++pos;
    if (pos >= text.size()) return pos;
    if (text[pos] == '"') return skipJsonString(text, pos);
    if (text[pos] == '{' || text[pos] == '[') {
        const char open = text[pos];
        const char close = open == '{' ? '}' : ']';
        int depth = 0;
        while (pos < text.size()) {
            const char c = text[pos];
            if (c == '"') {
                pos = skipJsonString(text, pos);
                continue;
            }
            if (c == open) ++depth;
            if (c == close) {
                --depth;
                ++pos;
                if (depth == 0) return pos;
                continue;
            }
            ++pos;
        }
        return pos;
    }
    while (pos < text.size() && text[pos] != ',' && text[pos] != '}' && text[pos] != ']') ++pos;
    return pos;
}

std::string removeJsonObjectKey(const std::string& text, const std::string& key) {
    const std::string token = "\"" + key + "\"";
    const size_t keyPos = text.find(token);
    if (keyPos == std::string::npos) return text;
    size_t colon = text.find(':', keyPos + token.size());
    if (colon == std::string::npos) return text;
    size_t valueBegin = colon + 1;
    while (valueBegin < text.size() &&
           std::isspace(static_cast<unsigned char>(text[valueBegin]))) {
        ++valueBegin;
    }
    size_t valueEnd = skipJsonValue(text, valueBegin);
    size_t eraseBegin = keyPos;
    size_t eraseEnd = valueEnd;
    size_t scan = eraseEnd;
    while (scan < text.size() && std::isspace(static_cast<unsigned char>(text[scan]))) ++scan;
    if (scan < text.size() && text[scan] == ',') {
        eraseEnd = scan + 1;
    } else {
        size_t back = eraseBegin;
        while (back > 0 && std::isspace(static_cast<unsigned char>(text[back - 1]))) --back;
        if (back > 0 && text[back - 1] == ',') eraseBegin = back - 1;
    }
    std::string result = text;
    result.erase(eraseBegin, eraseEnd - eraseBegin);
    return result;
}

std::string replaceJsonKeyValue(const std::string& text, const std::string& key,
                                const std::string& replacement) {
    const std::string token = "\"" + key + "\"";
    const size_t keyPos = text.find(token);
    if (keyPos == std::string::npos) return text;
    size_t colon = text.find(':', keyPos + token.size());
    if (colon == std::string::npos) return text;
    size_t valueBegin = colon + 1;
    while (valueBegin < text.size() &&
           std::isspace(static_cast<unsigned char>(text[valueBegin]))) {
        ++valueBegin;
    }
    const size_t valueEnd = skipJsonValue(text, valueBegin);
    return text.substr(0, valueBegin) + replacement + text.substr(valueEnd);
}

bool hasPieceDeclaration(const std::string& code, const std::string& pieceName) {
    const std::regex re("local\\s+piece_[A-Za-z0-9_]+\\s*=\\s*piece\\(\\s*\"" +
                        pieceName + "\"\\s*\\)");
    return std::regex_search(code, re);
}

} // namespace

// ---------------------------------------------------------------------------
// ScriptTypes
// ---------------------------------------------------------------------------

TEST(ScriptingTypesTest, PieceRoleKeysLabelsParseAndInference) {
    const std::vector<PieceRole> roles = allPieceRoles();
    ASSERT_FALSE(roles.empty());
    EXPECT_EQ(roles.front(), PieceRole::None);
    for (PieceRole role : roles) {
        const char* key = pieceRoleKey(role);
        ASSERT_NE(key, nullptr);
        EXPECT_FALSE(std::string(key).empty());
        PieceRole parsed = PieceRole::Hull;
        EXPECT_TRUE(parsePieceRoleKey(key, parsed));
        EXPECT_EQ(parsed, role);
        const char* label = pieceRoleLabelRu(role);
        ASSERT_NE(label, nullptr);
        EXPECT_FALSE(std::string(label).empty());
    }
    PieceRole role = PieceRole::None;
    EXPECT_FALSE(parsePieceRoleKey("not_a_real_role", role));
}

TEST(ScriptingTypesTest, PieceRoleInferenceHintsAndNoPersistedDefaults) {
    PieceRole role = PieceRole::Hull;
    EXPECT_TRUE(parsePieceRoleKey("", role));
    EXPECT_EQ(role, PieceRole::None);
    EXPECT_EQ(inferPieceRoleFromName("turret_main"), PieceRole::Turret);
    EXPECT_EQ(inferPieceRoleFromName("GunBarrel"), PieceRole::Barrel);
    EXPECT_EQ(inferPieceRoleFromName("wheel_l"), PieceRole::Wheel);
    EXPECT_EQ(inferPieceRoleFromName("radar_dish"), PieceRole::Radar);
    EXPECT_EQ(inferPieceRoleFromName("track_left"), PieceRole::Track);
    EXPECT_EQ(inferPieceRoleFromName("muzzle_point"), PieceRole::FirePoint);
    EXPECT_EQ(inferPieceRoleFromName("smoke_spawn"), PieceRole::EffectSpawn);
    EXPECT_EQ(inferPieceRoleFromName("hull"), PieceRole::Hull);
    EXPECT_EQ(inferPieceRoleFromName("unclassified_part"), PieceRole::None);

    Model model = Model::makeDefault("HintUnit");
    addTestPiece(model, kRootPieceId, "turret", makeQuadMesh());
    addTestPiece(model, kRootPieceId, "wheel", makeQuadMesh());
    // Inference is only a UI hint; model/scripting state stays untouched.
    EXPECT_TRUE(model.scripting.pieceRoles.empty());
    ScriptingState state = model.scripting;
    (void)generateScriptContent(ScriptFileKind::UnitScript, model, state);
    EXPECT_TRUE(state.pieceRoles.empty());
    EXPECT_TRUE(model.scripting.pieceRoles.empty());
}

TEST(ScriptingTypesTest, FileKindsDefaultPathsAndPathNormalization) {
    const std::vector<ScriptFileKind> kinds = allScriptFileKinds();
    ASSERT_EQ(kinds.size(), 7u);
    for (ScriptFileKind kind : kinds) {
        const char* key = scriptFileKindKey(kind);
        ASSERT_NE(key, nullptr);
        EXPECT_FALSE(std::string(key).empty());
        ScriptFileKind parsed = ScriptFileKind::Other;
        EXPECT_TRUE(parseScriptFileKindKey(key, parsed));
        EXPECT_EQ(parsed, kind);
        const char* label = scriptFileKindLabelRu(kind);
        ASSERT_NE(label, nullptr);
        EXPECT_FALSE(std::string(label).empty());
    }
    ScriptFileKind parsedKind = ScriptFileKind::Other;
    EXPECT_FALSE(parseScriptFileKindKey("unknown-kind", parsedKind));

    ScriptingFixture f = makeScriptingFixture();
    const Model& model = f.model;
    const ScriptingState& state = model.scripting;
    EXPECT_EQ(defaultScriptPathForKind(ScriptFileKind::UnitDef, model, state), "units/tank.lua");
    EXPECT_EQ(defaultScriptPathForKind(ScriptFileKind::UnitScript, model, state), "scripts/tank.lua");
    EXPECT_EQ(defaultScriptPathForKind(ScriptFileKind::WeaponDefs, model, state),
              "weapons/tank_weapons.lua");
    EXPECT_EQ(defaultScriptPathForKind(ScriptFileKind::Collision, model, state),
              "scripts/generated/tank_collision.lua");
    EXPECT_EQ(defaultScriptPathForKind(ScriptFileKind::Animations, model, state),
              "scripts/generated/tank_animations.lua");
    EXPECT_EQ(defaultScriptPathForKind(ScriptFileKind::FeatureDefs, model, state),
              "features/tank_feature.lua");
    const std::string otherPath = defaultScriptPathForKind(ScriptFileKind::Other, model, state);
    EXPECT_TRUE(otherPath.rfind("scripts/", 0) == 0) << otherPath;
    EXPECT_TRUE(otherPath.size() > 4 && otherPath.substr(otherPath.size() - 4) == ".lua") << otherPath;

    Model custom = model;
    custom.exportSettings.unitDefRelativePath = "custom/defs/tank";
    custom.exportSettings.scriptRelativePath = "custom/scripts/tank_ctrl";
    custom.exportSettings.collisionLuaRelativePath = "custom/coll";
    EXPECT_EQ(defaultScriptPathForKind(ScriptFileKind::UnitDef, custom, custom.scripting),
              "custom/defs/tank.lua");
    EXPECT_EQ(defaultScriptPathForKind(ScriptFileKind::UnitScript, custom, custom.scripting),
              "custom/scripts/tank_ctrl.lua");
    EXPECT_EQ(defaultScriptPathForKind(ScriptFileKind::Collision, custom, custom.scripting),
              "custom/coll.lua");

    std::string out;
    std::string error;
    EXPECT_TRUE(normalizeScriptPath("  units\\tank.lua  ", out, &error));
    EXPECT_EQ(out, "units/tank.lua");
    EXPECT_TRUE(error.empty());
    EXPECT_TRUE(normalizeScriptPath("./units//sub/./tank.lua", out));
    EXPECT_EQ(out, "units/sub/tank.lua");
    EXPECT_FALSE(normalizeScriptPath("/abs/tank.lua", out, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(normalizeScriptPath("C:\\abs\\tank.lua", out, &error));
    EXPECT_FALSE(normalizeScriptPath("units/../escape.lua", out, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(normalizeScriptPath("units/..", out, &error));
    EXPECT_FALSE(normalizeScriptPath("", out, &error));
    EXPECT_FALSE(normalizeScriptPath("   ", out, &error));
    std::string withNul = "units/a";
    withNul.push_back('\0');
    withNul += "b.lua";
    EXPECT_FALSE(normalizeScriptPath(withNul, out, &error));

    ScriptingState state2;
    ScriptFile& a = ensureScriptFile(state2, "units/a.lua", ScriptFileKind::Other);
    a.content = "a";
    ScriptFile& a2 = ensureScriptFile(state2, "units/a.lua", ScriptFileKind::UnitDef);
    EXPECT_EQ(&a, &a2);
    EXPECT_EQ(a2.kind, ScriptFileKind::UnitDef);
    ensureScriptFile(state2, "scripts/b.lua", ScriptFileKind::UnitScript);
    state2.selectedFile = "units/a.lua";
    EXPECT_NE(findScriptFile(state2, "units/a.lua"), nullptr);
    EXPECT_EQ(findScriptFile(static_cast<const ScriptingState&>(state2), "missing.lua"), nullptr);
    EXPECT_TRUE(removeScriptFile(state2, "units/a.lua"));
    EXPECT_FALSE(removeScriptFile(state2, "units/a.lua"));
    EXPECT_TRUE(state2.selectedFile.empty());
}

TEST(ScriptingTypesTest, FingerprintTracksModelDataAndIgnoresScriptingFiles) {
    ScriptingFixture f = makeScriptingFixture();
    const Model base = f.model;
    const std::string fingerprint = computeModelFingerprint(base);
    EXPECT_FALSE(fingerprint.empty());
    EXPECT_EQ(fingerprint, computeModelFingerprint(base));

    Model m = base;
    EXPECT_EQ(computeModelFingerprint(m), fingerprint);

    // Scripting workspace contents and UI selection do not affect the fingerprint.
    m.scripting.files.push_back(
        {"units/custom.lua", ScriptFileKind::Other, "-- custom", "-- gen", fingerprint, false,
         true, true});
    m.scripting.selectedFile = "units/custom.lua";
    m.scripting.selectedCategory = "unit_def";
    m.scripting.backups.push_back({"units/tank.lua", "old", "2026-01-01T00:00:00Z"});
    EXPECT_EQ(computeModelFingerprint(m), fingerprint);

    // Hierarchy change.
    m = base;
    {
        Piece* turret = m.findPiece(f.turret);
        ASSERT_NE(turret, nullptr);
        turret->children.erase(
            std::remove(turret->children.begin(), turret->children.end(), f.barrel),
            turret->children.end());
        Piece* barrel = m.findPiece(f.barrel);
        ASSERT_NE(barrel, nullptr);
        barrel->parent = kRootPieceId;
        m.root().children.push_back(f.barrel);
    }
    EXPECT_NE(computeModelFingerprint(m), fingerprint);

    // Pivot / transform change.
    m = base;
    m.findPiece(f.turret)->transform.position.x += 0.25f;
    EXPECT_NE(computeModelFingerprint(m), fingerprint);

    // Collision change.
    m = base;
    m.findPiece(f.barrel)->collision.scales.z += 0.5f;
    EXPECT_NE(computeModelFingerprint(m), fingerprint);
    m = base;
    m.usePieceCollisionVolumes = false;
    EXPECT_NE(computeModelFingerprint(m), fingerprint);

    // Animation change.
    m = base;
    setKeyframe(m.animations[0], f.barrel, AnimationChannel::Rotation, 1.0, Vec3(0, 45, 0));
    EXPECT_NE(computeModelFingerprint(m), fingerprint);

    // Unit configuration and piece roles change.
    m = base;
    m.scripting.unit.health += 10.0f;
    EXPECT_NE(computeModelFingerprint(m), fingerprint);
    m = base;
    m.scripting.pieceRoles[f.wheel] = PieceRole::Track;
    EXPECT_NE(computeModelFingerprint(m), fingerprint);
}

TEST(ScriptingTypesTest, ScriptFileStalenessAndEffectiveConfig) {
    ScriptingFixture f = makeScriptingFixture();
    Model m = f.model;
    const std::string fingerprint = computeModelFingerprint(m);

    ScriptFile generated;
    generated.path = "units/tank.lua";
    generated.autoGenerated = true;
    generated.sourceFingerprint = fingerprint;
    EXPECT_FALSE(scriptFileIsStale(m, generated));

    ScriptFile noFingerprint = generated;
    noFingerprint.sourceFingerprint.clear();
    EXPECT_TRUE(scriptFileIsStale(m, noFingerprint));

    Model changed = m;
    changed.scripting.unit.speed += 1.0f;
    EXPECT_TRUE(scriptFileIsStale(changed, generated));

    ScriptFile excluded = generated;
    excluded.excludedFromGeneration = true;
    EXPECT_FALSE(scriptFileIsStale(changed, excluded));

    ScriptFile manual = generated;
    manual.autoGenerated = false;
    EXPECT_FALSE(scriptFileIsStale(changed, manual));

    ScriptingState state = m.scripting;
    state.files.clear();
    state.files.push_back(generated);
    EXPECT_FALSE(hasStaleScriptFiles(m, state));
    state.files[0].sourceFingerprint = "stale-fingerprint";
    EXPECT_TRUE(hasStaleScriptFiles(m, state));

    Model legacy = Model::makeDefault("legacy_tank");
    legacy.exportSettings.unitName = "legacy_unit";
    legacy.exportSettings.scriptName = "legacy_script";
    legacy.exportSettings.objectName = "legacy_model.s3o";
    legacy.scripting.initialized = false;
    const UnitConfig effective = effectiveUnitConfig(legacy);
    EXPECT_EQ(effective.internalName, "legacy_unit");
    EXPECT_EQ(effective.modelName, "legacy_model.s3o");
    EXPECT_EQ(effective.scriptName, "legacy_script.lua");
    EXPECT_EQ(effectiveUnitId(legacy), "legacy_unit");
    EXPECT_FALSE(effectiveUnitDisplayName(legacy).empty());

    UnitConfig bad;
    bad.health = -5.0f;
    bad.metalCost = -1.0f;
    bad.buildTime = 0.0f;
    bad.footprintX = 0;
    bad.footprintZ = 1000;
    bad.speed = std::numeric_limits<float>::quiet_NaN();
    bad.internalName = "Bad Name!";
    sanitizeUnitConfig(bad);
    EXPECT_GT(bad.health, 0.0f);
    EXPECT_GE(bad.metalCost, 0.0f);
    EXPECT_GT(bad.buildTime, 0.0f);
    EXPECT_GE(bad.footprintX, 1);
    EXPECT_LE(bad.footprintZ, 64);
    EXPECT_TRUE(std::isfinite(bad.speed));
    EXPECT_FALSE(bad.internalName.empty());
}

// ---------------------------------------------------------------------------
// LuaSyntax static analysis
// ---------------------------------------------------------------------------

TEST(ScriptingSyntaxTest, ValidLuaConstructsTokenizeAndParse) {
    const std::string valid = R"LUA(
-- line comment
--[[ long
     comment ]]
local unitDef = {
    name = "tank",
    health = 0xFF,
    speed = 12.5,
    ratio = 1e-3,
    negative = -42,
    text = [[long
string]],
    nested = [=[contains ]] inside]=],
    table = { [1] = true, false, nil },
    callback = function(a, b)
        if a and not b then
            return a + b * 2
        elseif a or b then
            return 0
        else
            return 1
        end
    end,
}
local function typed(x)
    return x
end
for i = 1, 10 do
    unitDef.health = unitDef.health + i
end
while false do
    break
end
repeat
    local y = 1
until y == 1
do
    local z = typed(5)
end
if unitDef.health > 0 then
    return { tank = unitDef }
end
return nil
)LUA";
    const std::vector<LuaToken> tokens = tokenizeLua(valid);
    ASSERT_FALSE(tokens.empty());
    EXPECT_EQ(tokens.back().kind, LuaTokenKind::Eof);
    bool sawKeyword = false;
    bool sawNumber = false;
    bool sawString = false;
    bool sawSymbol = false;
    for (const LuaToken& token : tokens) {
        if (token.kind == LuaTokenKind::Keyword && token.text == "local") sawKeyword = true;
        if (token.kind == LuaTokenKind::Number && token.text == "12.5") sawNumber = true;
        if (token.kind == LuaTokenKind::String && contains(token.text, "long")) sawString = true;
        if (token.kind == LuaTokenKind::Symbol && token.text == "=") sawSymbol = true;
    }
    EXPECT_TRUE(sawKeyword);
    EXPECT_TRUE(sawNumber);
    EXPECT_TRUE(sawString);
    EXPECT_TRUE(sawSymbol);
    for (const LuaToken& token : tokens) {
        EXPECT_GE(token.line, 1);
        EXPECT_GE(token.column, 1);
        if (token.kind != LuaTokenKind::Eof) {
            EXPECT_LT(token.offset, valid.size());
        }
    }

    const LuaSyntaxResult result = parseLuaSyntax(valid);
    EXPECT_TRUE(result.ok) << (result.errors.empty() ? "" : result.errors[0].message);
    EXPECT_TRUE(result.errors.empty());

    const std::vector<LuaToken> badTokens = tokenizeLua("local x = @\nlocal s = \"unterminated");
    EXPECT_FALSE(badTokens.empty());
    const LuaSyntaxResult badResult = parseLuaSyntax("local x = @\n");
    EXPECT_FALSE(badResult.ok);
    EXPECT_FALSE(badResult.errors.empty());
}

TEST(ScriptingSyntaxTest, ErrorsReportAccurateLine) {
    auto expectErrorAtLine = [](const std::string& code, int line, const std::string& messageHint) {
        const LuaSyntaxResult result = parseLuaSyntax(code);
        EXPECT_FALSE(result.ok) << code;
        bool foundLine = false;
        bool foundHint = messageHint.empty();
        int previousLine = 0;
        for (const LuaSyntaxError& error : result.errors) {
            EXPECT_GE(error.line, 1);
            EXPECT_GE(error.column, 1);
            EXPECT_GE(error.line, previousLine);
            previousLine = error.line;
            if (error.line == line) foundLine = true;
            if (!messageHint.empty() && contains(error.message, messageHint)) foundHint = true;
            EXPECT_FALSE(error.message.empty());
        }
        EXPECT_TRUE(foundLine) << "expected error on line " << line << " for:\n"
                               << code << "errors:\n"
                               << (result.errors.empty() ? std::string("<none>")
                                                         : result.errors[0].message);
        EXPECT_TRUE(foundHint) << "expected message hint '" << messageHint << "' for:\n"
                               << code;
    };

    // Unclosed string on line 2.
    expectErrorAtLine("local a = 1\nlocal s = \"unterminated\nreturn a\n", 2, "string");
    // Bad token on line 2.
    expectErrorAtLine("local a = 1\nlocal b = @\n", 2, "");
    // Unbalanced parenthesis: parser reports the opening line of '('.
    expectErrorAtLine("local a = 1\nlocal b = (2 + 3\nprint(b)\n", 2, ")");
    // Missing end for block opened on line 2: reports the opening line.
    expectErrorAtLine("local a = 1\nif a then\n    a = 2\n", 2, "end");
    // Unbalanced table braces report the opening line of '{'.
    expectErrorAtLine("local t = {\n    a = 1,\n", 1, "}");
}

TEST(ScriptingSyntaxTest, StaticAnalysisNeverExecutesLua) {
    TempDir tmp("scripting_static_");
    const std::string marker = tmp.file("marker.txt");
    const std::string code = "os.execute(\"touch '" + marker + "'\")\n"
                             "local p = piece(\"missing_piece\")\n"
                             "while true do end\n";
    const LuaSyntaxResult parsed = parseLuaSyntax(code);
    EXPECT_TRUE(parsed.ok);
    const auto tokens = tokenizeLua(code);
    EXPECT_FALSE(tokens.empty());

    ScriptingFixture f = makeScriptingFixture();
    ScriptingState state = f.model.scripting;
    ensureScriptFile(state, "scripts/evil.lua", ScriptFileKind::UnitScript).content = code;
    ensureScriptFile(state, "scripts/exit.lua", ScriptFileKind::Other).content =
        "os.exit(1)\nreturn nil\n";
    const auto bufferDiags = validateLuaBuffer(f.model, state, "scripts/evil.lua", code);
    EXPECT_FALSE(bufferDiags.empty());
    const auto allDiags = validateScriptConfiguration(f.model, state);
    EXPECT_FALSE(allDiags.empty());
    EXPECT_FALSE(fileExists(marker)) << "Lua code must never be executed by static analysis";
}

// ---------------------------------------------------------------------------
// UnitDef generator (LuaExport) and UnitDefLua visual form
// ---------------------------------------------------------------------------

TEST(ScriptingUnitDefTest, GeneratorEmitsUnitConfigFieldsMarkersAndCollisionKeys) {
    ScriptingFixture f = makeScriptingFixture();
    f.model.scripting.unit.canMove = false;
    f.model.scripting.unit.canGuard = true;
    f.model.scripting.unit.canPatrol = false;
    f.model.scripting.unit.builder = false;
    f.model.scripting.unit.reclaimable = true;
    f.model.scripting.unit.repairable = false;
    f.model.scripting.unit.turnInPlace = false;

    std::vector<Diagnostic> diags;
    const Model& model = f.model;
    const GeneratedScript gen =
        generateScriptContent(ScriptFileKind::UnitDef, model, model.scripting);
    ASSERT_EQ(gen.kind, ScriptFileKind::UnitDef);
    EXPECT_EQ(gen.path, "units/tank.lua");
    ASSERT_FALSE(gen.content.empty());
    expectLuaValid(gen.content);

    EXPECT_TRUE(contains(gen.content, kAutoBeginPrefix));
    EXPECT_TRUE(contains(gen.content, kAutoEndMarker));
    EXPECT_TRUE(hasAutoGeneratedBlocks(gen.content));

    EXPECT_EQ(luaStringField(gen.content, "name"), std::optional<std::string>("tank"));
    EXPECT_EQ(luaStringField(gen.content, "humanName"), std::optional<std::string>("Tank Prime"));
    EXPECT_EQ(luaStringField(gen.content, "description"), std::optional<std::string>("Heavy tank"));
    EXPECT_EQ(luaStringField(gen.content, "side"), std::optional<std::string>("ARM"));
    EXPECT_EQ(luaStringField(gen.content, "objectname"), std::optional<std::string>("tank.s3o"));
    EXPECT_EQ(luaStringField(gen.content, "script"), std::optional<std::string>("tank.lua"));
    EXPECT_EQ(luaStringField(gen.content, "buildPic"), std::optional<std::string>("tank_icon"));
    EXPECT_EQ(luaStringField(gen.content, "category"), std::optional<std::string>("ARM_TANK"));
    EXPECT_EQ(luaStringField(gen.content, "movementClass"), std::optional<std::string>("TANK"));
    expectLuaNumberNear(gen.content, "health", 1234.5);
    expectLuaNumberNear(gen.content, "metalCost", 321.0);
    expectLuaNumberNear(gen.content, "energyCost", 4567.0);
    expectLuaNumberNear(gen.content, "buildTime", 789.0);
    expectLuaNumberNear(gen.content, "footprintX", 3.0);
    expectLuaNumberNear(gen.content, "footprintZ", 4.0);
    expectLuaNumberNear(gen.content, "sightDistance", 333.0);
    expectLuaNumberNear(gen.content, "speed", 42.5);
    expectLuaNumberNear(gen.content, "rSpeed", 180.0);
    expectLuaNumberNear(gen.content, "maxAcc", 2.5);
    expectLuaNumberNear(gen.content, "maxDec", 3.5);
    expectLuaNumberNear(gen.content, "turnRate", 220.0);
    EXPECT_EQ(luaBoolField(gen.content, "canMove"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(gen.content, "turnInPlace"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(gen.content, "canAttack"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(gen.content, "canGuard"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(gen.content, "canPatrol"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(gen.content, "builder"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(gen.content, "reclaimable"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(gen.content, "repairable"), std::optional<bool>(false));

    EXPECT_EQ(luaStringField(gen.content, "collisionVolumeType"), std::optional<std::string>("Box"));
    EXPECT_EQ(luaStringField(gen.content, "selectionVolumeType"), std::optional<std::string>("Sphere"));
    EXPECT_TRUE(hasLuaField(gen.content, "collisionVolumeScales"));
    EXPECT_TRUE(hasLuaField(gen.content, "collisionVolumeOffsets"));
    EXPECT_TRUE(hasLuaField(gen.content, "selectionVolumeScales"));
    EXPECT_EQ(luaBoolField(gen.content, "usePieceCollisionVolumes"), std::optional<bool>(true));

    // Escaped string values stay valid Lua.
    Model escaped = model;
    escaped.scripting.unit.displayName = "Tank \"Prime\"\nLine";
    escaped.scripting.unit.description = "path\\to\\file";
    const GeneratedScript escapedGen =
        generateScriptContentForPath(ScriptFileKind::UnitDef, "custom/units/tank.lua", escaped,
                                     escaped.scripting);
    EXPECT_EQ(escapedGen.path, "custom/units/tank.lua");
    expectLuaValid(escapedGen.content);
    const auto human = luaFieldValue(escapedGen.content, "humanName");
    ASSERT_TRUE(human.has_value());
    EXPECT_TRUE(contains(*human, "\\\""));
    EXPECT_TRUE(contains(*human, "\\n"));

    // Collision fields from the legacy generator also remain valid Lua.
    std::vector<Diagnostic> legacyDiags;
    const std::string legacy = generateUnitDefLua(model, &legacyDiags);
    expectLuaValid(legacy);
    EXPECT_TRUE(hasLuaField(legacy, "collisionVolumeType"));
}

TEST(ScriptingUnitDefTest, DisabledCollisionOmitsKeysWithoutDisabledType) {
    ScriptingFixture f = makeScriptingFixture();
    f.model.unitCollision.type = CollisionType::Disabled;
    f.model.selectionCollision.type = CollisionType::Disabled;
    f.model.usePieceCollisionVolumes = false;

    std::vector<Diagnostic> diags;
    const GeneratedScript gen =
        generateScriptContent(ScriptFileKind::UnitDef, f.model, f.model.scripting);
    for (const Diagnostic& d : gen.diagnostics) diags.push_back(d);
    expectLuaValid(gen.content);
    EXPECT_EQ(gen.content.find("Disabled"), std::string::npos);
    EXPECT_FALSE(hasLuaField(gen.content, "collisionVolumeType"));
    EXPECT_FALSE(hasLuaField(gen.content, "collisionVolumeScales"));
    EXPECT_FALSE(hasLuaField(gen.content, "collisionVolumeOffsets"));
    EXPECT_FALSE(hasLuaField(gen.content, "selectionVolumeType"));
    EXPECT_FALSE(hasLuaField(gen.content, "selectionVolumeScales"));
    EXPECT_EQ(luaBoolField(gen.content, "usePieceCollisionVolumes"), std::optional<bool>(false));
    EXPECT_TRUE(hasWarning(diags)) << joinDiagnostics(diags);
}

TEST(ScriptingUnitDefLuaTest, ParsesGeneratedUnitDefValues) {
    ScriptingFixture f = makeScriptingFixture();
    const std::string code =
        generateScriptContent(ScriptFileKind::UnitDef, f.model, f.model.scripting).content;
    ASSERT_FALSE(code.empty());
    const ParsedUnitDef parsed = parseUnitDefLuaForVisual(code, f.model);
    EXPECT_TRUE(parsed.safeToEdit) << parsed.reason;
    EXPECT_TRUE(parsed.foundUnitDefTable);
    EXPECT_TRUE(parsed.reason.empty());
    EXPECT_EQ(parsed.config.internalName, "tank");
    EXPECT_EQ(parsed.config.displayName, "Tank Prime");
    EXPECT_EQ(parsed.config.description, "Heavy tank");
    EXPECT_EQ(parsed.config.modelName, "tank.s3o");
    EXPECT_EQ(parsed.config.scriptName, "tank.lua");
    EXPECT_EQ(parsed.config.icon, "tank_icon");
    EXPECT_EQ(parsed.config.category, "ARM_TANK");
    EXPECT_NEAR(parsed.config.health, 1234.5f, 1e-3f);
    EXPECT_NEAR(parsed.config.metalCost, 321.0f, 1e-3f);
    EXPECT_NEAR(parsed.config.energyCost, 4567.0f, 1e-3f);
    EXPECT_NEAR(parsed.config.buildTime, 789.0f, 1e-3f);
    EXPECT_EQ(parsed.config.footprintX, 3);
    EXPECT_EQ(parsed.config.footprintZ, 4);
    EXPECT_NEAR(parsed.config.sightDistance, 333.0f, 1e-3f);
    EXPECT_TRUE(parsed.config.canMove);
    EXPECT_EQ(parsed.config.movementClass, "TANK");
    EXPECT_NEAR(parsed.config.speed, 42.5f, 1e-3f);
    EXPECT_NEAR(parsed.config.rSpeed, 180.0f, 1e-3f);
    EXPECT_NEAR(parsed.config.maxAcc, 2.5f, 1e-3f);
    EXPECT_NEAR(parsed.config.maxDec, 3.5f, 1e-3f);
    EXPECT_NEAR(parsed.config.turnRate, 220.0f, 1e-3f);
    EXPECT_TRUE(parsed.config.turnInPlace);
    EXPECT_TRUE(parsed.config.canAttack);
    EXPECT_FALSE(parsed.config.canGuard);
    EXPECT_TRUE(parsed.config.canPatrol);
    EXPECT_TRUE(parsed.config.builder);
    EXPECT_FALSE(parsed.config.reclaimable);
    EXPECT_TRUE(parsed.config.repairable);
}

TEST(ScriptingUnitDefLuaTest, UpdatePreservesCustomCodeCommentsAndFunctions) {
    const std::string customCode = R"LUA(-- Manual header comment
local function customHelper(unitID)
    return unitID
end

local unitDef = {
    -- Managed fields below
    name = "tank",
    humanName = "Old Name",
    description = "Old description",
    side = "ARM",
    objectname = "old.s3o",
    script = "old.lua",
    buildPic = "old_icon",
    category = "OLD_CAT",
    health = 100,
    metalCost = 100,
    energyCost = 1000,
    buildTime = 100,
    footprintX = 2,
    footprintZ = 2,
    sightDistance = 100,
    canMove = true,
    movementClass = "OLD_MOVE",
    speed = 10,
    rSpeed = 10,
    maxAcc = 1,
    maxDec = 1,
    turnRate = 300,
    turnInPlace = false,
    canAttack = true,
    canGuard = true,
    canPatrol = true,
    builder = false,
    reclaimable = true,
    repairable = true,
    -- custom comment inside table
    customField = "keep me",
    nested = { a = 1, label = "custom" },
    onCreated = function(unitID)
        return customHelper(unitID)
    end,
}

-- custom code outside the table
local function extra()
    return customHelper(1)
end

return { tank = unitDef }
)LUA";

    ScriptingFixture f = makeScriptingFixture();
    UnitConfig updated = f.model.scripting.unit;
    updated.displayName = "Tank \"Prime\" II";
    updated.description = "Updated \"heavy\" tank";
    updated.modelName = "tank_v2.s3o";
    updated.scriptName = "tank_v2.lua";
    updated.icon = "tank_icon_v2";
    updated.category = "ARM_ADV_TANK";
    updated.health = 2222.5f;
    updated.metalCost = 333.0f;
    updated.energyCost = 4444.0f;
    updated.buildTime = 555.0f;
    updated.footprintX = 5;
    updated.footprintZ = 6;
    updated.sightDistance = 777.0f;
    updated.canMove = false;
    updated.movementClass = "HOVER";
    updated.speed = 55.5f;
    updated.rSpeed = 99.0f;
    updated.maxAcc = 3.5f;
    updated.maxDec = 4.5f;
    updated.turnRate = 180.0f;
    updated.turnInPlace = true;
    updated.canAttack = false;
    updated.canGuard = false;
    updated.canPatrol = true;
    updated.builder = true;
    updated.reclaimable = false;
    updated.repairable = true;

    std::string out;
    std::vector<Diagnostic> diags;
    ASSERT_TRUE(updateUnitDefLuaFields(customCode, updated, f.model, out, &diags))
        << joinDiagnostics(diags);
    expectLuaValid(out);
    EXPECT_TRUE(contains(out, "-- Manual header comment"));
    EXPECT_TRUE(contains(out, "local function customHelper(unitID)"));
    EXPECT_TRUE(contains(out, "-- custom comment inside table"));
    EXPECT_TRUE(contains(out, "customField = \"keep me\""));
    EXPECT_TRUE(contains(out, "nested = { a = 1, label = \"custom\" }"));
    EXPECT_TRUE(contains(out, "onCreated = function(unitID)"));
    EXPECT_TRUE(contains(out, "return customHelper(unitID)"));
    EXPECT_TRUE(contains(out, "-- custom code outside the table"));
    EXPECT_TRUE(contains(out, "local function extra()"));
    EXPECT_TRUE(contains(out, "return { tank = unitDef }"));

    EXPECT_EQ(luaStringField(out, "name"), std::optional<std::string>("tank"));
    const auto human = luaFieldValue(out, "humanName");
    ASSERT_TRUE(human.has_value());
    EXPECT_TRUE(contains(*human, "Tank \\\"Prime\\\" II")) << *human;
    const auto description = luaFieldValue(out, "description");
    ASSERT_TRUE(description.has_value());
    EXPECT_TRUE(contains(*description, "Updated \\\"heavy\\\" tank")) << *description;
    EXPECT_EQ(luaStringField(out, "objectname"), std::optional<std::string>("tank_v2.s3o"));
    EXPECT_EQ(luaStringField(out, "script"), std::optional<std::string>("tank_v2.lua"));
    EXPECT_EQ(luaStringField(out, "buildPic"), std::optional<std::string>("tank_icon_v2"));
    EXPECT_EQ(luaStringField(out, "category"), std::optional<std::string>("ARM_ADV_TANK"));
    EXPECT_EQ(luaStringField(out, "movementClass"), std::optional<std::string>("HOVER"));
    expectLuaNumberNear(out, "health", 2222.5);
    expectLuaNumberNear(out, "metalCost", 333.0);
    expectLuaNumberNear(out, "energyCost", 4444.0);
    expectLuaNumberNear(out, "buildTime", 555.0);
    expectLuaNumberNear(out, "footprintX", 5.0);
    expectLuaNumberNear(out, "footprintZ", 6.0);
    expectLuaNumberNear(out, "sightDistance", 777.0);
    expectLuaNumberNear(out, "speed", 55.5);
    expectLuaNumberNear(out, "rSpeed", 99.0);
    expectLuaNumberNear(out, "maxAcc", 3.5);
    expectLuaNumberNear(out, "maxDec", 4.5);
    expectLuaNumberNear(out, "turnRate", 180.0);
    EXPECT_EQ(luaBoolField(out, "canMove"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(out, "turnInPlace"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(out, "canAttack"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(out, "canGuard"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(out, "canPatrol"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(out, "builder"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(out, "reclaimable"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(out, "repairable"), std::optional<bool>(true));

    const ParsedUnitDef reparsed = parseUnitDefLuaForVisual(out, f.model);
    if (reparsed.safeToEdit) {
        EXPECT_EQ(reparsed.config.health, 2222.5f);
        EXPECT_EQ(reparsed.config.displayName, "Tank \"Prime\" II");
    }

    // No changes still keeps all custom content.
    std::string unchanged;
    std::vector<Diagnostic> unchangedDiags;
    EXPECT_TRUE(updateUnitDefLuaFields(out, updated, f.model, unchanged, &unchangedDiags));
    EXPECT_TRUE(contains(unchanged, "customField = \"keep me\""));
    EXPECT_TRUE(contains(unchanged, "-- custom code outside the table"));

    // Empty source generates a fresh UnitDef from the config.
    std::string fresh;
    std::vector<Diagnostic> freshDiags;
    ASSERT_TRUE(updateUnitDefLuaFields("", updated, f.model, fresh, &freshDiags));
    ASSERT_FALSE(fresh.empty());
    expectLuaValid(fresh);
    EXPECT_EQ(luaStringField(fresh, "name"), std::optional<std::string>("tank"));
    expectLuaNumberNear(fresh, "health", 2222.5);
    expectLuaNumberNear(fresh, "speed", 55.5);
    EXPECT_EQ(luaBoolField(fresh, "canMove"), std::optional<bool>(false));
    EXPECT_EQ(luaStringField(fresh, "movementClass"), std::optional<std::string>("HOVER"));
}

TEST(ScriptingUnitModesTest, BuildingDefaultsToImmobileAndEmitsNoModeKeys) {
    EXPECT_STREQ(unitModeKey(UnitMode::Building), "building");
    EXPECT_STREQ(unitModeKey(UnitMode::CombatUnit), "combat_unit");
    EXPECT_STREQ(unitModeKey(UnitMode::NonCombatUnit), "non_combat_unit");
    EXPECT_STREQ(unitModeKey(UnitMode::Builder), "builder");
    EXPECT_STREQ(unitModeKey(UnitMode::Aircraft), "aircraft");
    EXPECT_STREQ(unitModeKey(UnitMode::NavalUnit), "naval_unit");
    EXPECT_STREQ(unitModeKey(UnitMode::Custom), "custom");

    UnitMode parsed = UnitMode::Custom;
    EXPECT_TRUE(parseUnitModeKey("building", parsed));
    EXPECT_EQ(parsed, UnitMode::Building);
    EXPECT_TRUE(parseUnitModeKey("non_combat_unit", parsed));
    EXPECT_EQ(parsed, UnitMode::NonCombatUnit);
    EXPECT_FALSE(parseUnitModeKey("not_a_mode", parsed));

    ScriptingFixture f = makeScriptingFixture();
    f.model.scripting.unit = applyUnitModeDefaults(f.model.scripting.unit, UnitMode::Building);
    EXPECT_EQ(f.model.scripting.unit.mode, UnitMode::Building);
    EXPECT_FALSE(f.model.scripting.unit.canMove);
    EXPECT_FALSE(f.model.scripting.unit.canAttack);
    EXPECT_FALSE(f.model.scripting.unit.canGuard);
    EXPECT_FALSE(f.model.scripting.unit.canPatrol);
    EXPECT_FALSE(f.model.scripting.unit.builder);
    EXPECT_FALSE(unitModeVisibility(UnitMode::Building).movementDetails);

    std::vector<Diagnostic> diags;
    const std::string lua = generateUnitDefLua(f.model, &diags);
    expectLuaValid(lua);
    EXPECT_EQ(luaBoolField(lua, "canMove"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(lua, "canAttack"), std::optional<bool>(false));
    EXPECT_FALSE(hasLuaField(lua, "speed"));
    EXPECT_FALSE(hasLuaField(lua, "turnRate"));
    EXPECT_FALSE(hasLuaField(lua, "mode"));
    EXPECT_FALSE(hasLuaField(lua, "unitType"));
    EXPECT_EQ(lua.find("Disabled"), std::string::npos);

    const ParsedUnitDef parsedLua = parseUnitDefLuaForVisual(lua, f.model);
    ASSERT_TRUE(parsedLua.safeToEdit) << parsedLua.reason;
    EXPECT_FALSE(parsedLua.config.canMove);
    EXPECT_EQ(parsedLua.config.mode, UnitMode::Building);
}

TEST(ScriptingUnitModesTest, CombatUnitShowsWeaponsWithoutInventingWeaponDef) {
    ScriptingFixture f = makeScriptingFixture();
    const UnitConfig before = f.model.scripting.unit;
    const size_t filesBefore = f.model.scripting.files.size();
    f.model.scripting.unit = applyUnitModeDefaults(before, UnitMode::CombatUnit);
    EXPECT_EQ(f.model.scripting.files.size(), filesBefore);
    EXPECT_TRUE(f.model.scripting.unit.canMove);
    EXPECT_TRUE(f.model.scripting.unit.canAttack);
    EXPECT_TRUE(f.model.scripting.unit.canGuard);
    EXPECT_TRUE(f.model.scripting.unit.canPatrol);
    EXPECT_FALSE(f.model.scripting.unit.builder);
    EXPECT_TRUE(unitModeVisibility(UnitMode::CombatUnit).weapons);
    EXPECT_TRUE(unitModeVisibility(UnitMode::CombatUnit).movementDetails);

    const std::string lua = generateUnitDefLua(f.model);
    expectLuaValid(lua);
    EXPECT_EQ(luaBoolField(lua, "canAttack"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(lua, "canGuard"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(lua, "canPatrol"), std::optional<bool>(true));
    EXPECT_FALSE(hasLuaField(lua, "builder"));
    EXPECT_FALSE(hasLuaField(lua, "weapons"));
    EXPECT_FALSE(hasLuaField(lua, "mode"));
    EXPECT_FALSE(hasLuaField(lua, "unitType"));
    EXPECT_TRUE(hasLuaField(lua, "speed"));
}

TEST(ScriptingUnitModesTest, NonCombatUnitDefaultsAttackOffAndNoAutomaticWeapons) {
    ScriptingFixture f = makeScriptingFixture();
    UnitConfig config = f.model.scripting.unit;
    config.canAttack = true;
    config.reclaimable = false;
    config.repairable = true;
    config = applyUnitModeDefaults(config, UnitMode::NonCombatUnit);
    EXPECT_FALSE(config.canAttack);
    EXPECT_FALSE(config.canGuard);
    EXPECT_FALSE(config.canPatrol);
    EXPECT_FALSE(config.builder);
    EXPECT_TRUE(config.canMove);
    EXPECT_FALSE(config.reclaimable);
    EXPECT_TRUE(config.repairable);
    f.model.scripting.unit = config;
    f.model.scripting.pieceRoles.clear();
    f.model.scripting.files.clear();

    const std::vector<GeneratedScript> generated = generateAllScriptContents(f.model, f.model.scripting);
    bool hasWeaponDefs = false;
    for (const GeneratedScript& script : generated) {
        if (script.kind == ScriptFileKind::WeaponDefs) hasWeaponDefs = true;
    }
    EXPECT_FALSE(hasWeaponDefs);
    EXPECT_FALSE(scriptKindHasApplicableData(ScriptFileKind::WeaponDefs, f.model,
                                             f.model.scripting));
    const std::string lua = generateUnitDefLua(f.model);
    expectLuaValid(lua);
    EXPECT_EQ(luaBoolField(lua, "canAttack"), std::optional<bool>(false));
    EXPECT_FALSE(hasLuaField(lua, "canGuard"));
    EXPECT_FALSE(hasLuaField(lua, "canPatrol"));
    EXPECT_EQ(luaBoolField(lua, "builder"), std::optional<bool>(false));
    EXPECT_FALSE(hasLuaField(lua, "weapons"));

    // User can still enable attack manually after mode selection.
    f.model.scripting.unit.canAttack = true;
    EXPECT_TRUE(scriptKindHasApplicableData(ScriptFileKind::WeaponDefs, f.model,
                                            f.model.scripting));
}

TEST(ScriptingUnitModesTest, BuilderShowsSupportedConstructionAndRepairFieldsOnly) {
    ScriptingFixture f = makeScriptingFixture();
    UnitConfig config = f.model.scripting.unit;
    config.builder = false;
    config.canAttack = true;
    config = applyUnitModeDefaults(config, UnitMode::Builder);
    EXPECT_TRUE(config.builder);
    EXPECT_TRUE(config.reclaimable);
    EXPECT_TRUE(config.repairable);
    EXPECT_FALSE(config.canAttack);
    EXPECT_FALSE(config.canGuard);
    EXPECT_FALSE(config.canPatrol);
    EXPECT_TRUE(config.canMove);
    const UnitModeVisibility visibility = unitModeVisibility(UnitMode::Builder);
    EXPECT_TRUE(visibility.builder);
    EXPECT_TRUE(visibility.reclaimable);
    EXPECT_TRUE(visibility.repairable);
    EXPECT_FALSE(visibility.canAttack);
    EXPECT_FALSE(visibility.canGuard);
    EXPECT_FALSE(visibility.canPatrol);
    EXPECT_FALSE(visibility.weapons);

    f.model.scripting.unit = config;
    const std::string lua = generateUnitDefLua(f.model);
    expectLuaValid(lua);
    EXPECT_EQ(luaBoolField(lua, "builder"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(lua, "reclaimable"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(lua, "repairable"), std::optional<bool>(true));
    EXPECT_FALSE(hasLuaField(lua, "canAttack"));
    EXPECT_FALSE(hasLuaField(lua, "buildDistance"));
    EXPECT_FALSE(hasLuaField(lua, "buildSpeed"));
    EXPECT_FALSE(hasLuaField(lua, "workertime"));
    EXPECT_FALSE(hasLuaField(lua, "mode"));
}

TEST(ScriptingUnitModesTest, ModeSelectionConfirmationRulesAndCustomBehavior) {
    UnitConfig fresh;
    EXPECT_FALSE(unitConfigHasUserData(fresh));
    EXPECT_FALSE(unitModeChangeNeedsConfirmation(fresh, UnitMode::Building));
    const UnitConfig building = applyUnitModeDefaults(fresh, UnitMode::Building);
    EXPECT_FALSE(building.canMove);
    EXPECT_EQ(building.mode, UnitMode::Building);
    // Re-selecting the same mode is never a reset trigger.
    EXPECT_FALSE(unitModeChangeNeedsConfirmation(building, UnitMode::Building));

    UnitConfig filled = fresh;
    filled.health = 450.0f;
    filled.metalCost = 300.0f;
    filled.canAttack = true;
    EXPECT_TRUE(unitConfigHasUserData(filled));
    EXPECT_TRUE(unitModeChangeNeedsConfirmation(filled, UnitMode::Building));
    // Keep-current-values choice: mode changes, user values stay.
    filled.mode = UnitMode::Building;
    EXPECT_TRUE(filled.canAttack);
    EXPECT_EQ(filled.health, 450.0f);
    // Applying defaults only affects mode-related flags, preserving stats.
    const UnitConfig applied = applyUnitModeDefaults(filled, UnitMode::CombatUnit);
    EXPECT_EQ(applied.mode, UnitMode::CombatUnit);
    EXPECT_EQ(applied.health, 450.0f);
    EXPECT_EQ(applied.metalCost, 300.0f);

    // Custom changes no values.
    UnitConfig custom = filled;
    custom = applyUnitModeDefaults(custom, UnitMode::Custom);
    EXPECT_EQ(custom.mode, UnitMode::Custom);
    EXPECT_TRUE(custom.canAttack);
    EXPECT_EQ(custom.health, 450.0f);
}

TEST(ScriptingUnitModesTest, AircraftAndNavalUseOnlySupportedCommonFields) {
    ScriptingFixture f = makeScriptingFixture();
    for (UnitMode mode : {UnitMode::Aircraft, UnitMode::NavalUnit}) {
        const UnitConfig config = applyUnitModeDefaults(f.model.scripting.unit, mode);
        EXPECT_EQ(config.mode, mode);
        EXPECT_TRUE(config.canMove);
        EXPECT_FALSE(config.canAttack);
        EXPECT_FALSE(config.builder);
        EXPECT_TRUE(unitModeVisibility(mode).movementDetails);
        EXPECT_FALSE(unitModeVisibility(mode).weapons);
        EXPECT_TRUE(unitModeVisibility(mode).builder);
        EXPECT_FALSE(std::string(unitModeUnsupportedNoteRu(mode)).empty());
        EXPECT_FALSE(std::string(unitModeDescriptionEn(mode)).empty());

        Model model = f.model;
        model.scripting.unit = config;
        std::vector<Diagnostic> diags;
        const std::string lua = generateUnitDefLua(model, &diags);
        expectLuaValid(lua);
        EXPECT_EQ(luaBoolField(lua, "canMove"), std::optional<bool>(true));
        EXPECT_EQ(luaBoolField(lua, "canAttack"), std::optional<bool>(false));
        EXPECT_EQ(luaBoolField(lua, "builder"), std::optional<bool>(false));
        EXPECT_FALSE(hasLuaField(lua, "canFly"));
        EXPECT_FALSE(hasLuaField(lua, "floater"));
        EXPECT_FALSE(hasLuaField(lua, "waterline"));
        EXPECT_FALSE(hasLuaField(lua, "mode"));
        EXPECT_FALSE(hasLuaField(lua, "unitType"));
        EXPECT_TRUE(hasWarning(diags)) << joinDiagnostics(diags);
    }
}

TEST(ScriptingUnitModesTest, ModeSwitchPreservesManualLuaAndCustomFields) {
    ScriptingFixture f = makeScriptingFixture();
    const std::string customCode = R"LUA(-- manual header
local unitDef = {
    name = "tank",
    humanName = "Tank Prime",
    health = 1234.5,
    canMove = true,
    speed = 42.5,
    customField = "keep me",
    nested = { value = 7 },
    onCreated = function(unitID)
        return unitID
    end,
}
-- manual footer
return { tank = unitDef }
)LUA";
    UnitConfig building = f.model.scripting.unit;
    building = applyUnitModeDefaults(building, UnitMode::Building);
    building.health = 2500.0f;
    f.model.scripting.unit = building;

    std::string updated;
    std::vector<Diagnostic> diags;
    ASSERT_TRUE(updateUnitDefLuaFields(customCode, building, f.model, updated, &diags))
        << joinDiagnostics(diags);
    expectLuaValid(updated);
    EXPECT_TRUE(contains(updated, "-- manual header"));
    EXPECT_TRUE(contains(updated, "-- manual footer"));
    EXPECT_TRUE(contains(updated, "customField = \"keep me\""));
    EXPECT_TRUE(contains(updated, "nested = { value = 7 }"));
    EXPECT_TRUE(contains(updated, "onCreated = function(unitID)"));
    EXPECT_EQ(luaBoolField(updated, "canMove"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(updated, "canAttack"), std::optional<bool>(false));
    EXPECT_EQ(luaBoolField(updated, "builder"), std::optional<bool>(false));
    expectLuaNumberNear(updated, "health", 2500.0);
    // Existing hidden field is preserved, no duplicate or mode keys appear.
    expectLuaNumberNear(updated, "speed", 42.5);
    EXPECT_EQ(updated.find("mode ="), std::string::npos);
    EXPECT_EQ(updated.find("unitType ="), std::string::npos);
    size_t healthCount = 0;
    size_t pos = 0;
    while ((pos = updated.find("health =", pos)) != std::string::npos) {
        ++healthCount;
        pos += 8;
    }
    EXPECT_EQ(healthCount, 1u);

    // Switching back to Combat Unit inserts fields applicable to that mode
    // without discarding custom code.
    UnitConfig combat = applyUnitModeDefaults(building, UnitMode::CombatUnit);
    combat.health = 2500.0f;
    std::string combatLua;
    ASSERT_TRUE(updateUnitDefLuaFields(updated, combat, f.model, combatLua, &diags));
    expectLuaValid(combatLua);
    EXPECT_EQ(luaBoolField(combatLua, "canMove"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(combatLua, "canAttack"), std::optional<bool>(true));
    EXPECT_TRUE(contains(combatLua, "customField = \"keep me\""));
    EXPECT_TRUE(contains(combatLua, "-- manual footer"));
}

TEST(ScriptingUnitDefLuaTest, UnsafeSourcesAreRejectedWithoutModification) {
    const std::vector<std::string> unsafeSources = {
        // Computed / non-literal managed value.
        "local unitDef = {\n    name = \"tank\",\n    health = getHealth(),\n}\n"
        "return { tank = unitDef }\n",
        // Missing unitDef table (computed table in the return map).
        "local data = { name = \"tank\" }\nreturn { tank = makeUnitDef() }\n",
        // Syntax error.
        "local unitDef = {\n    health = 10,\n",
        // Table mutated after definition.
        "local unitDef = { name = \"tank\" }\n"
        "unitDef.health = 200\n"
        "return { tank = unitDef }\n",
        // Computed table itself.
        "local unitDef = createUnitDef(\"tank\")\nreturn { tank = unitDef }\n",
        // Arbitrary non-UnitDef module.
        "return 42\n",
    };

    ScriptingFixture f = makeScriptingFixture();
    const UnitConfig config = f.model.scripting.unit;
    for (const std::string& code : unsafeSources) {
        SCOPED_TRACE(code);
        const ParsedUnitDef parsed = parseUnitDefLuaForVisual(code, f.model);
        EXPECT_FALSE(parsed.safeToEdit);
        EXPECT_FALSE(parsed.reason.empty());

        std::string out = code;
        std::vector<Diagnostic> diags;
        EXPECT_FALSE(updateUnitDefLuaFields(code, config, f.model, out, &diags));
        EXPECT_EQ(out, code);
        EXPECT_TRUE(hasWarning(diags)) << joinDiagnostics(diags);
    }
}

// ---------------------------------------------------------------------------
// Unit script generator
// ---------------------------------------------------------------------------

TEST(ScriptingUnitScriptTest, DeclarationsAnimationsCollisionAndOptions) {
    ScriptingFixture f = makeScriptingFixture();
    Model& model = f.model;
    // Unreachable piece must never be declared/referenced.
    Piece ghost;
    ghost.id = model.nextPieceId++;
    ghost.name = "ghost_piece";
    ghost.parent = kInvalidPiece;
    ghost.mesh = makeQuadMesh();
    ghost.collision.type = CollisionType::Disabled;
    model.pieces.push_back(ghost);

    std::vector<Diagnostic> diags;
    const std::string script = generateUnitScriptLua(model, model.scripting, {}, &diags);
    ASSERT_FALSE(script.empty());
    expectLuaValid(script);
    EXPECT_TRUE(contains(script, kAutoBeginPrefix));
    EXPECT_TRUE(contains(script, kAutoEndMarker));
    EXPECT_TRUE(hasAutoGeneratedBlocks(script));

    for (const char* pieceName : {"base", "turret", "barrel", "wheel_l", "radar", "fire_point"}) {
        EXPECT_TRUE(hasPieceDeclaration(script, pieceName)) << pieceName;
    }
    EXPECT_EQ(script.find("ghost_piece"), std::string::npos);
    EXPECT_FALSE(hasPieceDeclaration(script, "ghost_piece"));

    // Roles comment and vars are only emitted for existing pieces.
    EXPECT_TRUE(contains(script, "-- Roles:"));
    EXPECT_TRUE(contains(script, "turret = piece_turret"));
    EXPECT_TRUE(contains(script, "local role_turret = piece_turret"));
    EXPECT_TRUE(contains(script, "local role_barrel = piece_barrel"));
    EXPECT_TRUE(contains(script, "local role_hull = piece_base"));

    // Role assigned to a nonexistent piece id must be ignored.
    ScriptingState withStaleRole = model.scripting;
    withStaleRole.pieceRoles[99999] = PieceRole::Turret;
    const std::string staleRoleScript = generateUnitScriptLua(model, withStaleRole, {});
    expectLuaValid(staleRoleScript);
    EXPECT_FALSE(contains(staleRoleScript, "99999"));
    EXPECT_EQ(staleRoleScript, script);

    // Options: animations and roles can be disabled independently.
    UnitScriptOptions noAnimations;
    noAnimations.includeAnimations = false;
    std::vector<Diagnostic> noAnimDiags;
    const std::string noAnim = generateUnitScriptLua(model, model.scripting, noAnimations, &noAnimDiags);
    expectLuaValid(noAnim);
    EXPECT_FALSE(contains(noAnim, "Run_spin"));
    EXPECT_FALSE(contains(noAnim, "Play_spin"));
    EXPECT_TRUE(contains(noAnim, "SetupPieceCollisionVolumes"));
    EXPECT_TRUE(hasPieceDeclaration(noAnim, "turret"));

    UnitScriptOptions noCollision;
    noCollision.includePieceCollision = false;
    std::vector<Diagnostic> noCollDiags;
    const std::string noColl =
        generateUnitScriptLua(model, model.scripting, noCollision, &noCollDiags);
    expectLuaValid(noColl);
    EXPECT_FALSE(contains(noColl, "SetUnitPieceCollisionVolumeData"));
    EXPECT_FALSE(contains(noColl, "SetupPieceCollisionVolumes"));
    EXPECT_TRUE(contains(noColl, "Run_spin"));
    EXPECT_TRUE(contains(noColl, "Play_spin"));

    UnitScriptOptions noRoles;
    noRoles.includeRolesComment = false;
    const std::string noRoleComments = generateUnitScriptLua(model, model.scripting, noRoles);
    expectLuaValid(noRoleComments);
    EXPECT_FALSE(contains(noRoleComments, "-- Roles:"));
    EXPECT_FALSE(contains(noRoleComments, "local role_"));

    UnitScriptOptions noDeclarations;
    noDeclarations.declarePieces = false;
    const std::string noDecl = generateUnitScriptLua(model, model.scripting, noDeclarations);
    expectLuaValid(noDecl);
    EXPECT_EQ(noDecl.find("piece(\"turret\")"), std::string::npos);

    // Animation functions and API calls are present and valid.
    EXPECT_TRUE(contains(script, "Run_spin"));
    EXPECT_TRUE(contains(script, "Play_spin"));
    EXPECT_TRUE(contains(script, "Stop_spin"));
    EXPECT_TRUE(contains(script, "script.Create"));
    EXPECT_TRUE(contains(script, "Turn("));
    EXPECT_TRUE(contains(script, "SetUnitPieceCollisionVolumeData"));
}

TEST(ScriptingUnitScriptTest, RemovedPiecesAreNotReferencedByDeclarationsOrAnimations) {
    ScriptingFixture f = makeScriptingFixture();
    Model& model = f.model;

    // Add a track referencing barrel before removing it.
    ASSERT_FALSE(model.animations.empty());
    setKeyframe(model.animations[0], f.barrel, AnimationChannel::Rotation, 0.0,
                Vec3(0.0f, 0.0f, 0.0f));
    setKeyframe(model.animations[0], f.barrel, AnimationChannel::Rotation, 2.0,
                Vec3(0.0f, 45.0f, 0.0f));

    // Remove 'barrel' from the hierarchy/model, leaving stale role and animation track.
    Piece* turret = model.findPiece(f.turret);
    ASSERT_NE(turret, nullptr);
    turret->children.erase(
        std::remove(turret->children.begin(), turret->children.end(), f.barrel),
        turret->children.end());
    model.pieces.erase(
        std::remove_if(model.pieces.begin(), model.pieces.end(),
                       [&](const Piece& p) { return p.id == f.barrel; }),
        model.pieces.end());
    ASSERT_EQ(model.findPiece(f.barrel), nullptr);
    f.model.scripting.pieceRoles[f.barrel] = PieceRole::Barrel;

    std::vector<Diagnostic> diags;
    const std::string script = generateUnitScriptLua(model, model.scripting, {}, &diags);
    expectLuaValid(script);
    EXPECT_EQ(script.find("piece(\"barrel\")"), std::string::npos);
    EXPECT_EQ(script.find("piece_barrel"), std::string::npos);
    EXPECT_TRUE(hasPieceDeclaration(script, "turret"));
    EXPECT_TRUE(hasWarning(diags)) << joinDiagnostics(diags);
}

// ---------------------------------------------------------------------------
// Collision / Animations / WeaponDefs / FeatureDefs generators
// ---------------------------------------------------------------------------

TEST(ScriptingGeneratorsTest, CollisionConfigContainsFlatKeysAndPerPieceData) {
    ScriptingFixture f = makeScriptingFixture();
    Model& model = f.model;
    Piece ghost;
    ghost.id = model.nextPieceId++;
    ghost.name = "ghost_piece";
    ghost.parent = kInvalidPiece;
    ghost.mesh = makeQuadMesh();
    ghost.collision.type = CollisionType::Disabled;
    model.pieces.push_back(ghost);

    std::vector<Diagnostic> diags;
    const std::string code = generateCollisionConfigLua(model, model.scripting, &diags);
    ASSERT_FALSE(code.empty());
    expectLuaValid(code);
    EXPECT_EQ(code.find("Disabled"), std::string::npos);
    EXPECT_FALSE(contains(code, "ghost_piece"));

    EXPECT_EQ(luaStringField(code, "collisionVolumeType"), std::optional<std::string>("Box"));
    EXPECT_EQ(luaStringField(code, "selectionVolumeType"), std::optional<std::string>("Sphere"));
    EXPECT_TRUE(hasLuaField(code, "collisionVolumeScales"));
    EXPECT_TRUE(hasLuaField(code, "collisionVolumeOffsets"));
    EXPECT_TRUE(hasLuaField(code, "selectionVolumeScales"));
    EXPECT_TRUE(hasLuaField(code, "selectionVolumeOffsets"));
    EXPECT_EQ(luaBoolField(code, "usePieceCollisionVolumes"), std::optional<bool>(true));
    EXPECT_EQ(luaBoolField(code, "usePieceSelectionVolumes"), std::optional<bool>(false));

    for (const char* name : {"base", "turret", "barrel", "wheel_l", "radar", "fire_point"}) {
        EXPECT_TRUE(contains(code, std::string("\"") + name + "\"")) << name;
    }
    // Per-piece scale/offset values from the fixture are present.
    EXPECT_TRUE(contains(code, "1.5"));
    EXPECT_TRUE(contains(code, "0.75"));
    EXPECT_TRUE(contains(code, "0.6"));
}

TEST(ScriptingGeneratorsTest, AnimationsConfigHasAnimationsAndNoCollisionSetup) {
    ScriptingFixture f = makeScriptingFixture();
    std::vector<Diagnostic> diags;
    const std::string code = generateAnimationsConfigLua(f.model, f.model.scripting, &diags);
    ASSERT_FALSE(code.empty());
    expectLuaValid(code);
    EXPECT_TRUE(hasPieceDeclaration(code, "turret"));
    EXPECT_TRUE(contains(code, "Run_spin"));
    EXPECT_TRUE(contains(code, "Play_spin"));
    EXPECT_TRUE(contains(code, "Stop_spin"));
    EXPECT_TRUE(contains(code, "script.Create"));
    EXPECT_TRUE(contains(code, "script.Activate"));
    EXPECT_TRUE(contains(code, "script.Deactivate"));
    EXPECT_FALSE(contains(code, "SetUnitPieceCollisionVolumeData"));
    EXPECT_FALSE(contains(code, "SetupPieceCollisionVolumes"));
    EXPECT_EQ(code.find("Disabled"), std::string::npos);

    // No animations: still valid Lua, no animation functions or collision calls.
    Model noAnim = f.model;
    noAnim.animations.clear();
    const std::string emptyAnim = generateAnimationsConfigLua(noAnim, noAnim.scripting);
    expectLuaValid(emptyAnim);
    EXPECT_FALSE(contains(emptyAnim, "Run_"));
    EXPECT_FALSE(contains(emptyAnim, "Play_"));
    EXPECT_FALSE(contains(emptyAnim, "SetUnitPieceCollisionVolumeData"));
    EXPECT_TRUE(hasPieceDeclaration(emptyAnim, "turret"));
}

TEST(ScriptingGeneratorsTest, WeaponDefsAndFeatureDefsHaveDocumentedFields) {
    ScriptingFixture f = makeScriptingFixture();
    std::vector<Diagnostic> weaponDiags;
    const std::string weapons =
        generateWeaponDefsLua(f.model, f.model.scripting, &weaponDiags);
    ASSERT_FALSE(weapons.empty());
    expectLuaValid(weapons);
    EXPECT_TRUE(contains(weapons, kAutoBeginPrefix));
    EXPECT_TRUE(contains(weapons, kAutoEndMarker));
    EXPECT_TRUE(contains(weapons, "tank_weapon"));
    const auto weaponType = luaStringField(weapons, "weaponType");
    ASSERT_TRUE(weaponType.has_value());
    EXPECT_FALSE(weaponType->empty());
    const auto range = luaNumberField(weapons, "range");
    ASSERT_TRUE(range.has_value());
    EXPECT_GT(*range, 0.0);
    const auto reload = luaNumberField(weapons, "reloadTime");
    ASSERT_TRUE(reload.has_value());
    EXPECT_GT(*reload, 0.0);
    EXPECT_TRUE(hasLuaField(weapons, "damage"));
    EXPECT_TRUE(contains(*luaFieldValue(weapons, "damage"), "default"));
    EXPECT_EQ(weapons.find("Disabled"), std::string::npos);
    EXPECT_EQ(weapons.find("piece("), std::string::npos);

    std::vector<Diagnostic> featureDiags;
    const std::string feature =
        generateFeatureDefsLua(f.model, f.model.scripting, &featureDiags);
    ASSERT_FALSE(feature.empty());
    expectLuaValid(feature);
    EXPECT_TRUE(contains(feature, kAutoBeginPrefix));
    EXPECT_TRUE(contains(feature, kAutoEndMarker));
    EXPECT_EQ(luaStringField(feature, "object"), std::optional<std::string>("tank.s3o"));
    const auto health = luaNumberField(feature, "health");
    ASSERT_TRUE(health.has_value());
    EXPECT_GT(*health, 0.0);
    const auto footprintX = luaNumberField(feature, "footprintX");
    const auto footprintZ = luaNumberField(feature, "footprintZ");
    ASSERT_TRUE(footprintX.has_value());
    ASSERT_TRUE(footprintZ.has_value());
    EXPECT_GE(*footprintX, 1.0);
    EXPECT_GE(*footprintZ, 1.0);
    EXPECT_EQ(luaStringField(feature, "collisionVolumeType"), std::optional<std::string>("Box"));
    EXPECT_TRUE(hasLuaField(feature, "collisionVolumeScales"));
    EXPECT_TRUE(hasLuaField(feature, "collisionVolumeOffsets"));
    EXPECT_TRUE(hasLuaField(feature, "selectionVolumeType"));
    EXPECT_EQ(feature.find("Disabled"), std::string::npos);
    EXPECT_EQ(feature.find("piece("), std::string::npos);
}

TEST(ScriptingGeneratorsTest, GenerateAllIncludesOnlyApplicableCategories) {
    ScriptingFixture f = makeScriptingFixture();
    const auto all = generateAllScriptContents(f.model, f.model.scripting);
    std::set<ScriptFileKind> kinds;
    std::set<std::string> paths;
    for (const GeneratedScript& gen : all) {
        kinds.insert(gen.kind);
        paths.insert(gen.path);
        expectLuaValid(gen.content);
        std::string normalized;
        EXPECT_TRUE(normalizeScriptPath(gen.path, normalized)) << gen.path;
    }
    EXPECT_TRUE(kinds.count(ScriptFileKind::UnitDef));
    EXPECT_TRUE(kinds.count(ScriptFileKind::UnitScript));
    EXPECT_TRUE(kinds.count(ScriptFileKind::Collision));
    EXPECT_TRUE(kinds.count(ScriptFileKind::Animations));
    EXPECT_TRUE(kinds.count(ScriptFileKind::WeaponDefs));
    EXPECT_FALSE(kinds.count(ScriptFileKind::FeatureDefs));
    EXPECT_FALSE(kinds.count(ScriptFileKind::Other));
    EXPECT_EQ(paths.size(), all.size());

    // Minimal unit with no collisions, animations, roles or attack capability.
    Model minimal = Model::makeDefault("minimal");
    minimal.root().mesh = makeCubeMesh(1.0f);
    minimal.root().collision.type = CollisionType::Disabled;
    minimal.unitCollision.type = CollisionType::Disabled;
    minimal.selectionCollision.type = CollisionType::Disabled;
    minimal.usePieceCollisionVolumes = false;
    minimal.usePieceSelectionVolumes = false;
    minimal.animations.clear();
    minimal.scripting.initialized = true;
    minimal.scripting.unit.internalName = "minimal";
    minimal.scripting.unit.canAttack = false;
    minimal.scripting.pieceRoles.clear();

    const auto minimalAll = generateAllScriptContents(minimal, minimal.scripting);
    std::set<ScriptFileKind> minimalKinds;
    for (const GeneratedScript& gen : minimalAll) {
        minimalKinds.insert(gen.kind);
        expectLuaValid(gen.content);
    }
    EXPECT_EQ(minimalKinds, (std::set<ScriptFileKind>{ScriptFileKind::UnitDef,
                                                      ScriptFileKind::UnitScript}));
    EXPECT_FALSE(scriptKindHasApplicableData(ScriptFileKind::Animations, minimal,
                                             minimal.scripting));
    EXPECT_FALSE(scriptKindHasApplicableData(ScriptFileKind::FeatureDefs, minimal,
                                             minimal.scripting));
    EXPECT_FALSE(scriptKindHasApplicableData(ScriptFileKind::WeaponDefs, minimal,
                                             minimal.scripting));
    EXPECT_FALSE(scriptKindHasApplicableData(ScriptFileKind::Collision, minimal,
                                             minimal.scripting));

    // Workspace files make optional categories applicable even without model data.
    Model requested = minimal;
    requested.scripting.files.push_back(
        {"scripts/generated/custom_anim.lua", ScriptFileKind::Animations, "", "", "", false, false, false});
    requested.scripting.files.push_back(
        {"features/minimal_feature.lua", ScriptFileKind::FeatureDefs, "", "", "", false, false, false});
    requested.scripting.files.push_back(
        {"weapons/minimal_weapons.lua", ScriptFileKind::WeaponDefs, "", "", "", false, false, false});
    requested.scripting.files.push_back(
        {"scripts/generated/minimal_collision.lua", ScriptFileKind::Collision, "", "", "", false, false, false});
    const auto requestedAll = generateAllScriptContents(requested, requested.scripting);
    std::set<ScriptFileKind> requestedKinds;
    for (const GeneratedScript& gen : requestedAll) requestedKinds.insert(gen.kind);
    EXPECT_TRUE(requestedKinds.count(ScriptFileKind::Animations));
    EXPECT_TRUE(requestedKinds.count(ScriptFileKind::FeatureDefs));
    EXPECT_TRUE(requestedKinds.count(ScriptFileKind::WeaponDefs));
    EXPECT_TRUE(requestedKinds.count(ScriptFileKind::Collision));

    // Other kind returns a valid custom Lua module template.
    const GeneratedScript other = generateScriptContentForPath(
        ScriptFileKind::Other, "scripts/custom_tool.lua", f.model, f.model.scripting);
    EXPECT_EQ(other.kind, ScriptFileKind::Other);
    EXPECT_EQ(other.path, "scripts/custom_tool.lua");
    expectLuaValid(other.content);
    EXPECT_TRUE(contains(other.content, "custom"));
    EXPECT_FALSE(other.content.empty());
}

// ---------------------------------------------------------------------------
// ScriptProtection
// ---------------------------------------------------------------------------

TEST(ScriptingProtectionTest, AutoBlockMarkersWrapAndDetect) {
    const std::string block = makeAutoBlock("local x = 1\n", "unit_def_tank");
    EXPECT_TRUE(contains(block, kAutoBeginPrefix));
    EXPECT_TRUE(contains(block, "unit_def_tank"));
    EXPECT_TRUE(contains(block, kAutoEndMarker));
    EXPECT_TRUE(contains(block, "local x = 1\n"));
    EXPECT_TRUE(hasAutoGeneratedBlocks(block));
    EXPECT_FALSE(hasAutoGeneratedBlocks("local x = 1\n-- no markers\n"));
    EXPECT_EQ(wrapAutoBlock("", "empty"), makeAutoBlock("", "empty"));
    EXPECT_TRUE(hasAutoGeneratedBlocks(wrapAutoBlock("", "empty")));

    // Parentheses inside labels are sanitized so markers stay parseable.
    const std::string sanitized = makeAutoBlock("x = 1\n", "id (with) parens");
    EXPECT_TRUE(hasAutoGeneratedBlocks(sanitized));
}

TEST(ScriptingProtectionTest, MergeReplacesOnlyMatchingAutoBlocksAndPreservesManualCode) {
    const std::string existing =
        "-- manual header\n"
        "local helper = function(x)\n"
        "    return x + 1\n"
        "end\n"
        "\n"
        "-- >>> RME AUTO-GENERATED BEGIN (unit_def_tank)\n"
        "health = 1\n"
        "-- <<< RME AUTO-GENERATED END\n"
        "\n"
        "-- between manual comment\n"
        "\n"
        "-- >>> RME AUTO-GENERATED BEGIN (other_block)\n"
        "keep = true\n"
        "-- <<< RME AUTO-GENERATED END\n"
        "\n"
        "-- manual footer\n"
        "local value = helper(1)\n";
    const std::string generated = makeAutoBlock("health = 999\nspeed = 10\n", "unit_def_tank");

    BlockMergeResult merged = mergeAutoGeneratedBlocks(existing, generated, "unit_def_tank");
    ASSERT_TRUE(merged.success) << merged.error;
    EXPECT_TRUE(merged.hadMarkers);
    EXPECT_TRUE(merged.changed);
    EXPECT_EQ(merged.updatedBlocks, 1u);
    EXPECT_TRUE(merged.error.empty());
    EXPECT_TRUE(contains(merged.content, "-- manual header"));
    EXPECT_TRUE(contains(merged.content, "local helper = function(x)"));
    EXPECT_TRUE(contains(merged.content, "-- between manual comment"));
    EXPECT_TRUE(contains(merged.content, "keep = true"));
    EXPECT_TRUE(contains(merged.content, "-- manual footer"));
    EXPECT_TRUE(contains(merged.content, "local value = helper(1)"));
    EXPECT_TRUE(contains(merged.content, "health = 999"));
    EXPECT_TRUE(contains(merged.content, "speed = 10"));
    EXPECT_FALSE(contains(merged.content, "health = 1\n"));
    EXPECT_TRUE(hasAutoGeneratedBlocks(merged.content));

    // Re-merging the same generated block is idempotent and reports unchanged.
    BlockMergeResult again =
        mergeAutoGeneratedBlocks(merged.content, generated, "unit_def_tank");
    ASSERT_TRUE(again.success) << again.error;
    EXPECT_TRUE(again.hadMarkers);
    EXPECT_FALSE(again.changed);
    EXPECT_EQ(again.content, merged.content);

    // New auto block not present in existing is appended; manual text remains.
    const std::string newBlockGenerated =
        makeAutoBlock("health = 999\nspeed = 10\n", "unit_def_tank") +
        makeAutoBlock("extra = true\n", "new_block");
    BlockMergeResult appended =
        mergeAutoGeneratedBlocks(merged.content, newBlockGenerated, "unit_def_tank");
    ASSERT_TRUE(appended.success) << appended.error;
    EXPECT_TRUE(appended.changed);
    EXPECT_EQ(appended.updatedBlocks, 2u);
    EXPECT_TRUE(contains(appended.content, "extra = true"));
    EXPECT_TRUE(contains(appended.content, "-- manual footer"));
}

TEST(ScriptingProtectionTest, NoMarkersAndMalformedMarkersAreHandledSafely) {
    const std::string manual = "-- user file\nlocal x = 1\n";
    const std::string generated = makeAutoBlock("local x = 2\n", "block");

    BlockMergeResult replaced = mergeAutoGeneratedBlocks(manual, generated, "block");
    EXPECT_TRUE(replaced.success);
    EXPECT_FALSE(replaced.hadMarkers);
    EXPECT_TRUE(replaced.changed);
    EXPECT_EQ(replaced.updatedBlocks, 0u);
    EXPECT_EQ(replaced.content, generated);
    EXPECT_TRUE(replaced.error.empty());

    BlockMergeResult unchanged =
        mergeAutoGeneratedBlocks(generated, generated, "block");
    EXPECT_TRUE(unchanged.success);
    EXPECT_FALSE(unchanged.changed);

    // Existing malformed/unbalanced markers: safe failure, original content unchanged.
    const std::string unclosed =
        "local x = 1\n-- >>> RME AUTO-GENERATED BEGIN (block)\nlocal y = 2\n";
    BlockMergeResult unclosedResult =
        mergeAutoGeneratedBlocks(unclosed, generated, "block");
    EXPECT_FALSE(unclosedResult.success);
    EXPECT_FALSE(unclosedResult.changed);
    EXPECT_FALSE(unclosedResult.error.empty());
    EXPECT_EQ(unclosedResult.content, unclosed);
    EXPECT_FALSE(hasAutoGeneratedBlocks(unclosed));

    const std::string strayEnd =
        "local x = 1\n-- <<< RME AUTO-GENERATED END\nlocal y = 2\n";
    BlockMergeResult strayResult = mergeAutoGeneratedBlocks(strayEnd, generated, "block");
    EXPECT_FALSE(strayResult.success);
    EXPECT_FALSE(strayResult.changed);
    EXPECT_FALSE(strayResult.error.empty());
    EXPECT_EQ(strayResult.content, strayEnd);
    EXPECT_FALSE(hasAutoGeneratedBlocks(strayEnd));

    // Malformed generated markers must not corrupt existing marked content.
    const std::string existing = makeAutoBlock("old = 1\n", "block");
    const std::string brokenGenerated =
        "-- >>> RME AUTO-GENERATED BEGIN (block)\nnew = 2\n";
    BlockMergeResult brokenResult =
        mergeAutoGeneratedBlocks(existing, brokenGenerated, "block");
    EXPECT_FALSE(brokenResult.success);
    EXPECT_FALSE(brokenResult.changed);
    EXPECT_FALSE(brokenResult.error.empty());
    EXPECT_EQ(brokenResult.content, existing);
}

TEST(ScriptingProtectionTest, DiffAndAtomicWrite) {
    const std::string before = "a\nb\nc\n";
    const std::string after = "a\nB\nc\nd\n";
    const auto diff = diffLines(before, after);
    bool sawContextA = false;
    bool sawContextC = false;
    bool sawRemovedB = false;
    bool sawAddedB = false;
    bool sawAddedD = false;
    for (const DiffLine& line : diff) {
        if (line.kind == DiffLineKind::Context && line.text == "a") sawContextA = true;
        if (line.kind == DiffLineKind::Context && line.text == "c") sawContextC = true;
        if (line.kind == DiffLineKind::Removed && line.text == "b") sawRemovedB = true;
        if (line.kind == DiffLineKind::Added && line.text == "B") sawAddedB = true;
        if (line.kind == DiffLineKind::Added && line.text == "d") sawAddedD = true;
    }
    EXPECT_TRUE(sawContextA);
    EXPECT_TRUE(sawContextC);
    EXPECT_TRUE(sawRemovedB);
    EXPECT_TRUE(sawAddedB);
    EXPECT_TRUE(sawAddedD);

    const auto identical = diffLines(before, before);
    ASSERT_EQ(identical.size(), 3u);
    for (const DiffLine& line : identical) EXPECT_EQ(line.kind, DiffLineKind::Context);

    const std::string unified = formatUnifiedDiff("before.lua", "after.lua", before, after);
    EXPECT_TRUE(contains(unified, "--- before.lua"));
    EXPECT_TRUE(contains(unified, "+++ after.lua"));
    EXPECT_TRUE(contains(unified, "-b"));
    EXPECT_TRUE(contains(unified, "+B"));
    EXPECT_TRUE(contains(unified, "+d"));
    EXPECT_TRUE(contains(unified, " a"));
    EXPECT_TRUE(formatUnifiedDiff("a", "b", before, before).empty());

    TempDir tmp("scripting_write_");
    const std::string nested = tmp.file("deep/dir/script.lua");
    std::string error;
    ASSERT_TRUE(writeTextFileAtomic(nested, "first\n", &error)) << error;
    EXPECT_TRUE(fileExists(nested));
    EXPECT_EQ(readText(nested), "first\n");
    EXPECT_FALSE(fileExists(nested + ".rme.tmp"));

    ASSERT_TRUE(writeTextFileAtomic(nested, "second\n", &error)) << error;
    EXPECT_EQ(readText(nested), "second\n");
    EXPECT_FALSE(fileExists(nested + ".rme.tmp"));

    EXPECT_FALSE(writeTextFileAtomic("", "data", &error));
    EXPECT_FALSE(error.empty());
}

// ---------------------------------------------------------------------------
// ScriptValidator
// ---------------------------------------------------------------------------

TEST(ScriptingValidatorTest, ReportsSyntaxErrorWithPathAndLine) {
    ScriptingFixture f = makeScriptingFixture();
    const std::string code = "local a = 1\nlocal b = @\n";
    const auto diags =
        validateLuaBuffer(f.model, f.model.scripting, "units/tank.lua", code);
    ASSERT_TRUE(hasError(diags)) << joinDiagnostics(diags);
    EXPECT_TRUE(hasDiagContaining(diags, Severity::Error, "units/tank.lua:2"))
        << joinDiagnostics(diags);
}

TEST(ScriptingValidatorTest, CatchesMissingPieceReference) {
    ScriptingFixture f = makeScriptingFixture();
    const std::string code =
        "local p = piece(\"missing_piece\")\n"
        "return { p = p }\n";
    const auto diags =
        validateLuaBuffer(f.model, f.model.scripting, "scripts/tank.lua", code);
    EXPECT_TRUE(hasError(diags) || hasWarning(diags)) << joinDiagnostics(diags);
    EXPECT_TRUE(hasDiagContainingAny(diags, Severity::Error, {"missing_piece"}))
        << joinDiagnostics(diags);
    EXPECT_TRUE(hasDiagContainingAny(diags, Severity::Error, {"scripts/tank.lua:1"}))
        << joinDiagnostics(diags);

    // Existing pieces are accepted.
    const std::string okCode =
        "local piece_turret = piece(\"turret\")\nreturn { piece_turret = piece_turret }\n";
    const auto okDiags =
        validateLuaBuffer(f.model, f.model.scripting, "scripts/tank.lua", okCode);
    EXPECT_FALSE(hasError(okDiags)) << joinDiagnostics(okDiags);
}

TEST(ScriptingValidatorTest, CatchesDuplicateDefinitionIdsAcrossWorkspaceFiles) {
    ScriptingFixture f = makeScriptingFixture();
    const std::string unitDef =
        generateScriptContent(ScriptFileKind::UnitDef, f.model, f.model.scripting).content;
    ScriptingState state = f.model.scripting;
    state.files.clear();
    state.files.push_back(
        {"units/tank.lua", ScriptFileKind::UnitDef, unitDef, unitDef, "", false, true, false});
    state.files.push_back(
        {"units/tank_copy.lua", ScriptFileKind::UnitDef, unitDef, unitDef, "", false, true, false});
    const auto diags = validateScriptConfiguration(f.model, state);
    EXPECT_TRUE(hasError(diags)) << joinDiagnostics(diags);
    EXPECT_TRUE(hasDiagContaining(diags, Severity::Error, "duplicate definition"))
        << joinDiagnostics(diags);
    EXPECT_TRUE(hasDiagContaining(diags, Severity::Error, "tank")) << joinDiagnostics(diags);
}

TEST(ScriptingValidatorTest, CatchesMissingTextureAndMovementClass) {
    ScriptingFixture f = makeScriptingFixture();
    Model missingTexture = f.model;
    missingTexture.texture1 = "unittextures/does_not_exist.png";
    missingTexture.textures.clear();
    const auto textureDiags = validateScriptConfiguration(missingTexture, missingTexture.scripting);
    EXPECT_TRUE(hasDiagContainingAny(textureDiags, Severity::Error,
                                     {"texture", "does_not_exist.png"}))
        << joinDiagnostics(textureDiags);

    // Target project with movedefs defining classes.
    TempDir project("scripting_game_");
    project.mkdir("Units");
    project.mkdir("scripts");
    project.mkdir("gamedata");
    ASSERT_TRUE(writeText(project.file("gamedata/movedefs.lua"),
                          "return {\n"
                          "    TANK = { maxSlope = 0.5, maxWaterDepth = 0 },\n"
                          "    HOVER = { maxSlope = 0.2, maxWaterDepth = 100 },\n"
                          "}\n"));

    Model missingMove = f.model;
    missingMove.scripting.unit.movementClass = "MISSING_MOVE";
    ScriptingState state = missingMove.scripting;
    state.files.clear();
    const GeneratedScript unitDefGen =
        generateScriptContent(ScriptFileKind::UnitDef, missingMove, state);
    state.files.push_back({"units/tank.lua", ScriptFileKind::UnitDef, unitDefGen.content,
                           unitDefGen.content, "", false, true, false});
    const auto moveDiags = validateScriptConfiguration(missingMove, state, project.str());
    EXPECT_TRUE(hasDiagContainingAny(moveDiags, Severity::Error,
                                     {"MISSING_MOVE", "movementClass", "movement class"}))
        << joinDiagnostics(moveDiags);

    // Existing class passes movement class validation.
    Model validMove = f.model;
    validMove.scripting.unit.movementClass = "TANK";
    ScriptingState validState = validMove.scripting;
    validState.files.clear();
    const GeneratedScript validGen =
        generateScriptContent(ScriptFileKind::UnitDef, validMove, validState);
    validState.files.push_back({"units/tank.lua", ScriptFileKind::UnitDef, validGen.content,
                                validGen.content, "", false, true, false});
    const auto validDiags = validateScriptConfiguration(validMove, validState, project.str());
    bool missingClassWarn = false;
    for (const Diagnostic& d : validDiags) {
        if (d.message.find("TANK") != std::string::npos &&
            d.message.find("movement") != std::string::npos) {
            missingClassWarn = true;
        }
    }
    EXPECT_FALSE(missingClassWarn) << joinDiagnostics(validDiags);

    // Absent movedefs data: movement class check is skipped (no false errors).
    TempDir emptyProject("scripting_empty_game_");
    emptyProject.mkdir("Units");
    Model unchecked = f.model;
    unchecked.scripting.unit.movementClass = "UNKNOWN_CLASS";
    ScriptingState uncheckedState = unchecked.scripting;
    uncheckedState.files.clear();
    const GeneratedScript uncheckedGen =
        generateScriptContent(ScriptFileKind::UnitDef, unchecked, uncheckedState);
    uncheckedState.files.push_back({"units/tank.lua", ScriptFileKind::UnitDef,
                                    uncheckedGen.content, uncheckedGen.content, "", false, true,
                                    false});
    const auto uncheckedDiags =
        validateScriptConfiguration(unchecked, uncheckedState, emptyProject.str());
    bool flagged = false;
    for (const Diagnostic& d : uncheckedDiags) {
        if (d.message.find("UNKNOWN_CLASS") != std::string::npos ||
            d.message.find("movementClass") != std::string::npos) {
            flagged = true;
        }
    }
    EXPECT_FALSE(flagged) << joinDiagnostics(uncheckedDiags);
}

TEST(ScriptingValidatorTest, CatchesInvalidUnitDefAndWeaponDefValues) {
    ScriptingFixture f = makeScriptingFixture();
    const std::string badUnitDef =
        "local unitDef = {\n"
        "    name = \"tank\",\n"
        "    health = -10,\n"
        "    footprintX = 0,\n"
        "    speed = -5,\n"
        "    buildTime = -1,\n"
        "}\n"
        "return { tank = unitDef }\n";
    const auto unitDiags =
        validateLuaBuffer(f.model, f.model.scripting, "units/tank.lua", badUnitDef);
    EXPECT_TRUE(hasError(unitDiags)) << joinDiagnostics(unitDiags);
    EXPECT_TRUE(hasDiagContainingAny(unitDiags, Severity::Error,
                                     {"health", "footprintX", "speed", "buildTime"}))
        << joinDiagnostics(unitDiags);

    const std::string badWeaponDef =
        "local weaponDef = {\n"
        "    name = \"Bad Cannon\",\n"
        "    weaponType = \"NotAWeaponType\",\n"
        "    range = -100,\n"
        "    reloadTime = -2,\n"
        "    damage = { default = -5 },\n"
        "}\n"
        "return { [\"tank_weapon\"] = weaponDef }\n";
    const auto weaponDiags =
        validateLuaBuffer(f.model, f.model.scripting, "weapons/tank_weapons.lua", badWeaponDef);
    EXPECT_TRUE(hasError(weaponDiags)) << joinDiagnostics(weaponDiags);
    EXPECT_TRUE(hasDiagContainingAny(weaponDiags, Severity::Error,
                                     {"range", "reloadTime"}))
        << joinDiagnostics(weaponDiags);
    EXPECT_TRUE(hasDiagContainingAny(weaponDiags, Severity::Warning,
                                     {"weaponType", "NotAWeaponType"}))
        << joinDiagnostics(weaponDiags);
}

TEST(ScriptingValidatorTest, ValidGeneratedWorkspaceHasNoErrors) {
    ScriptingFixture f = makeScriptingFixture();
    ScriptingState state = f.model.scripting;
    state.files.clear();
    const auto generated = generateAllScriptContents(f.model, state);
    const std::string fingerprint = computeModelFingerprint(f.model);
    for (const GeneratedScript& gen : generated) {
        state.files.push_back({gen.path, gen.kind, gen.content, gen.content, fingerprint,
                               false, true, false});
    }
    state.selectedFile = state.files.empty() ? std::string() : state.files.front().path;
    const auto diags = validateScriptConfiguration(f.model, state);
    EXPECT_FALSE(hasError(diags)) << joinDiagnostics(diags);
    for (const ScriptFile& file : state.files) {
        const auto fileDiags =
            validateLuaBuffer(f.model, state, file.path, file.content);
        EXPECT_FALSE(hasError(fileDiags)) << file.path << "\n" << joinDiagnostics(fileDiags);
    }
}

// ---------------------------------------------------------------------------
// Project IO persistence of scripting state
// ---------------------------------------------------------------------------

TEST(ScriptingProjectIoTest, ScriptingStateRoundtripDeterministicAndFormatVersion) {
    ScriptingFixture f = makeScriptingFixture();
    Model model = f.model;
    model.scripting.initialized = true;
    model.scripting.unit.mode = UnitMode::CombatUnit;
    model.scripting.files.clear();
    const std::string fingerprint = computeModelFingerprint(model);
    ScriptFile file1;
    file1.path = "units/tank.lua";
    file1.kind = ScriptFileKind::UnitDef;
    file1.content = "-- manual edit\nlocal unitDef = { name = \"tank\" }\n";
    file1.lastGeneratedContent = "local unitDef = { name = \"tank\" }\n";
    file1.sourceFingerprint = fingerprint;
    file1.excludedFromGeneration = false;
    file1.autoGenerated = true;
    file1.hasManualEdits = true;
    ScriptFile file2;
    file2.path = "scripts/custom.lua";
    file2.kind = ScriptFileKind::Other;
    file2.content = "return { custom = true }\n";
    file2.autoGenerated = false;
    model.scripting.files.push_back(file1);
    model.scripting.files.push_back(file2);
    model.scripting.backups.push_back({"units/tank.lua", "-- old backup\n", "2026-12-20T10:00:00Z"});
    model.scripting.generator.targetGameDirectory = "/tmp/target_game";
    model.scripting.generator.targetRecoilVersion = "2026.11";
    model.scripting.generator.exportModel = true;
    model.scripting.generator.exportTextures = false;
    model.scripting.generator.exportScripts = true;
    model.scripting.generator.createDirectories = false;
    model.scripting.generator.backupOverwritten = true;
    model.scripting.generator.updateOnlyAutoBlocks = false;
    model.scripting.selectedFile = "units/tank.lua";
    model.scripting.selectedCategory = "unit_def";

    auto bytes1 = project::serializeProject(model);
    ASSERT_TRUE(bytes1.ok()) << joinDiagnostics(bytes1.diagnostics);
    auto bytes2 = project::serializeProject(model);
    ASSERT_TRUE(bytes2.ok()) << joinDiagnostics(bytes2.diagnostics);
    EXPECT_EQ(*bytes1, *bytes2);

    auto entries = project::readZip(*bytes1);
    ASSERT_TRUE(entries.ok()) << joinDiagnostics(entries.diagnostics);
    bool sawManifest = false;
    for (const project::ZipEntry& entry : *entries) {
        if (entry.name != "manifest.json") continue;
        sawManifest = true;
        const std::string manifest(entry.data.begin(), entry.data.end());
        EXPECT_TRUE(contains(manifest, "\"formatVersion\":1"));
        EXPECT_TRUE(contains(manifest, "\"scripting\""));
        EXPECT_TRUE(contains(manifest, "\"mode\":\"combat_unit\""));
        EXPECT_TRUE(contains(manifest, "\"unit_def\""));
        EXPECT_TRUE(contains(manifest, "\"path\":\"units/tank.lua\""));
    }
    EXPECT_TRUE(sawManifest);

    auto loaded = project::deserializeProject(*bytes1);
    ASSERT_TRUE(loaded.ok()) << joinDiagnostics(loaded.diagnostics);
    expectScriptingStateEqual(model.scripting, loaded->scripting);

    auto reserialized = project::serializeProject(*loaded);
    ASSERT_TRUE(reserialized.ok()) << joinDiagnostics(reserialized.diagnostics);
    EXPECT_EQ(*reserialized, *bytes1);
}

TEST(ScriptingProjectIoTest, OldProjectWithoutScriptingUsesDefaults) {
    ScriptingFixture f = makeScriptingFixture();
    Model model = f.model;
    model.scripting.files.push_back(
        {"units/tank.lua", ScriptFileKind::UnitDef, "local unitDef = {}\n", "", "", false, true, false});
    auto bytes = project::serializeProject(model);
    ASSERT_TRUE(bytes.ok()) << joinDiagnostics(bytes.diagnostics);

    bool found = false;
    const std::vector<uint8_t> legacy = modifyManifest(
        *bytes, [](std::string text) { return removeJsonObjectKey(text, "scripting"); }, &found);
    ASSERT_TRUE(found);
    ASSERT_FALSE(legacy.empty());
    EXPECT_EQ(std::string(legacy.begin(), legacy.begin() + 2), "PK");

    auto loaded = project::deserializeProject(legacy);
    ASSERT_TRUE(loaded.ok()) << joinDiagnostics(loaded.diagnostics);
    const ScriptingState defaults;
    expectScriptingStateEqual(defaults, loaded->scripting);
    EXPECT_FALSE(loaded->scripting.initialized);
    EXPECT_TRUE(loaded->scripting.files.empty());
    EXPECT_TRUE(loaded->scripting.pieceRoles.empty());
}

TEST(ScriptingProjectIoTest, ProjectWithoutSavedModeLoadsCustomWithoutChangingValues) {
    ScriptingFixture f = makeScriptingFixture();
    Model model = f.model;
    model.scripting.initialized = true;
    model.scripting.unit.mode = UnitMode::Building;
    model.scripting.unit.canMove = false;
    model.scripting.unit.canAttack = false;
    model.scripting.unit.health = 333.0f;
    auto bytes = project::serializeProject(model);
    ASSERT_TRUE(bytes.ok()) << joinDiagnostics(bytes.diagnostics);

    bool found = false;
    const std::vector<uint8_t> legacy = modifyManifest(
        *bytes,
        [](std::string text) { return replaceAllText(text, "\"mode\":\"building\",", ""); },
        &found);
    ASSERT_TRUE(found);
    ASSERT_FALSE(legacy.empty());
    EXPECT_NE(legacy, *bytes);

    auto loaded = project::deserializeProject(legacy);
    ASSERT_TRUE(loaded.ok()) << joinDiagnostics(loaded.diagnostics);
    EXPECT_EQ(loaded->scripting.unit.mode, UnitMode::Custom);
    EXPECT_FALSE(loaded->scripting.unit.canMove);
    EXPECT_FALSE(loaded->scripting.unit.canAttack);
    EXPECT_EQ(loaded->scripting.unit.health, 333.0f);
    EXPECT_EQ(loaded->scripting.unit.internalName, model.scripting.unit.internalName);
}

TEST(ScriptingProjectIoTest, InvalidScriptingDataIsRejectedSafely) {
    ScriptingFixture f = makeScriptingFixture();
    Model model = f.model;
    model.scripting.files.push_back(
        {"units/tank.lua", ScriptFileKind::UnitDef, "local unitDef = {}\n", "", "", false, true, false});
    auto bytes = project::serializeProject(model);
    ASSERT_TRUE(bytes.ok()) << joinDiagnostics(bytes.diagnostics);

    bool found = false;
    const std::vector<uint8_t> badType = modifyManifest(
        *bytes,
        [](std::string text) { return replaceJsonKeyValue(text, "scripting", "\"not-an-object\""); },
        &found);
    ASSERT_TRUE(found);
    ASSERT_FALSE(badType.empty());
    auto badTypeResult = project::deserializeProject(badType);
    EXPECT_FALSE(badTypeResult.ok());
    EXPECT_TRUE(hasError(badTypeResult.diagnostics));
    EXPECT_TRUE(hasDiagContainingAny(badTypeResult.diagnostics, Severity::Error,
                                     {"scripting", "object"}))
        << joinDiagnostics(badTypeResult.diagnostics);

    // Path traversal in a stored script path must be rejected.
    auto pathTransform = [](std::string text) {
        return replaceAllText(text, "\"path\":\"units/tank.lua\"",
                              "\"path\":\"units/../escape.lua\"");
    };
    const std::vector<uint8_t> traversal = modifyManifest(*bytes, pathTransform, &found);
    ASSERT_TRUE(found);
    ASSERT_FALSE(traversal.empty());
    auto traversalResult = project::deserializeProject(traversal);
    EXPECT_FALSE(traversalResult.ok());
    EXPECT_TRUE(hasError(traversalResult.diagnostics));
    EXPECT_TRUE(hasDiagContainingAny(traversalResult.diagnostics, Severity::Error,
                                     {"path", ".."}))
        << joinDiagnostics(traversalResult.diagnostics);

    // Invalid mode type is rejected; unknown mode string safely falls back to Custom.
    bool foundMode = false;
    const std::vector<uint8_t> badModeType = modifyManifest(
        *bytes,
        [](std::string text) {
            return replaceAllText(text, "\"mode\":\"custom\"", "\"mode\":123");
        },
        &foundMode);
    ASSERT_TRUE(foundMode);
    ASSERT_FALSE(badModeType.empty());
    auto badModeTypeResult = project::deserializeProject(badModeType);
    EXPECT_FALSE(badModeTypeResult.ok());
    EXPECT_TRUE(hasError(badModeTypeResult.diagnostics));

    const std::vector<uint8_t> unknownMode = modifyManifest(
        *bytes,
        [](std::string text) {
            return replaceAllText(text, "\"mode\":\"custom\"", "\"mode\":\"future_mode\"");
        },
        &foundMode);
    ASSERT_TRUE(foundMode);
    ASSERT_FALSE(unknownMode.empty());
    auto unknownModeResult = project::deserializeProject(unknownMode);
    ASSERT_TRUE(unknownModeResult.ok()) << joinDiagnostics(unknownModeResult.diagnostics);
    EXPECT_EQ(unknownModeResult->scripting.unit.mode, UnitMode::Custom);

    // NaN in scripting floats must be rejected.
    const std::string healthText = "1234.5";
    bool foundHealth = false;
    const std::vector<uint8_t> nanArchive = modifyManifest(
        *bytes,
        [&](std::string text) {
            const std::string token = "\"health\":" + healthText;
            if (text.find(token) != std::string::npos) foundHealth = true;
            text = replaceAllText(text, token, "\"health\":NaN");
            return text;
        },
        &found);
    ASSERT_TRUE(found);
    ASSERT_FALSE(nanArchive.empty());
    EXPECT_TRUE(foundHealth) << "ambiguous test fixture: health literal not found in manifest";
    auto nanResult = project::deserializeProject(nanArchive);
    EXPECT_FALSE(nanResult.ok());
    EXPECT_TRUE(hasError(nanResult.diagnostics));

    // Serialization itself rejects an invalid script path.
    Model badModel = model;
    badModel.scripting.files[0].path = "../escape.lua";
    auto serialized = project::serializeProject(badModel);
    EXPECT_FALSE(serialized.ok());
    EXPECT_TRUE(hasError(serialized.diagnostics));
}

// ---------------------------------------------------------------------------
// LuaCompletion
// ---------------------------------------------------------------------------

TEST(ScriptingCompletionTest, OffersRecoilApiUnitDefFieldsAndPieceNames) {
    ScriptingFixture f = makeScriptingFixture();
    const auto all = buildLuaCompletions(f.model, f.model.scripting, "", 0);
    ASSERT_FALSE(all.empty());

    auto hasItem = [](const std::vector<LuaCompletionItem>& items, const std::string& label,
                      const std::string& kind = {}) {
        for (const LuaCompletionItem& item : items) {
            if (item.label != label) continue;
            if (!kind.empty() && item.kind != kind) continue;
            return true;
        }
        return false;
    };

    EXPECT_TRUE(hasItem(all, "Move")) << "Recoil UnitScript API function";
    EXPECT_TRUE(hasItem(all, "Turn"));
    EXPECT_TRUE(hasItem(all, "Spring.SetUnitPieceCollisionVolumeData"))
        << "Recoil Spring API function";
    EXPECT_TRUE(hasItem(all, "health", "field")) << "UnitDef parameter";
    EXPECT_TRUE(hasItem(all, "metalCost", "field"));
    EXPECT_TRUE(hasItem(all, "objectname", "field"));
    EXPECT_TRUE(hasItem(all, "turret", "piece")) << "model piece name";
    EXPECT_TRUE(hasItem(all, "barrel", "piece"));
    EXPECT_FALSE(hasItem(all, "ghost_piece"));

    // Prefix filtering.
    const std::string prefixSource = "heal";
    const auto filtered =
        buildLuaCompletions(f.model, f.model.scripting, prefixSource, prefixSource.size());
    ASSERT_FALSE(filtered.empty());
    bool foundHealth = false;
    for (const LuaCompletionItem& item : filtered) {
        EXPECT_TRUE(item.label.rfind("heal", 0) == 0 || item.label.rfind("Heal", 0) == 0)
            << item.label;
        if (item.label == "health") foundHealth = true;
    }
    EXPECT_TRUE(foundHealth);

    // UnitDef context after "unitDef." returns UnitDef fields.
    const std::string unitDefSource = "unitDef.";
    const auto unitDefItems =
        buildLuaCompletions(f.model, f.model.scripting, unitDefSource, unitDefSource.size());
    EXPECT_TRUE(hasItem(unitDefItems, "health", "field"));
    EXPECT_TRUE(hasItem(unitDefItems, "buildPic", "field"));
    EXPECT_TRUE(hasItem(unitDefItems, "category", "field"));

    // Spring namespace context.
    const std::string springSource = "Spring.SetUnit";
    const auto springItems = buildLuaCompletions(f.model, f.model.scripting, springSource,
                                                 springSource.size());
    EXPECT_TRUE(hasItem(springItems, "SetUnitPieceCollisionVolumeData"));
    EXPECT_TRUE(hasItem(springItems, "SetUnitCollisionVolumeData"));

    // Inside piece("...") string context returns matching model pieces.
    const std::string pieceSource = "local p = piece(\"tu";
    const auto pieceItems = buildLuaCompletions(f.model, f.model.scripting, pieceSource,
                                                pieceSource.size());
    EXPECT_TRUE(hasItem(pieceItems, "turret", "piece"));
    EXPECT_FALSE(hasItem(pieceItems, "barrel", "piece"));
    const std::string allPiecesSource = "local p = piece(\"";
    const auto allPieceItems = buildLuaCompletions(f.model, f.model.scripting, allPiecesSource,
                                                   allPiecesSource.size());
    EXPECT_TRUE(hasItem(allPieceItems, "base", "piece"));
    EXPECT_TRUE(hasItem(allPieceItems, "barrel", "piece"));
    EXPECT_TRUE(hasItem(allPieceItems, "wheel_l", "piece"));
}

// ---------------------------------------------------------------------------
// GameProject layout / export plan / apply
// ---------------------------------------------------------------------------

namespace {

std::string createFakeGameProject(TempDir& project) {
    project.mkdir("Units");
    project.mkdir("Scripts");
    project.mkdir("Weapons");
    project.mkdir("Objects3d");
    project.mkdir("UnitTextures");
    project.mkdir("gamedata");
    const std::string loaderText =
        "-- Read-only game loader fixture\n"
        "local directories = {\n"
        "    \"Units/\",\n"
        "    \"Scripts/\",\n"
        "    \"Weapons/\",\n"
        "    \"Objects3d/\",\n"
        "    \"UnitTextures/\",\n"
        "}\n"
        "return directories\n";
    EXPECT_TRUE(writeText(project.file("gamedata/defs.lua"), loaderText));
    return loaderText;
}

const PlannedGameFile* findPlannedFile(const UnitExportPlan& plan, const std::string& relative) {
    for (const PlannedGameFile& file : plan.files) {
        if (file.relativePath == relative) return &file;
    }
    return nullptr;
}

bool planContainsPath(const UnitExportPlan& plan, const std::string& relative) {
    return findPlannedFile(plan, relative) != nullptr;
}

std::string planPathList(const UnitExportPlan& plan) {
    std::string out;
    for (const PlannedGameFile& file : plan.files) {
        if (!out.empty()) out += ", ";
        out += file.relativePath;
    }
    return out;
}

Model makeGameProjectModel() {
    ScriptingFixture f = makeScriptingFixture();
    f.model.animations.clear();
    return f.model;
}

void addUnitExportWorkspaceFiles(Model& model) {
    const std::string freshUnitDef =
        generateScriptContent(ScriptFileKind::UnitDef, model, model.scripting).content;
    std::string editedUnitDef =
        replaceAllText(freshUnitDef, "health = 1234.5,", "health = 111,");
    const std::string endMarkerLine = std::string(kAutoEndMarker) + "\n";
    const size_t markerPos = editedUnitDef.find(endMarkerLine);
    ASSERT_NE(markerPos, std::string::npos) << editedUnitDef;
    editedUnitDef.insert(markerPos + endMarkerLine.size(), "    customField = \"keep\",\n");
    const size_t returnPos = editedUnitDef.find("return { tank = unitDef }");
    ASSERT_NE(returnPos, std::string::npos) << editedUnitDef;
    editedUnitDef.insert(returnPos,
                         "-- manual footer comment\nlocal manualHelper = true\n\n");

    ScriptFile unitDef;
    unitDef.path = "units/tank.lua";
    unitDef.kind = ScriptFileKind::UnitDef;
    unitDef.content = editedUnitDef;
    unitDef.lastGeneratedContent = freshUnitDef;
    unitDef.sourceFingerprint = "previous-fingerprint";
    unitDef.autoGenerated = true;
    unitDef.hasManualEdits = true;
    model.scripting.files.push_back(unitDef);

    const std::string script = generateScriptContentForPath(
        ScriptFileKind::UnitScript, "scripts/tank.lua", model, model.scripting).content;
    ScriptFile unitScript;
    unitScript.path = "scripts/tank.lua";
    unitScript.kind = ScriptFileKind::UnitScript;
    unitScript.content = script;
    unitScript.lastGeneratedContent = script;
    unitScript.autoGenerated = true;
    model.scripting.files.push_back(unitScript);

    ScriptFile custom;
    custom.path = "scripts/custom_tool.lua";
    custom.kind = ScriptFileKind::Other;
    custom.content = "-- manual custom tool\nreturn { ok = true }\n";
    model.scripting.files.push_back(custom);

    ScriptFile excluded;
    excluded.path = "scripts/generated/tank_collision.lua";
    excluded.kind = ScriptFileKind::Collision;
    excluded.content = "-- saved excluded collision\nreturn { custom = true }\n";
    excluded.lastGeneratedContent = "-- generated that must not be used\n";
    excluded.autoGenerated = true;
    excluded.excludedFromGeneration = true;
    model.scripting.files.push_back(excluded);
}

UnitExportOptions makeUnitExportOptions(const TempDir& project) {
    UnitExportOptions options;
    options.targetDirectory = project.str();
    options.exportModel = true;
    options.exportTextures = true;
    options.exportScripts = true;
    options.createDirectories = true;
    options.backupOverwritten = true;
    options.overwriteExisting = false;
    options.generateMissingScripts = true;
    return options;
}

} // namespace

TEST(ScriptingGameProjectTest, DetectLayoutReusesCasingAndRecordsReadOnlyLoaders) {
    TempDir project("scripting_game_");
    const std::string loaderText = createFakeGameProject(project);
    Model model = makeGameProjectModel();
    auto detected = detectGameProjectLayout(project.str(), model);
    ASSERT_TRUE(detected.ok()) << joinDiagnostics(detected.diagnostics);
    const GameProjectLayout& layout = *detected;
    EXPECT_TRUE(layout.rootExists);
    EXPECT_TRUE(layout.looksLikeGameProject);
    EXPECT_FALSE(layout.root.empty());
    EXPECT_EQ(layout.unitsDir, "Units");
    EXPECT_EQ(layout.scriptsDir, "Scripts");
    EXPECT_EQ(layout.weaponsDir, "Weapons");
    EXPECT_EQ(layout.objectsDir, "Objects3d");
    EXPECT_EQ(layout.texturesDir, "UnitTextures");
    EXPECT_EQ(layout.featuresDir, "features"); // missing directory uses Recoil default

    const auto loaderIt = std::find(layout.loaderFiles.begin(), layout.loaderFiles.end(),
                                    "gamedata/defs.lua");
    EXPECT_NE(loaderIt, layout.loaderFiles.end()) << "loader files must be recorded";
    EXPECT_TRUE(hasDiagContainingAny(detected.diagnostics, Severity::Info,
                                     {"gamedata/defs.lua"}))
        << joinDiagnostics(detected.diagnostics);

    EXPECT_EQ(mapCanonicalToGamePath(layout, "units/tank.lua"), "Units/tank.lua");
    EXPECT_EQ(mapCanonicalToGamePath(layout, "scripts/tank.lua"), "Scripts/tank.lua");
    EXPECT_EQ(mapCanonicalToGamePath(layout, "scripts/generated/tank_collision.lua"),
              "Scripts/generated/tank_collision.lua");
    EXPECT_EQ(mapCanonicalToGamePath(layout, "weapons/tank_weapons.lua"),
              "Weapons/tank_weapons.lua");
    EXPECT_EQ(mapCanonicalToGamePath(layout, "objects3d/tank.s3o"), "Objects3d/tank.s3o");
    EXPECT_EQ(mapCanonicalToGamePath(layout, "unittextures/tank.png"),
              "UnitTextures/tank.png");
    EXPECT_EQ(mapCanonicalToGamePath(layout, "features/tank_feature.lua"),
              "features/tank_feature.lua");
    EXPECT_EQ(mapCanonicalToGamePath(layout, "scripts/../escape.lua"), std::string());
    EXPECT_EQ(mapCanonicalToGamePath(layout, "custom/module.lua"), "custom/module.lua");
    // Loader content is untouched by layout detection.
    EXPECT_EQ(readText(project.file("gamedata/defs.lua")), loaderText);

    // Empty target path is rejected.
    EXPECT_FALSE(detectGameProjectLayout("", model).ok());
}

TEST(ScriptingGameProjectTest, BuildPlanMapsStructurePreservesManualCodeAndExcludesUnneeded) {
    TempDir project("scripting_plan_");
    const std::string loaderText = createFakeGameProject(project);
    Model model = makeGameProjectModel();
    addUnitExportWorkspaceFiles(model);
    const UnitExportOptions options = makeUnitExportOptions(project);

    auto planResult = buildUnitExportPlan(model, model.scripting, options);
    ASSERT_TRUE(planResult.ok()) << joinDiagnostics(planResult.diagnostics);
    const UnitExportPlan& plan = *planResult;
    EXPECT_FALSE(plan.hasErrors);
    EXPECT_EQ(plan.layout.unitsDir, "Units");
    EXPECT_EQ(plan.layout.scriptsDir, "Scripts");
    EXPECT_EQ(plan.layout.objectsDir, "Objects3d");
    EXPECT_EQ(plan.layout.texturesDir, "UnitTextures");

    const std::set<std::string> expectedPaths = {
        "Units/tank.lua",
        "Scripts/tank.lua",
        "Scripts/custom_tool.lua",
        "Scripts/generated/tank_collision.lua",
        "Weapons/tank_weapons.lua",
        "Objects3d/tank.s3o",
        "UnitTextures/tank.png",
    };
    std::set<std::string> actualPaths;
    for (const PlannedGameFile& file : plan.files) {
        actualPaths.insert(file.relativePath);
        EXPECT_FALSE(contains(file.relativePath, "features/")) << file.relativePath;
        EXPECT_FALSE(contains(file.relativePath, "animations")) << file.relativePath;
        EXPECT_FALSE(contains(file.relativePath, "gamedata/")) << file.relativePath;
    }
    EXPECT_EQ(actualPaths, expectedPaths) << planPathList(plan);
    for (const PlannedGameFile& file : plan.files) {
        EXPECT_FALSE(file.exists) << file.relativePath;
        EXPECT_TRUE(file.changed) << file.relativePath;
    }

    const PlannedGameFile* merged = findPlannedFile(plan, "Units/tank.lua");
    ASSERT_NE(merged, nullptr);
    EXPECT_EQ(merged->source, "script");
    EXPECT_EQ(merged->kind, ScriptFileKind::UnitDef);
    EXPECT_TRUE(merged->text);
    EXPECT_TRUE(merged->overwrittenByMerge);
    EXPECT_TRUE(merged->oldText.empty());
    EXPECT_TRUE(contains(merged->newText, "health = 1234.5"))
        << merged->newText;
    EXPECT_FALSE(contains(merged->newText, "health = 111"));
    EXPECT_TRUE(contains(merged->newText, "customField = \"keep\""))
        << "manual field outside auto block must be preserved";
    EXPECT_TRUE(contains(merged->newText, "-- manual footer comment"))
        << "manual code outside auto block must be preserved";
    EXPECT_TRUE(contains(merged->newText, "local manualHelper = true"));
    expectLuaValid(merged->newText);

    const PlannedGameFile* unitScript = findPlannedFile(plan, "Scripts/tank.lua");
    ASSERT_NE(unitScript, nullptr);
    EXPECT_EQ(unitScript->kind, ScriptFileKind::UnitScript);
    EXPECT_TRUE(contains(unitScript->newText, "script.Create"));
    EXPECT_TRUE(hasPieceDeclaration(unitScript->newText, "turret"));
    expectLuaValid(unitScript->newText);

    const PlannedGameFile* custom = findPlannedFile(plan, "Scripts/custom_tool.lua");
    ASSERT_NE(custom, nullptr);
    EXPECT_EQ(custom->kind, ScriptFileKind::Other);
    EXPECT_EQ(custom->newText, "-- manual custom tool\nreturn { ok = true }\n");

    const PlannedGameFile* excluded = findPlannedFile(plan, "Scripts/generated/tank_collision.lua");
    ASSERT_NE(excluded, nullptr);
    EXPECT_EQ(excluded->newText, "-- saved excluded collision\nreturn { custom = true }\n");
    EXPECT_FALSE(excluded->overwrittenByMerge);

    const PlannedGameFile* weaponDefs = findPlannedFile(plan, "Weapons/tank_weapons.lua");
    ASSERT_NE(weaponDefs, nullptr);
    EXPECT_EQ(weaponDefs->kind, ScriptFileKind::WeaponDefs);
    expectLuaValid(weaponDefs->newText);

    const PlannedGameFile* modelFile = findPlannedFile(plan, "Objects3d/tank.s3o");
    ASSERT_NE(modelFile, nullptr);
    EXPECT_EQ(modelFile->source, "model");
    EXPECT_FALSE(modelFile->text);
    ASSERT_GT(modelFile->bytes.size(), 16u);
    const std::string magic(modelFile->bytes.begin(),
                            modelFile->bytes.begin() + std::min<size_t>(11, modelFile->bytes.size()));
    EXPECT_EQ(magic, "Spring unit");

    const PlannedGameFile* texture = findPlannedFile(plan, "UnitTextures/tank.png");
    ASSERT_NE(texture, nullptr);
    EXPECT_EQ(texture->source, "texture");
    EXPECT_FALSE(texture->text);
    EXPECT_EQ(texture->bytes, model.textures[0].data);

    // Scripts/generated does not exist in the fixture project and must be created.
    EXPECT_NE(std::find(plan.directoriesToCreate.begin(), plan.directoriesToCreate.end(),
                        "Scripts/generated"),
              plan.directoriesToCreate.end());

    const std::string preview = formatUnitExportPlanPreview(plan);
    for (const std::string& rel : expectedPaths) {
        EXPECT_TRUE(contains(preview, rel)) << rel << "\n" << preview;
    }
    EXPECT_TRUE(contains(preview, "gamedata/defs.lua"));
    EXPECT_FALSE(plan.needsOverwriteConfirmation);

    // Loader file content is unchanged during planning/preview.
    EXPECT_EQ(readText(project.file("gamedata/defs.lua")), loaderText);

    // Requesting FeatureDefs explicitly produces it; otherwise it is absent.
    UnitExportOptions featureOptions = options;
    featureOptions.categories = {ScriptFileKind::FeatureDefs};
    featureOptions.exportModel = false;
    featureOptions.exportTextures = false;
    auto featurePlanResult = buildUnitExportPlan(model, model.scripting, featureOptions);
    ASSERT_TRUE(featurePlanResult.ok()) << joinDiagnostics(featurePlanResult.diagnostics);
    const UnitExportPlan& featurePlan = *featurePlanResult;
    EXPECT_TRUE(planContainsPath(featurePlan, "features/tank_feature.lua"))
        << planPathList(featurePlan);
    EXPECT_FALSE(planContainsPath(featurePlan, "Units/tank.lua"));
    const PlannedGameFile* feature = findPlannedFile(featurePlan, "features/tank_feature.lua");
    ASSERT_NE(feature, nullptr);
    expectLuaValid(feature->newText);
}

TEST(ScriptingGameProjectTest, ApplyRequiresOverwriteConfirmationBacksUpAndKeepsLoaders) {
    TempDir project("scripting_apply_");
    const std::string loaderText = createFakeGameProject(project);
    Model model = makeGameProjectModel();
    addUnitExportWorkspaceFiles(model);

    const std::string existingText = "-- EXISTING MANUAL UNITDEF\nreturn {}\n";
    ASSERT_TRUE(writeText(project.file("Units/tank.lua"), existingText));

    UnitExportOptions options = makeUnitExportOptions(project);
    auto planResult = buildUnitExportPlan(model, model.scripting, options);
    ASSERT_TRUE(planResult.ok()) << joinDiagnostics(planResult.diagnostics);
    const UnitExportPlan& plan = *planResult;
    EXPECT_TRUE(plan.needsOverwriteConfirmation);
    const PlannedGameFile* existingPlanFile = findPlannedFile(plan, "Units/tank.lua");
    ASSERT_NE(existingPlanFile, nullptr);
    EXPECT_TRUE(existingPlanFile->exists);
    EXPECT_TRUE(existingPlanFile->changed);
    EXPECT_EQ(existingPlanFile->oldText, existingText);
    EXPECT_TRUE(contains(existingPlanFile->newText, "health = 1234.5"));

    // Preview contains a unified diff for the changed text file.
    const std::string preview = formatUnitExportPlanPreview(plan);
    EXPECT_TRUE(contains(preview, "--- a/Units/tank.lua")) << preview;
    EXPECT_TRUE(contains(preview, "+++ b/Units/tank.lua")) << preview;
    EXPECT_TRUE(contains(preview, "-return {}")) << preview;
    EXPECT_TRUE(contains(preview, "+local unitDef = {")) << preview;

    // Without explicit overwrite confirmation apply refuses and writes nothing.
    UnitExportOptions refusedOptions = options;
    refusedOptions.overwriteExisting = false;
    auto refused = applyUnitExportPlan(plan, refusedOptions);
    EXPECT_FALSE(refused.ok());
    EXPECT_TRUE(hasError(refused.diagnostics)) << joinDiagnostics(refused.diagnostics);
    EXPECT_TRUE(hasDiagContainingAny(refused.diagnostics, Severity::Error,
                                     {"overwriteExisting=false", "подтвержд"}))
        << joinDiagnostics(refused.diagnostics);
    EXPECT_EQ(readText(project.file("Units/tank.lua")), existingText);
    EXPECT_FALSE(fileExists(project.file("Scripts/tank.lua")));
    EXPECT_FALSE(fileExists(project.file("Scripts/custom_tool.lua")));
    EXPECT_FALSE(fileExists(project.file("Scripts/generated/tank_collision.lua")));
    EXPECT_FALSE(fileExists(project.file("Weapons/tank_weapons.lua")));
    EXPECT_FALSE(fileExists(project.file("Objects3d/tank.s3o")));
    EXPECT_FALSE(fileExists(project.file("UnitTextures/tank.png")));
    EXPECT_FALSE(fileExists(project.file(".rme_backups")));

    // With confirmation + backups the plan is applied atomically and loaders stay intact.
    UnitExportOptions applyOptions = options;
    applyOptions.overwriteExisting = true;
    applyOptions.backupOverwritten = true;
    auto applied = applyUnitExportPlan(plan, applyOptions);
    ASSERT_TRUE(applied.ok()) << joinDiagnostics(applied.diagnostics);
    const UnitExportApplyResult& result = *applied;
    EXPECT_TRUE(hasDiagContainingAny(result.diagnostics, Severity::Info, {"Экспорт завершён"}))
        << joinDiagnostics(result.diagnostics);
    for (const PlannedGameFile& file : plan.files) {
        EXPECT_TRUE(fileExists(project.file(file.relativePath))) << file.relativePath;
        EXPECT_EQ(readBytes(project.file(file.relativePath)), file.bytes) << file.relativePath;
        EXPECT_NE(std::find(result.filesWritten.begin(), result.filesWritten.end(),
                            file.relativePath),
                  result.filesWritten.end())
            << file.relativePath;
    }
    EXPECT_EQ(readText(project.file("Units/tank.lua")), existingPlanFile->newText);
    EXPECT_EQ(readText(project.file("gamedata/defs.lua")), loaderText);

    ASSERT_FALSE(result.backupFiles.empty());
    std::string unitBackupRel;
    for (const std::string& backupRel : result.backupFiles) {
        EXPECT_TRUE(backupRel.rfind(".rme_backups/", 0) == 0) << backupRel;
        EXPECT_TRUE(fileExists(project.file(backupRel))) << backupRel;
        if (backupRel.size() >= std::string("Units/tank.lua").size() &&
            backupRel.compare(backupRel.size() - std::string("Units/tank.lua").size(),
                              std::string("Units/tank.lua").size(), "Units/tank.lua") == 0) {
            unitBackupRel = backupRel;
        }
    }
    ASSERT_FALSE(unitBackupRel.empty()) << "missing backup for overwritten Units/tank.lua";
    EXPECT_EQ(readText(project.file(unitBackupRel)), existingText);
    EXPECT_TRUE(contains(readText(project.file("Units/tank.lua")), "customField = \"keep\""));
    expectLuaValid(readText(project.file("Units/tank.lua")));

    // Hierarchy directories created as planned.
    for (const std::string& dir : plan.directoriesToCreate) {
        std::error_code ec;
        EXPECT_TRUE(std::filesystem::is_directory(project.path() / dir, ec)) << dir;
    }
    EXPECT_EQ(readText(project.file("gamedata/defs.lua")), loaderText);
}

TEST(ScriptingGameProjectTest, CreateDirectoriesOptionAndDirectoryCreation) {
    TempDir emptyProject("scripting_dirs_");
    Model model = makeGameProjectModel();
    addUnitExportWorkspaceFiles(model);
    model.textures.clear();
    model.texture1.clear();
    model.materials[0].colorTexture.clear();

    UnitExportOptions noCreate = makeUnitExportOptions(emptyProject);
    noCreate.createDirectories = false;
    auto refused = buildUnitExportPlan(model, model.scripting, noCreate);
    EXPECT_FALSE(refused.ok());
    EXPECT_TRUE(hasError(refused.diagnostics)) << joinDiagnostics(refused.diagnostics);
    EXPECT_TRUE(hasDiagContainingAny(refused.diagnostics, Severity::Error,
                                     {"createDirectories", "Directory"}))
        << joinDiagnostics(refused.diagnostics);
    EXPECT_FALSE(fileExists(emptyProject.file("Units")));
    EXPECT_FALSE(fileExists(emptyProject.file("objects3d")));

    UnitExportOptions create = makeUnitExportOptions(emptyProject);
    create.createDirectories = true;
    auto planResult = buildUnitExportPlan(model, model.scripting, create);
    ASSERT_TRUE(planResult.ok()) << joinDiagnostics(planResult.diagnostics);
    const UnitExportPlan& plan = *planResult;
    EXPECT_FALSE(plan.directoriesToCreate.empty());
    auto applied = applyUnitExportPlan(plan, create);
    ASSERT_TRUE(applied.ok()) << joinDiagnostics(applied.diagnostics);
    ASSERT_FALSE(applied->directoriesCreated.empty());
    for (const std::string& dir : applied->directoriesCreated) {
        std::error_code ec;
        EXPECT_TRUE(std::filesystem::is_directory(emptyProject.path() / dir, ec)) << dir;
    }
    for (const PlannedGameFile& file : plan.files) {
        EXPECT_TRUE(fileExists(emptyProject.file(file.relativePath))) << file.relativePath;
    }
}

TEST(ScriptingGameProjectTest, DuplicateOutputPathsAndLoaderCollisionAreRejected) {
    TempDir project("scripting_collision_");
    createFakeGameProject(project);
    Model model = makeGameProjectModel();
    addUnitExportWorkspaceFiles(model);
    UnitExportOptions options = makeUnitExportOptions(project);
    options.exportModel = false;
    options.exportTextures = false;

    // Loader file path in the workspace must never be overwritten.
    Model loaderCollision = model;
    ScriptFile malicious;
    malicious.path = "gamedata/defs.lua";
    malicious.kind = ScriptFileKind::Other;
    malicious.content = "-- must not overwrite loader\n";
    loaderCollision.scripting.files.push_back(malicious);
    auto loaderResult = buildUnitExportPlan(loaderCollision, loaderCollision.scripting, options);
    EXPECT_FALSE(loaderResult.ok());
    EXPECT_TRUE(hasError(loaderResult.diagnostics)) << joinDiagnostics(loaderResult.diagnostics);
    EXPECT_TRUE(hasDiagContainingAny(loaderResult.diagnostics, Severity::Error,
                                     {"loader", "gamedata/defs.lua"}))
        << joinDiagnostics(loaderResult.diagnostics);
    EXPECT_TRUE(contains(readText(project.file("gamedata/defs.lua")), "Read-only game loader"));

    // Two workspace entries mapping to the same game path must fail planning.
    Model duplicatePath = model;
    duplicatePath.scripting.files.push_back(
        {"units/tank.lua", ScriptFileKind::UnitDef, "-- duplicate\n", "", "", false, false, false});
    UnitExportOptions duplicateOptions = options;
    duplicateOptions.categories = {ScriptFileKind::UnitDef};
    auto duplicateResult =
        buildUnitExportPlan(duplicatePath, duplicatePath.scripting, duplicateOptions);
    EXPECT_FALSE(duplicateResult.ok());
    EXPECT_TRUE(hasError(duplicateResult.diagnostics))
        << joinDiagnostics(duplicateResult.diagnostics);
    EXPECT_TRUE(hasDiagContainingAny(duplicateResult.diagnostics, Severity::Error,
                                     {"collision", "Units/tank.lua"}))
        << joinDiagnostics(duplicateResult.diagnostics);
}

} // namespace rme
