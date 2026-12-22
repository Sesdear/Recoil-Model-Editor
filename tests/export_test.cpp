#include <gtest/gtest.h>

#include "TestUtils.h"

#include "animation/Animation.h"
#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"
#include "core/Validation.h"
#include "exporters/LuaAnimation.h"
#include "exporters/LuaExport.h"
#include "exporters/PackageExporter.h"
#include "formats/s3o/S3OFormat.h"
#include "materials/Texture.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

std::string stripComments(const std::string& code) {
    std::string out;
    out.reserve(code.size());
    size_t lineStart = 0;
    while (lineStart <= code.size()) {
        size_t lineEnd = code.find('\n', lineStart);
        if (lineEnd == std::string::npos) lineEnd = code.size();
        const size_t comment = code.find("--", lineStart);
        const size_t contentEnd =
            (comment != std::string::npos && comment < lineEnd) ? comment : lineEnd;
        out.append(code, lineStart, contentEnd - lineStart);
        if (lineEnd < code.size()) out.push_back('\n');
        if (lineEnd == code.size()) break;
        lineStart = lineEnd + 1;
    }
    return out;
}

std::string luaUnescape(const std::string& raw) {
    std::string out;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] != '\\' || i + 1 >= raw.size()) {
            out.push_back(raw[i]);
            continue;
        }
        const char next = raw[++i];
        switch (next) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case '\\': out.push_back('\\'); break;
            case '"': out.push_back('"'); break;
            case '\'': out.push_back('\''); break;
            default:
                if (std::isdigit(static_cast<unsigned char>(next))) {
                    int value = 0;
                    int digits = 0;
                    while (digits < 3 && i + 1 < raw.size() &&
                           std::isdigit(static_cast<unsigned char>(raw[i + 1]))) {
                        value = value * 10 + (raw[++i] - '0');
                        ++digits;
                    }
                    out.push_back(static_cast<char>(value));
                } else {
                    out.push_back(next);
                }
                break;
        }
    }
    return out;
}

bool identifierBoundary(const std::string& text, size_t pos) {
    if (pos == 0) return true;
    const unsigned char prev = static_cast<unsigned char>(text[pos - 1]);
    return !(std::isalnum(prev) || prev == '_');
}

std::optional<std::string> findLuaStringAssign(const std::string& raw, const std::string& key) {
    const std::string code = stripComments(raw);
    size_t pos = 0;
    while ((pos = code.find(key, pos)) != std::string::npos) {
        const size_t start = pos;
        pos += key.size();
        if (!identifierBoundary(code, start)) continue;
        size_t i = pos;
        while (i < code.size() && std::isspace(static_cast<unsigned char>(code[i]))) ++i;
        if (i >= code.size() || code[i] != '=') continue;
        ++i;
        while (i < code.size() && std::isspace(static_cast<unsigned char>(code[i]))) ++i;
        if (i >= code.size() || code[i] != '"') continue;
        ++i;
        std::string rawValue;
        bool escaped = false;
        for (; i < code.size(); ++i) {
            const char c = code[i];
            if (escaped) {
                rawValue.push_back('\\');
                rawValue.push_back(c);
                escaped = false;
                continue;
            }
            if (c == '\\') {
                escaped = true;
                continue;
            }
            if (c == '"') return luaUnescape(rawValue);
            rawValue.push_back(c);
        }
    }
    return std::nullopt;
}

std::optional<bool> findLuaBoolAssign(const std::string& raw, const std::string& key) {
    const std::string code = stripComments(raw);
    size_t pos = 0;
    while ((pos = code.find(key, pos)) != std::string::npos) {
        const size_t start = pos;
        pos += key.size();
        if (!identifierBoundary(code, start)) continue;
        size_t i = pos;
        while (i < code.size() && std::isspace(static_cast<unsigned char>(code[i]))) ++i;
        if (i >= code.size() || code[i] != '=') continue;
        ++i;
        while (i < code.size() && std::isspace(static_cast<unsigned char>(code[i]))) ++i;
        const auto nextIsBoundary = [&](size_t end) {
            if (end >= code.size()) return true;
            const unsigned char next = static_cast<unsigned char>(code[end]);
            return !(std::isalnum(next) || next == '_');
        };
        if (code.compare(i, 4, "true") == 0 && nextIsBoundary(i + 4)) return true;
        if (code.compare(i, 5, "false") == 0 && nextIsBoundary(i + 5)) return false;
    }
    return std::nullopt;
}

std::optional<Vec3> findLuaVec3Assign(const std::string& raw, const std::string& key) {
    const std::string code = stripComments(raw);
    size_t pos = 0;
    while ((pos = code.find(key, pos)) != std::string::npos) {
        const size_t start = pos;
        pos += key.size();
        if (!identifierBoundary(code, start)) continue;
        size_t i = pos;
        while (i < code.size() && std::isspace(static_cast<unsigned char>(code[i]))) ++i;
        if (i >= code.size() || code[i] != '=') continue;
        ++i;
        while (i < code.size() && std::isspace(static_cast<unsigned char>(code[i]))) ++i;
        if (i >= code.size() || code[i] != '{') continue;
        ++i;
        const size_t close = code.find('}', i);
        if (close == std::string::npos) return std::nullopt;
        std::string inner = code.substr(i, close - i);
        for (char& c : inner) {
            if (c == ',') c = ' ';
        }
        float values[3] = {0, 0, 0};
        const char* begin = inner.c_str();
        char* end = nullptr;
        bool ok = true;
        for (int k = 0; k < 3; ++k) {
            values[k] = std::strtof(begin, &end);
            if (end == begin || !std::isfinite(values[k])) {
                ok = false;
                break;
            }
            begin = end;
        }
        if (ok) return Vec3(values[0], values[1], values[2]);
    }
    return std::nullopt;
}

bool containsWordValue(const std::string& raw, const std::string& key, const std::string& value) {
    const auto parsed = findLuaStringAssign(raw, key);
    return parsed.has_value() && *parsed == value;
}

TextureImage solidImage(int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    TextureImage img;
    img.width = w;
    img.height = h;
    img.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (size_t i = 0; i < static_cast<size_t>(w) * static_cast<size_t>(h); ++i) {
        img.rgba[i * 4 + 0] = r;
        img.rgba[i * 4 + 1] = g;
        img.rgba[i * 4 + 2] = b;
        img.rgba[i * 4 + 3] = a;
    }
    return img;
}

TextureAsset makePngAsset(const std::string& name, uint8_t r, uint8_t g, uint8_t b) {
    auto res = makeTextureAsset(name, solidImage(8, 8, r, g, b));
    EXPECT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
    return res.ok() ? *res : TextureAsset{};
}

bool containsFile(const std::vector<std::string>& files, const std::string& rel) {
    return std::find(files.begin(), files.end(), rel) != files.end();
}

/// Runs the generated UnitDef through the Lua interpreter and checks the
/// returned table shape. Returns the lines printed by the harness or empty if
/// Lua is not available.
std::optional<std::vector<std::string>> runUnitDefWithLua(const std::string& luaFile,
                                                          const TempDir& dir) {
    std::string luaPath;
    if (!findExecutableOnPath("lua", luaPath)) return std::nullopt;
    const std::string harness = dir.file("unitdef_harness.lua");
    writeText(harness,
              "local defs = dofile(arg[1])\n"
              "if type(defs) ~= 'table' then os.exit(3) end\n"
              "local count = 0\n"
              "local ud = nil\n"
              "local key = nil\n"
              "for k, v in pairs(defs) do count = count + 1; key = k; ud = v end\n"
              "if count ~= 1 or type(ud) ~= 'table' then os.exit(4) end\n"
              "io.write(tostring(key), '\\n')\n"
              "io.write(tostring(ud.name), '\\n')\n"
              "io.write(tostring(ud.objectname), '\\n')\n"
              "io.write(tostring(ud.script), '\\n')\n"
              "io.write(tostring(ud.side), '\\n')\n");
    const ProcessResult proc = runProcess({luaPath, harness, luaFile}, std::string(), {}, 10000);
    if (!proc.started) return std::nullopt;
    EXPECT_TRUE(proc.exited) << proc.err;
    EXPECT_EQ(proc.exitCode, 0) << proc.err;
    if (proc.exitCode != 0) return std::nullopt;
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= proc.out.size()) {
        const size_t nl = proc.out.find('\n', start);
        if (nl == std::string::npos) {
            if (start < proc.out.size()) lines.push_back(proc.out.substr(start));
            break;
        }
        lines.push_back(proc.out.substr(start, nl - start));
        start = nl + 1;
    }
    return lines;
}

// ---------------------------------------------------------------------------
// UnitDef and collision fragment generators
// ---------------------------------------------------------------------------

TEST(LuaExportTest, UnitDefContainsFieldsCollisionValuesAndReturnsMap) {
    Model model = Model::makeDefault("My Unit");
    model.name = "My Unit";
    model.texture1 = "unittextures/body.png";
    ExportSettings& es = model.exportSettings;
    es.unitName = "my_unit";
    es.side = "ARM";
    es.objectName = "my_model.s3o";
    es.scriptName = "scripts/custom/my_unit.lua";
    model.unitCollision.type = CollisionType::Box;
    model.unitCollision.scales = Vec3(2, 3, 4);
    model.unitCollision.offsets = Vec3(0.5f, -0.25f, 1.0f);
    model.selectionCollision.type = CollisionType::Cylinder;
    model.selectionCollision.axis = Axis::X;
    model.selectionCollision.scales = Vec3(5, 6, 7);
    model.selectionCollision.offsets = Vec3(0, 1, 0);
    model.usePieceCollisionVolumes = true;
    model.usePieceSelectionVolumes = false;

    std::vector<Diagnostic> diags;
    const std::string code = generateUnitDefLua(model, &diags);
    expectLuaValid(code);

    EXPECT_TRUE(containsWordValue(code, "name", "my_unit"));
    EXPECT_TRUE(containsWordValue(code, "humanName", "My Unit"));
    EXPECT_TRUE(containsWordValue(code, "side", "ARM"));
    EXPECT_TRUE(containsWordValue(code, "objectname", "my_model.s3o"));
    EXPECT_TRUE(containsWordValue(code, "script", "custom/my_unit.lua"));
    EXPECT_TRUE(containsWordValue(code, "collisionVolumeType", "Box"));
    EXPECT_TRUE(containsWordValue(code, "selectionVolumeType", "CylinderX"));
    const auto collisionScales = findLuaVec3Assign(code, "collisionVolumeScales");
    ASSERT_TRUE(collisionScales.has_value());
    EXPECT_VEC3_NEAR(*collisionScales, Vec3(2, 3, 4), 1e-4f);
    const auto collisionOffsets = findLuaVec3Assign(code, "collisionVolumeOffsets");
    ASSERT_TRUE(collisionOffsets.has_value());
    EXPECT_VEC3_NEAR(*collisionOffsets, Vec3(0.5f, -0.25f, 1.0f), 1e-4f);
    const auto selectionScales = findLuaVec3Assign(code, "selectionVolumeScales");
    ASSERT_TRUE(selectionScales.has_value());
    EXPECT_VEC3_NEAR(*selectionScales, Vec3(5, 6, 7), 1e-4f);
    const auto selectionOffsets = findLuaVec3Assign(code, "selectionVolumeOffsets");
    ASSERT_TRUE(selectionOffsets.has_value());
    EXPECT_VEC3_NEAR(*selectionOffsets, Vec3(0, 1, 0), 1e-4f);
    EXPECT_EQ(findLuaBoolAssign(code, "usePieceCollisionVolumes"), std::optional<bool>(true));
    EXPECT_EQ(findLuaBoolAssign(code, "usePieceSelectionVolumes"), std::optional<bool>(false));
    // Object name is a plain base .s3o filename and script stays relative.
    const auto objectName = findLuaStringAssign(code, "objectname");
    ASSERT_TRUE(objectName.has_value());
    EXPECT_EQ(objectName->find('/'), std::string::npos);
    EXPECT_EQ(objectName->find('\\'), std::string::npos);
    EXPECT_NE(objectName->rfind(".s3o"), std::string::npos);
    const auto scriptValue = findLuaStringAssign(code, "script");
    ASSERT_TRUE(scriptValue.has_value());
    EXPECT_EQ(scriptValue->find(".."), std::string::npos);
    EXPECT_NE(scriptValue->rfind(".lua"), std::string::npos);
    EXPECT_NE(scriptValue->rfind("scripts/", 0), 0u);
    EXPECT_NE(scriptValue->rfind("/", 0), 0u);
    // Disabled is never emitted as a UnitDef volume type.
    EXPECT_EQ(stripComments(code).find("\"Disabled\""), std::string::npos);
    // Diagnostics include minimal UnitDef warning.
    EXPECT_TRUE(hasWarning(diags)) << joinDiagnostics(diags);
    EXPECT_TRUE(hasDiagContainingAny(diags, Severity::Warning, {"minimal", "game-specific", "UnitDef"}))
        << joinDiagnostics(diags);

    // Semantic check through the Lua interpreter: returns { [unitname] = unitDef }.
    TempDir tmp("lua_unitdef_");
    const std::string luaFile = tmp.file("unitdef.lua");
    ASSERT_TRUE(writeText(luaFile, code));
    const auto lines = runUnitDefWithLua(luaFile, tmp);
    if (lines.has_value()) {
        ASSERT_GE(lines->size(), 5u) << "unexpected harness output";
        EXPECT_EQ((*lines)[0], "my_unit");
        EXPECT_EQ((*lines)[1], "my_unit");
        EXPECT_EQ((*lines)[2], "my_model.s3o");
        EXPECT_EQ((*lines)[3], "custom/my_unit.lua");
        EXPECT_EQ((*lines)[4], "ARM");
    }
}

TEST(LuaExportTest, DisabledVolumesOmittedAndWarned) {
    Model model = Model::makeDefault("novol");
    model.exportSettings.unitName = "novol";
    model.exportSettings.side = "CORE";
    model.exportSettings.objectName = "novol.s3o";
    model.unitCollision.type = CollisionType::Disabled;
    model.selectionCollision.type = CollisionType::Disabled;
    model.usePieceCollisionVolumes = false;
    model.usePieceSelectionVolumes = false;

    std::vector<Diagnostic> unitDiags;
    const std::string unitCode = generateUnitDefLua(model, &unitDiags);
    expectLuaValid(unitCode);
    // Disabled volumes produce no volume fields and never emit "Disabled".
    const std::string unitCodeNoComments = stripComments(unitCode);
    EXPECT_EQ(unitCodeNoComments.find("collisionVolumeType"), std::string::npos);
    EXPECT_EQ(unitCodeNoComments.find("collisionVolumeScales"), std::string::npos);
    EXPECT_EQ(unitCodeNoComments.find("collisionVolumeOffsets"), std::string::npos);
    EXPECT_EQ(unitCodeNoComments.find("selectionVolumeType"), std::string::npos);
    EXPECT_EQ(unitCodeNoComments.find("selectionVolumeScales"), std::string::npos);
    EXPECT_EQ(unitCodeNoComments.find("selectionVolumeOffsets"), std::string::npos);
    EXPECT_EQ(unitCodeNoComments.find("\"Disabled\""), std::string::npos);
    EXPECT_EQ(findLuaBoolAssign(unitCode, "usePieceCollisionVolumes"), std::optional<bool>(false));
    EXPECT_EQ(findLuaBoolAssign(unitCode, "usePieceSelectionVolumes"), std::optional<bool>(false));
    EXPECT_TRUE(hasWarning(unitDiags)) << joinDiagnostics(unitDiags);
    EXPECT_TRUE(hasDiagContainingAny(unitDiags, Severity::Warning,
                                     {"collision volume is disabled", "no documented",
                                      "omitted", "collisionVolume"}))
        << joinDiagnostics(unitDiags);
    EXPECT_TRUE(hasDiagContainingAny(unitDiags, Severity::Warning,
                                     {"selection volume is disabled", "selectionVolume", "omitted"}))
        << joinDiagnostics(unitDiags);

    // Collision fragment also omits disabled fields and warns.
    std::vector<Diagnostic> fragDiags;
    const std::string fragCode = generateCollisionFragmentLua(model, &fragDiags);
    expectLuaValid(fragCode);
    const std::string fragNoComments = stripComments(fragCode);
    EXPECT_EQ(fragNoComments.find("collisionVolumeType"), std::string::npos);
    EXPECT_EQ(fragNoComments.find("selectionVolumeType"), std::string::npos);
    EXPECT_EQ(fragNoComments.find("\"Disabled\""), std::string::npos);
    EXPECT_TRUE(hasWarning(fragDiags)) << joinDiagnostics(fragDiags);
    // Fragment is a bare table (no UnitDef identity fields).
    EXPECT_EQ(fragNoComments.find("objectname"), std::string::npos);
    EXPECT_EQ(fragNoComments.find("humanName"), std::string::npos);
    EXPECT_NE(fragNoComments.find("return"), std::string::npos); // returns a table
}

TEST(LuaExportTest, CylinderAxesSuffixAndCollisionFragmentValues) {
    for (Axis axis : {Axis::X, Axis::Y, Axis::Z}) {
        SCOPED_TRACE(static_cast<int>(axis));
        Model model = Model::makeDefault("cyl");
        model.exportSettings.unitName = "cyl";
        model.unitCollision.type = CollisionType::Cylinder;
        model.unitCollision.axis = axis;
        model.unitCollision.scales = Vec3(1, 2, 3);
        model.unitCollision.offsets = Vec3(0.1f, 0.2f, 0.3f);
        model.selectionCollision.type = CollisionType::Disabled;
        std::vector<Diagnostic> diags;
        const std::string code = generateUnitDefLua(model, &diags);
        expectLuaValid(code);
        const std::string expected =
            axis == Axis::X ? "CylinderX" : axis == Axis::Y ? "CylinderY" : "CylinderZ";
        EXPECT_TRUE(containsWordValue(code, "collisionVolumeType", expected))
            << "expected " << expected << "\n" << code;
        EXPECT_FALSE(containsWordValue(code, "collisionVolumeType", "Cylinder"));
        EXPECT_FALSE(containsWordValue(code, "collisionVolumeType", "Disabled"));
        EXPECT_EQ(stripComments(code).find("selectionVolumeType"), std::string::npos);
    }

    // Collision fragment emits documented fields and all flags, with selection=Sphere.
    Model model = Model::makeDefault("frag_unit");
    model.name = "Frag Unit";
    model.exportSettings.unitName = "frag_unit";
    model.unitCollision.type = CollisionType::Ellipsoid;
    model.unitCollision.scales = Vec3(2.5f, 3.5f, 4.5f);
    model.unitCollision.offsets = Vec3(-1, 0, 1);
    model.selectionCollision.type = CollisionType::Sphere;
    model.selectionCollision.scales = Vec3(6, 6, 6);
    model.selectionCollision.offsets = Vec3(0.5f, 0.5f, 0.5f);
    model.usePieceCollisionVolumes = true;
    model.usePieceSelectionVolumes = true;
    std::vector<Diagnostic> diags;
    const std::string frag = generateCollisionFragmentLua(model, &diags);
    expectLuaValid(frag);
    EXPECT_TRUE(containsWordValue(frag, "collisionVolumeType", "Ellipsoid"));
    EXPECT_TRUE(containsWordValue(frag, "selectionVolumeType", "Sphere"));
    const auto scales = findLuaVec3Assign(frag, "collisionVolumeScales");
    ASSERT_TRUE(scales.has_value());
    EXPECT_VEC3_NEAR(*scales, Vec3(2.5f, 3.5f, 4.5f), 1e-4f);
    const auto selectionScales = findLuaVec3Assign(frag, "selectionVolumeScales");
    ASSERT_TRUE(selectionScales.has_value());
    EXPECT_VEC3_NEAR(*selectionScales, Vec3(6, 6, 6), 1e-4f);
    EXPECT_EQ(findLuaBoolAssign(frag, "usePieceCollisionVolumes"), std::optional<bool>(true));
    EXPECT_EQ(findLuaBoolAssign(frag, "usePieceSelectionVolumes"), std::optional<bool>(true));
    // usePieceSelectionVolumes warns that per-piece selection volumes are not exported.
    EXPECT_TRUE(hasWarning(diags)) << joinDiagnostics(diags);
    EXPECT_TRUE(hasDiagContainingAny(diags, Severity::Warning,
                                     {"usePieceSelectionVolumes", "selection volumes", "piece selection"}))
        << joinDiagnostics(diags);
    // Fragment does not emit UnitDef identity fields.
    EXPECT_FALSE(findLuaStringAssign(frag, "objectname").has_value());
    EXPECT_FALSE(findLuaStringAssign(frag, "humanName").has_value());
    EXPECT_FALSE(findLuaStringAssign(frag, "script").has_value());
}

TEST(LuaExportTest, LuaQuoteAndNumericFormattingAreSafe) {
    const std::vector<std::string> tricky = {
        "plain", "quote\"inside", "back\\slash", "line\nbreak", "carriage\rreturn",
        "tab\there", "ctrl\x01char", "all\"\\\n\r\t\x02", "utf8_\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82",
    };
    for (const std::string& text : tricky) {
        const std::string quoted = luaQuote(text);
        ASSERT_GE(quoted.size(), 2u) << text;
        EXPECT_EQ(quoted.front(), '"');
        EXPECT_EQ(quoted.back(), '"');
        // No raw control characters inside the quoted literal.
        for (char c : quoted) {
            EXPECT_GE(static_cast<unsigned char>(c), 0x20u) << "raw control char in luaQuote";
        }
        const std::string chunk = "local s = " + quoted + "\nreturn s\n";
        const LuaCheckResult check = checkLuaSyntax(chunk);
        if (!check.available) GTEST_SKIP() << "luac not available";
        EXPECT_TRUE(check.ok) << "chunk: " << chunk << "\n" << check.output;
    }
    EXPECT_NE(luaQuote("a\"b").find("\\\""), std::string::npos);
    EXPECT_NE(luaQuote("a\\b").find("\\\\"), std::string::npos);
    EXPECT_NE(luaQuote("a\nb").find("\\n"), std::string::npos);

    // luaNumber produces finite Lua tokens.
    for (float value : {0.0f, -0.0f, 1.0f, -2.5f, 0.1f, 1.0e-6f, 1.0e6f, 3.1415927f}) {
        const std::string text = luaNumber(value);
        EXPECT_FALSE(text.empty());
        char* end = nullptr;
        const float parsed = std::strtof(text.c_str(), &end);
        ASSERT_NE(end, text.c_str());
        EXPECT_EQ(*end, '\0') << text;
        EXPECT_NEAR(parsed, value, 1e-5f * std::max(1.0f, std::fabs(value))) << text;
    }
    // Non-finite numbers never produce invalid tokens.
    for (float value : {std::numeric_limits<float>::quiet_NaN(),
                        std::numeric_limits<float>::infinity(),
                        -std::numeric_limits<float>::infinity()}) {
        const std::string text = luaNumber(value);
        EXPECT_FALSE(text.empty());
        EXPECT_EQ(text.find("nan"), std::string::npos);
        EXPECT_EQ(text.find("inf"), std::string::npos);
    }

    // Unit name / side with quotes and newlines still produce valid Lua.
    Model model = Model::makeDefault("quoted");
    model.name = "Name \"Quoted\"\nSecond";
    model.exportSettings.unitName = "1st_unit"; // starts with digit -> bracket key
    model.exportSettings.side = "AR\"M\nX\\Y";
    model.exportSettings.objectName = "model.s3o";
    model.texture1 = "tex.png";
    model.unitCollision.type = CollisionType::Disabled;
    model.selectionCollision.type = CollisionType::Disabled;
    std::vector<Diagnostic> diags;
    const std::string code = generateUnitDefLua(model, &diags);
    expectLuaValid(code);
    EXPECT_TRUE(containsWordValue(code, "side", "AR\"M\nX\\Y"));
    const auto human = findLuaStringAssign(code, "humanName");
    ASSERT_TRUE(human.has_value());
    EXPECT_NE(human->find("Name \"Quoted\""), std::string::npos);
    EXPECT_TRUE(containsWordValue(code, "objectname", "model.s3o"));
    // Non-identifier unit name is returned as a bracketed key.
    const std::string noComments = stripComments(code);
    EXPECT_NE(noComments.find("[\"1st_unit\"]"), std::string::npos) << code;
}

// ---------------------------------------------------------------------------
// S3O file export
// ---------------------------------------------------------------------------

TEST(PackageExporterTest, ExportS3OToFileWritesValidModel) {
    TempDir tmp("s3o_export_");
    Model model = makeDefaultModelWithCube("crate");
    model.texture1 = "unittextures/crate.png";
    model.textures.push_back(makePngAsset("unittextures/crate.png", 200, 40, 50));
    model.root().transform.position = Vec3(1, 2, 3);

    const std::string path = tmp.file("nested/dir/crate.s3o");
    const std::string texturePath = tmp.file("nested/dir/unittextures/crate.tga");
    auto res = exportS3OToFile(model, path);
    ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
    EXPECT_TRUE(fileExists(path));
    EXPECT_TRUE(fileExists(texturePath));
    ASSERT_EQ(res->filesWritten.size(), 2u);
    EXPECT_TRUE(containsFile(res->filesWritten, path));
    EXPECT_TRUE(containsFile(res->filesWritten, texturePath));

    auto parsed = s3o::readFile(path);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
    EXPECT_EQ(parsed->texture1, "crate.tga");
    EXPECT_EQ(parsed->root.name, "root");
    ASSERT_EQ(parsed->root.vertices.size(), 24u);
    EXPECT_EQ(parsed->root.indices.size(), 36u);
    EXPECT_VEC3_NEAR(parsed->root.offset, Vec3(1, 2, 3), 1e-4f);

    // Overwrites existing file.
    ASSERT_TRUE(writeText(path, "old contents"));
    auto res2 = exportS3OToFile(model, path);
    ASSERT_TRUE(res2.ok()) << joinDiagnostics(res2.diagnostics);
    EXPECT_TRUE(s3o::readFile(path).ok());

    // Errors: empty path, invalid model (no output file created).
    auto emptyPath = exportS3OToFile(model, "");
    EXPECT_FALSE(emptyPath.ok());
    EXPECT_TRUE(hasError(emptyPath.diagnostics));
    Model invalid;
    const std::string invalidPath = tmp.file("invalid.s3o");
    auto bad = exportS3OToFile(invalid, invalidPath);
    EXPECT_FALSE(bad.ok());
    EXPECT_TRUE(hasError(bad.diagnostics));
    EXPECT_FALSE(fileExists(invalidPath));
}

// ---------------------------------------------------------------------------
// Full package export
// ---------------------------------------------------------------------------

Model makePackageModel() {
    Model model = Model::makeDefault("package_unit");
    model.name = "package_unit";
    model.texture1 = "unittextures/body.png";
    model.texture2 = "unittextures/glow.png";
    model.materials[0].colorTexture = model.texture1;
    model.materials[0].otherTexture = model.texture2;
    model.textures.push_back(makePngAsset("unittextures/body.png", 200, 40, 50));
    model.textures.push_back(makePngAsset("unittextures/glow.png", 30, 220, 60));

    model.root().name = "root";
    model.root().mesh = makeCubeMesh(1.0f);
    Transform childT;
    childT.position = Vec3(0, 1, 0);
    PieceId child = addTestPiece(model, kRootPieceId, "gun", makeTriangleMesh(), childT, 0);
    model.findPiece(child)->collision.type = CollisionType::Box;
    model.findPiece(child)->collision.scales = Vec3(1, 2, 3);
    model.findPiece(child)->collision.offsets = Vec3(0, 0.5f, 0);
    model.usePieceCollisionVolumes = true;
    model.usePieceSelectionVolumes = false;

    model.unitCollision.type = CollisionType::Box;
    model.unitCollision.scales = Vec3(3, 4, 5);
    model.unitCollision.offsets = Vec3(0, 1, 0);
    model.selectionCollision.type = CollisionType::Sphere;
    model.selectionCollision.scales = Vec3(2, 2, 2);
    model.selectionCollision.offsets = Vec3(0, 0, 0);

    Animation spin;
    spin.name = "spin";
    spin.duration = 2.0;
    spin.loop = true;
    setKeyframe(spin, child, AnimationChannel::Rotation, 0.0, Vec3(0, 0, 0));
    setKeyframe(spin, child, AnimationChannel::Rotation, 2.0, Vec3(0, 180, 0));
    model.animations.push_back(spin);

    ExportSettings& es = model.exportSettings;
    es.outputDirectory.clear();
    es.unitName = "pkg_unit";
    es.side = "ARM";
    es.objectName = "pkg_model.s3o";
    es.scriptName.clear();
    es.modelRelativePath.clear();
    es.textureDir = "unittextures";
    es.unitDefRelativePath.clear();
    es.scriptRelativePath.clear();
    es.collisionLuaRelativePath.clear();
    es.exportCollisionLua = true;
    es.exportAnimationLua = true;
    es.exportTextures = true;
    es.useExistingScripts = false;
    return model;
}

TEST(PackageExporterTest, ExportFullPackageWritesExpectedFilesAndValidContent) {
    TempDir tmp("package_");
    const std::string outDir = tmp.mkdir("out");
    Model model = makePackageModel();

    PackageExportOptions options;
    options.outputDirectory = outDir;
    options.overwriteExistingScripts = false;
    options.exportScripts = true;
    options.exportTextures = true;
    auto res = exportFullPackage(model, options);
    ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
    EXPECT_FALSE(hasError(res->diagnostics));

    const std::vector<std::string> expectedFiles = {
        "objects3d/pkg_model.s3o",
        "unittextures/body.tga",
        "unittextures/glow.tga",
        "units/pkg_unit.lua",
        "scripts/pkg_unit.lua",
        "scripts/generated/pkg_unit_collision.lua",
    };
    EXPECT_EQ(res->filesWritten.size(), expectedFiles.size());
    for (const std::string& rel : expectedFiles) {
        EXPECT_TRUE(containsFile(res->filesWritten, rel)) << rel;
        EXPECT_TRUE(fileExists(tmp.file("out/" + rel))) << rel;
    }
    EXPECT_TRUE(hasDiagContainingAny(res->diagnostics, Severity::Info, {"Exported", "package"}))
        << joinDiagnostics(res->diagnostics);

    // S3O model readable and references the exported texture files.
    auto s3oFile = s3o::readFile(tmp.file("out/objects3d/pkg_model.s3o"));
    ASSERT_TRUE(s3oFile.ok()) << joinDiagnostics(s3oFile.diagnostics);
    EXPECT_EQ(s3oFile->texture1, "body.tga");
    EXPECT_EQ(s3oFile->texture2, "glow.tga");
    EXPECT_EQ(s3oFile->root.name, "root");
    EXPECT_EQ(s3oFile->root.vertices.size(), 24u);
    ASSERT_EQ(s3oFile->root.children.size(), 1u);
    EXPECT_EQ(s3oFile->root.children[0].name, "gun");
    EXPECT_EQ(s3oFile->root.children[0].vertices.size(), 3u);

    // Texture files are real TGA conversions with pixel data equal to the embedded PNGs.
    EXPECT_FALSE(fileExists(tmp.file("out/unittextures/body.png")));
    EXPECT_FALSE(fileExists(tmp.file("out/unittextures/glow.png")));
    for (size_t i = 0; i < 2; ++i) {
        const std::string rel = i == 0 ? "out/unittextures/body.tga" : "out/unittextures/glow.tga";
        const std::vector<uint8_t> outBytes = readBytes(tmp.file(rel));
        ASSERT_FALSE(outBytes.empty()) << rel;
        EXPECT_NE(outBytes, model.textures[i].data);
        auto original = decodeTexture(model.textures[i].data, model.textures[i].name);
        auto converted = decodeTexture(outBytes, rel);
        ASSERT_TRUE(original.ok()) << joinDiagnostics(original.diagnostics);
        ASSERT_TRUE(converted.ok()) << joinDiagnostics(converted.diagnostics);
        EXPECT_EQ(converted->width, original->width);
        EXPECT_EQ(converted->height, original->height);
        EXPECT_EQ(converted->rgba, original->rgba);
    }

    // Generated Lua files all pass luac -p.
    const std::string unitDefText = readText(tmp.file("out/units/pkg_unit.lua"));
    const std::string scriptText = readText(tmp.file("out/scripts/pkg_unit.lua"));
    const std::string collisionText =
        readText(tmp.file("out/scripts/generated/pkg_unit_collision.lua"));
    expectLuaValid(unitDefText);
    expectLuaValid(scriptText);
    expectLuaValid(collisionText);

    EXPECT_TRUE(containsWordValue(unitDefText, "name", "pkg_unit"));
    EXPECT_TRUE(containsWordValue(unitDefText, "side", "ARM"));
    EXPECT_TRUE(containsWordValue(unitDefText, "objectname", "pkg_model.s3o"));
    EXPECT_TRUE(containsWordValue(unitDefText, "script", "pkg_unit.lua"));
    EXPECT_TRUE(containsWordValue(unitDefText, "collisionVolumeType", "Box"));
    EXPECT_TRUE(containsWordValue(unitDefText, "selectionVolumeType", "Sphere"));
    const auto unitScales = findLuaVec3Assign(unitDefText, "collisionVolumeScales");
    ASSERT_TRUE(unitScales.has_value());
    EXPECT_VEC3_NEAR(*unitScales, Vec3(3, 4, 5), 1e-4f);
    const auto unitOffsets = findLuaVec3Assign(unitDefText, "collisionVolumeOffsets");
    ASSERT_TRUE(unitOffsets.has_value());
    EXPECT_VEC3_NEAR(*unitOffsets, Vec3(0, 1, 0), 1e-4f);
    EXPECT_EQ(findLuaBoolAssign(unitDefText, "usePieceCollisionVolumes"), std::optional<bool>(true));
    EXPECT_TRUE(containsWordValue(collisionText, "collisionVolumeType", "Box"));
    EXPECT_TRUE(containsWordValue(collisionText, "selectionVolumeType", "Sphere"));

    // Unit script includes animation and per-piece collision setup.
    EXPECT_NE(stripComments(scriptText).find("Run_spin"), std::string::npos);
    EXPECT_NE(stripComments(scriptText).find("SetUnitPieceCollisionVolumeData"), std::string::npos);

    // Semantic Lua check of the UnitDef map.
    const auto luaLines = runUnitDefWithLua(tmp.file("out/units/pkg_unit.lua"), tmp);
    if (luaLines.has_value()) {
        ASSERT_GE(luaLines->size(), 5u);
        EXPECT_EQ((*luaLines)[0], "pkg_unit");
        EXPECT_EQ((*luaLines)[1], "pkg_unit");
        EXPECT_EQ((*luaLines)[2], "pkg_model.s3o");
        EXPECT_EQ((*luaLines)[3], "pkg_unit.lua");
        EXPECT_EQ((*luaLines)[4], "ARM");
    }

    // Model itself was not mutated by export.
    EXPECT_EQ(model.name, "package_unit");
    EXPECT_EQ(computeStats(model).triangles, 13u);
    EXPECT_FALSE(hasValidationErrors(validateModel(model)));
}

TEST(PackageExporterTest, ExistingScriptsProtectedAndOverwriteRules) {
    TempDir tmp("package_scripts_");
    Model model = makePackageModel();

    // Existing user script must not be overwritten when overwriteExistingScripts=false.
    const std::string outDir = tmp.mkdir("protected");
    const std::string scriptRel = "scripts/pkg_unit.lua";
    const std::string scriptAbs = tmp.file("protected/" + scriptRel);
    ASSERT_TRUE(writeText(scriptAbs, "-- USER SCRIPT CONTENT\nreturn nil\n"));

    PackageExportOptions options;
    options.outputDirectory = outDir;
    options.overwriteExistingScripts = false;
    options.exportScripts = true;
    options.exportTextures = true;
    auto refused = exportFullPackage(model, options);
    EXPECT_FALSE(refused.ok());
    EXPECT_TRUE(hasError(refused.diagnostics));
    EXPECT_TRUE(hasDiagContainingAny(refused.diagnostics, Severity::Error,
                                     {"Refusing to overwrite", "existing Lua", "pkg_unit.lua"}))
        << joinDiagnostics(refused.diagnostics);
    // User script unchanged and no partial outputs written (preflight).
    EXPECT_EQ(readText(scriptAbs), "-- USER SCRIPT CONTENT\nreturn nil\n");
    EXPECT_FALSE(fileExists(tmp.file("protected/objects3d/pkg_model.s3o")));
    EXPECT_FALSE(fileExists(tmp.file("protected/unittextures/body.tga")));
    EXPECT_FALSE(fileExists(tmp.file("protected/unittextures/body.png")));
    EXPECT_FALSE(fileExists(tmp.file("protected/units/pkg_unit.lua")));
    EXPECT_FALSE(fileExists(tmp.file("protected/scripts/generated/pkg_unit_collision.lua")));

    // Same protection for user collision fragment script.
    const std::string outDir2 = tmp.mkdir("protected2");
    const std::string collisionAbs = tmp.file("protected2/scripts/generated/pkg_unit_collision.lua");
    ASSERT_TRUE(writeText(collisionAbs, "-- USER COLLISION\n"));
    options.outputDirectory = outDir2;
    auto refused2 = exportFullPackage(model, options);
    EXPECT_FALSE(refused2.ok());
    EXPECT_TRUE(hasError(refused2.diagnostics));
    EXPECT_EQ(readText(collisionAbs), "-- USER COLLISION\n");
    EXPECT_FALSE(fileExists(tmp.file("protected2/objects3d/pkg_model.s3o")));

    // With overwriteExistingScripts=true the scripts are replaced.
    options.outputDirectory = outDir;
    options.overwriteExistingScripts = true;
    auto overwritten = exportFullPackage(model, options);
    ASSERT_TRUE(overwritten.ok()) << joinDiagnostics(overwritten.diagnostics);
    const std::string newScript = readText(scriptAbs);
    EXPECT_NE(newScript, "-- USER SCRIPT CONTENT\nreturn nil\n");
    EXPECT_NE(newScript.find("Run_spin"), std::string::npos);
    expectLuaValid(newScript);

    // exportSettings.useExistingScripts=true refuses even with overwrite option.
    const std::string outDir3 = tmp.mkdir("use_existing");
    const std::string scriptAbs3 = tmp.file("use_existing/" + scriptRel);
    ASSERT_TRUE(writeText(scriptAbs3, "-- KEEP ME\n"));
    Model guarded = model;
    guarded.exportSettings.useExistingScripts = true;
    PackageExportOptions guardedOptions;
    guardedOptions.outputDirectory = outDir3;
    guardedOptions.overwriteExistingScripts = true;
    auto guardedRes = exportFullPackage(guarded, guardedOptions);
    EXPECT_FALSE(guardedRes.ok());
    EXPECT_TRUE(hasError(guardedRes.diagnostics));
    EXPECT_TRUE(hasDiagContainingAny(guardedRes.diagnostics, Severity::Error,
                                     {"useExistingScripts", "Refusing to overwrite"}))
        << joinDiagnostics(guardedRes.diagnostics);
    EXPECT_EQ(readText(scriptAbs3), "-- KEEP ME\n");
    EXPECT_FALSE(fileExists(tmp.file("use_existing/objects3d/pkg_model.s3o")));

    // overwriteModelAndTextures=false refuses to replace existing model/texture.
    const std::string outDir4 = tmp.mkdir("no_model_overwrite");
    const std::string modelAbs = tmp.file("no_model_overwrite/objects3d/pkg_model.s3o");
    ASSERT_TRUE(writeText(modelAbs, "USER MODEL FILE"));
    PackageExportOptions noModelOverwrite;
    noModelOverwrite.outputDirectory = outDir4;
    noModelOverwrite.overwriteModelAndTextures = false;
    noModelOverwrite.overwriteExistingScripts = false;
    auto modelRefused = exportFullPackage(model, noModelOverwrite);
    EXPECT_FALSE(modelRefused.ok());
    EXPECT_TRUE(hasError(modelRefused.diagnostics));
    EXPECT_EQ(readText(modelAbs), "USER MODEL FILE");
    EXPECT_FALSE(fileExists(tmp.file("no_model_overwrite/units/pkg_unit.lua")));

    // Convenience overload behaves the same as explicit options.
    const std::string outDir5 = tmp.mkdir("overload_ok");
    auto overloadRes = exportFullPackage(model, outDir5, false);
    ASSERT_TRUE(overloadRes.ok()) << joinDiagnostics(overloadRes.diagnostics);
    EXPECT_TRUE(fileExists(tmp.file("overload_ok/objects3d/pkg_model.s3o")));
    EXPECT_TRUE(fileExists(tmp.file("overload_ok/units/pkg_unit.lua")));
}

TEST(PackageExporterTest, RejectsPathTraversalSettings) {
    TempDir tmp("package_traversal_");
    Model base = makePackageModel();

    struct Case {
        const char* name;
        std::function<void(ExportSettings&)> mutate;
    };
    const std::vector<Case> cases = {
        {"modelRelativePath ..", [](ExportSettings& s) { s.modelRelativePath = "../escape.s3o"; }},
        {"unitDefRelativePath ..",
         [](ExportSettings& s) { s.unitDefRelativePath = "units/../../escape.lua"; }},
        {"scriptRelativePath absolute",
         [](ExportSettings& s) { s.scriptRelativePath = "/tmp/evil.lua"; }},
        {"collisionLuaRelativePath drive",
         [](ExportSettings& s) { s.collisionLuaRelativePath = "C:/evil/collision.lua"; }},
        {"textureDir ..", [](ExportSettings& s) { s.textureDir = "../eviltex"; }},
        {"modelRelativePath backslash ..",
         [](ExportSettings& s) { s.modelRelativePath = "objects3d\\..\\..\\escape.s3o"; }},
    };

    int index = 0;
    for (const Case& c : cases) {
        SCOPED_TRACE(c.name);
        Model model = base;
        c.mutate(model.exportSettings);
        const std::string outDir = tmp.file("case_" + std::to_string(index++));
        PackageExportOptions options;
        options.outputDirectory = outDir;
        auto res = exportFullPackage(model, options);
        EXPECT_FALSE(res.ok()) << c.name;
        EXPECT_TRUE(hasError(res.diagnostics)) << joinDiagnostics(res.diagnostics);
        // No files or directories should be written for rejected settings.
        EXPECT_FALSE(fileExists(outDir)) << "partial output created for rejected settings";
        EXPECT_FALSE(fileExists(tmp.file("escape.s3o")));
        EXPECT_FALSE(fileExists(tmp.file("escape.lua")));
    }
}

TEST(PackageExporterTest, ExportScriptsAndTexturesFlags) {
    TempDir tmp("package_flags_");
    Model model = makePackageModel();

    // exportScripts=false: only model + textures written.
    {
        const std::string outDir = tmp.mkdir("no_scripts");
        PackageExportOptions options;
        options.outputDirectory = outDir;
        options.exportScripts = false;
        options.exportTextures = true;
        auto res = exportFullPackage(model, options);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_TRUE(containsFile(res->filesWritten, "objects3d/pkg_model.s3o"));
        EXPECT_TRUE(containsFile(res->filesWritten, "unittextures/body.tga"));
        EXPECT_TRUE(containsFile(res->filesWritten, "unittextures/glow.tga"));
        for (const std::string& f : res->filesWritten) {
            EXPECT_NE(f.size() >= 4 ? f.substr(f.size() - 4) : std::string(), std::string(".lua"))
                << "unexpected script file: " << f;
        }
        EXPECT_FALSE(fileExists(outDir + "/units/pkg_unit.lua"));
        EXPECT_FALSE(fileExists(outDir + "/scripts/pkg_unit.lua"));
        EXPECT_FALSE(fileExists(outDir + "/scripts/generated/pkg_unit_collision.lua"));
        EXPECT_TRUE(s3o::readFile(outDir + "/objects3d/pkg_model.s3o").ok());
    }

    // exportTextures=false: no texture files written; model + scripts still written.
    {
        const std::string outDir = tmp.mkdir("no_textures");
        PackageExportOptions options;
        options.outputDirectory = outDir;
        options.exportScripts = true;
        options.exportTextures = false;
        auto res = exportFullPackage(model, options);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_TRUE(containsFile(res->filesWritten, "objects3d/pkg_model.s3o"));
        EXPECT_TRUE(containsFile(res->filesWritten, "units/pkg_unit.lua"));
        EXPECT_TRUE(containsFile(res->filesWritten, "scripts/pkg_unit.lua"));
        EXPECT_FALSE(containsFile(res->filesWritten, "unittextures/body.png"));
        EXPECT_FALSE(containsFile(res->filesWritten, "unittextures/glow.png"));
        EXPECT_FALSE(containsFile(res->filesWritten, "unittextures/body.tga"));
        EXPECT_FALSE(containsFile(res->filesWritten, "unittextures/glow.tga"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/body.png"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/glow.png"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/body.tga"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/glow.tga"));
        EXPECT_TRUE(hasDiagContainingAny(res->diagnostics, Severity::Info,
                                         {"Texture export is disabled", "texture"}))
            << joinDiagnostics(res->diagnostics);
        auto parsed = s3o::readFile(outDir + "/objects3d/pkg_model.s3o");
        ASSERT_TRUE(parsed.ok());
        EXPECT_EQ(parsed->texture1, "unittextures/body.png");
    }

    // settings.exportTextures=false also suppresses textures even if option true.
    {
        Model m = model;
        m.exportSettings.exportTextures = false;
        const std::string outDir = tmp.mkdir("settings_no_textures");
        PackageExportOptions options;
        options.outputDirectory = outDir;
        options.exportTextures = true;
        auto res = exportFullPackage(m, options);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(containsFile(res->filesWritten, "unittextures/body.png"));
        EXPECT_FALSE(containsFile(res->filesWritten, "unittextures/body.tga"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/body.png"));
        EXPECT_FALSE(fileExists(outDir + "/unittextures/body.tga"));
    }

    // exportAnimationLua=false: unit script still holds collision setup, no animations.
    {
        Model m = model;
        m.exportSettings.exportAnimationLua = false;
        const std::string outDir = tmp.mkdir("no_anim_script");
        PackageExportOptions options;
        options.outputDirectory = outDir;
        auto res = exportFullPackage(m, options);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_TRUE(containsFile(res->filesWritten, "scripts/pkg_unit.lua"));
        const std::string script = readText(outDir + "/scripts/pkg_unit.lua");
        expectLuaValid(script);
        EXPECT_EQ(stripComments(script).find("Run_spin"), std::string::npos);
        EXPECT_NE(stripComments(script).find("SetUnitPieceCollisionVolumeData"), std::string::npos);
    }

    // usePieceCollisionVolumes=false removes per-piece setup calls from unit script.
    {
        Model m = model;
        m.usePieceCollisionVolumes = false;
        const std::string outDir = tmp.mkdir("no_piece_collision");
        PackageExportOptions options;
        options.outputDirectory = outDir;
        auto res = exportFullPackage(m, options);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        const std::string script = readText(outDir + "/scripts/pkg_unit.lua");
        expectLuaValid(script);
        EXPECT_EQ(stripComments(script).find("SetUnitPieceCollisionVolumeData"), std::string::npos);
        const std::string unitDef = readText(outDir + "/units/pkg_unit.lua");
        EXPECT_EQ(findLuaBoolAssign(unitDef, "usePieceCollisionVolumes"), std::optional<bool>(false));
    }
}

TEST(PackageExporterTest, MissingTexturesReportDiagnosticsAndFailure) {
    TempDir tmp("package_missing_tex_");
    Model model = makePackageModel();
    model.textures.clear();
    model.texture1 = "unittextures/missing.png";
    model.texture2.clear();
    model.materials[0].colorTexture = model.texture1;
    model.materials[0].otherTexture.clear();

    // Texture export enabled with missing asset -> clear failure, no partial files.
    {
        const std::string outDir = tmp.file("missing_fail");
        PackageExportOptions options;
        options.outputDirectory = outDir;
        options.exportTextures = true;
        auto res = exportFullPackage(model, options);
        EXPECT_FALSE(res.ok());
        EXPECT_TRUE(hasError(res.diagnostics));
        EXPECT_TRUE(hasDiagContainingAny(res.diagnostics, Severity::Error,
                                         {"texture1", "No texture data", "missing.png", "texture"}))
            << joinDiagnostics(res.diagnostics);
        EXPECT_FALSE(fileExists(outDir));
    }

    // Texture export disabled -> success with warning diagnostics, model still exported.
    {
        const std::string outDir = tmp.mkdir("missing_warn");
        PackageExportOptions options;
        options.outputDirectory = outDir;
        options.exportTextures = false;
        auto res = exportFullPackage(model, options);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_TRUE(hasWarning(res->diagnostics)) << joinDiagnostics(res->diagnostics);
        EXPECT_TRUE(hasDiagContainingAny(res->diagnostics, Severity::Warning,
                                         {"texture1", "missing.png", "unavailable", "no matching"}))
            << joinDiagnostics(res->diagnostics);
        EXPECT_FALSE(fileExists(outDir + "/unittextures/missing.png"));
        auto parsed = s3o::readFile(outDir + "/objects3d/pkg_model.s3o");
        ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
        EXPECT_EQ(parsed->texture1, "unittextures/missing.png");
        EXPECT_TRUE(fileExists(outDir + "/units/pkg_unit.lua"));
    }

    // Model with no texture references at all -> success with warning, no texture files.
    {
        Model noTex = makePackageModel();
        noTex.textures.clear();
        noTex.texture1.clear();
        noTex.texture2.clear();
        noTex.materials[0].colorTexture.clear();
        noTex.materials[0].otherTexture.clear();
        const std::string outDir = tmp.mkdir("no_tex_refs");
        PackageExportOptions options;
        options.outputDirectory = outDir;
        auto res = exportFullPackage(noTex, options);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
        EXPECT_TRUE(hasWarning(res->diagnostics)) << joinDiagnostics(res->diagnostics);
        EXPECT_FALSE(containsFile(res->filesWritten, "unittextures/body.png"));
        EXPECT_TRUE(fileExists(outDir + "/objects3d/pkg_model.s3o"));
    }
}

} // namespace
} // namespace rme
