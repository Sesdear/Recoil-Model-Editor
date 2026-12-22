#include <gtest/gtest.h>

#include "TestUtils.h"

#include "animation/Animation.h"
#include "core/Geometry.h"
#include "core/Transform.h"
#include "core/Validation.h"
#include "exporters/LuaAnimation.h"
#include "formats/s3o/S3OFormat.h"
#include "project/ProjectIO.h"
#include "project/ZipArchive.h"
#include "scene/TransformOps.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

const Piece* findPieceByName(const Model& model, const std::string& name) {
    for (const Piece& piece : model.pieces) {
        if (piece.name == name) return &piece;
    }
    return nullptr;
}

Piece* findPieceByName(Model& model, const std::string& name) {
    for (Piece& piece : model.pieces) {
        if (piece.name == name) return &piece;
    }
    return nullptr;
}

PieceId findIdByName(const Model& model, const std::string& name) {
    const Piece* piece = findPieceByName(model, name);
    return piece ? piece->id : kInvalidPiece;
}

std::string parentName(const Model& model, const Piece& piece) {
    if (piece.parent == kInvalidPiece) return {};
    const Piece* parent = model.findPiece(piece.parent);
    return parent ? parent->name : std::string();
}

std::vector<std::string> childNames(const Model& model, const Piece& piece) {
    std::vector<std::string> names;
    names.reserve(piece.children.size());
    for (PieceId childId : piece.children) {
        const Piece* child = model.findPiece(childId);
        names.push_back(child ? child->name : std::string());
    }
    return names;
}

std::vector<Vec3> worldVertices(const Model& model, PieceId id) {
    std::vector<Vec3> result;
    const Piece* piece = model.findPiece(id);
    if (!piece) return result;
    const Mat4 world = worldMatrix(model, id);
    result.reserve(piece->mesh.vertices.size());
    for (const Vertex& vertex : piece->mesh.vertices) {
        result.push_back(Vec3(world * Vec4(vertex.position, 1.0f)));
    }
    return result;
}

struct PivotRig {
    Model model;
    PieceId root = kInvalidPiece;
    PieceId turret = kInvalidPiece;
    PieceId barrel = kInvalidPiece;
    PieceId optic = kInvalidPiece;
    PieceId wheelLeft = kInvalidPiece;
    PieceId wheelRight = kInvalidPiece;
};

PivotRig makePivotRig(bool withParentRotationScale) {
    PivotRig rig;
    rig.model = Model::makeDefault("pivot_rig");
    Model& model = rig.model;
    rig.root = kRootPieceId;
    Piece* root = model.findPiece(rig.root);
    root->name = "hull";
    root->mesh = makeCubeMesh(0.8f);
    root->material = 0;

    Transform rootTransform;
    rootTransform.position = Vec3(0.25f, 0.1f, -0.4f);
    if (withParentRotationScale) {
        rootTransform.rotation = fromEulerDegrees(Vec3(0.0f, 35.0f, 0.0f));
        rootTransform.scale = Vec3(1.5f, 1.0f, 0.8f);
    }
    root->transform = rootTransform;

    Transform turretTransform;
    turretTransform.position = Vec3(0.0f, 0.5f, 0.0f);
    if (withParentRotationScale) {
        turretTransform.rotation = fromEulerDegrees(Vec3(15.0f, 0.0f, 10.0f));
        turretTransform.scale = Vec3(1.2f, 1.4f, 1.0f);
    }
    rig.turret = addTestPiece(model, rig.root, "turret", makeCubeMesh(0.6f), turretTransform, 0);

    Transform barrelTransform;
    barrelTransform.position = Vec3(0.15f, 0.2f, 0.45f);
    if (withParentRotationScale) {
        barrelTransform.rotation = fromEulerDegrees(Vec3(0.0f, 20.0f, 0.0f));
        barrelTransform.scale = Vec3(1.0f, 1.3f, 1.1f);
    }
    rig.barrel = addTestPiece(model, rig.turret, "barrel",
                              makeCubeMesh(0.25f, Vec3(0.0f, 0.0f, 0.4f)),
                              barrelTransform, 0);

    Transform opticTransform;
    opticTransform.position = Vec3(0.0f, 0.16f, 0.75f);
    if (withParentRotationScale) {
        opticTransform.rotation = fromEulerDegrees(Vec3(0.0f, 0.0f, 25.0f));
        opticTransform.scale = Vec3(0.8f, 1.1f, 1.0f);
    }
    rig.optic = addTestPiece(model, rig.barrel, "optic", makeCubeMesh(0.12f), opticTransform, 0);

    Transform leftTransform;
    leftTransform.position = Vec3(0.55f, -0.15f, 0.3f);
    rig.wheelLeft = addTestPiece(model, rig.root, "wheel_left", makeCubeMesh(0.35f), leftTransform, 0);

    Transform rightTransform;
    rightTransform.position = Vec3(-0.55f, -0.15f, 0.3f);
    rig.wheelRight = addTestPiece(model, rig.root, "wheel_right", makeCubeMesh(0.35f), rightTransform, 0);
    return rig;
}

void editRigPivots(PivotRig& rig) {
    const std::pair<PieceId, Vec3> edits[] = {
        {rig.turret, Vec3(0.22f, 0.16f, -0.12f)},
        {rig.barrel, Vec3(-0.13f, 0.09f, 0.17f)},
        {rig.optic, Vec3(0.06f, -0.05f, 0.08f)},
        {rig.wheelLeft, Vec3(0.09f, 0.07f, -0.1f)},
        {rig.wheelRight, Vec3(-0.08f, 0.06f, 0.05f)},
    };
    for (const auto& edit : edits) {
        const Vec3 target = worldPivot(rig.model, edit.first) + edit.second;
        ASSERT_TRUE(setWorldPivotKeepGeometry(rig.model, edit.first, target))
            << "failed to edit pivot for piece " << edit.first;
    }
}

void expectModelsEqual(const Model& expected, const Model& actual) {
    EXPECT_EQ(actual.name, expected.name);
    EXPECT_EQ(actual.sourceFormat, expected.sourceFormat);
    EXPECT_EQ(actual.nextPieceId, expected.nextPieceId);
    ASSERT_EQ(actual.pieces.size(), expected.pieces.size());
    for (size_t i = 0; i < expected.pieces.size(); ++i) {
        const Piece& e = expected.pieces[i];
        const Piece& a = actual.pieces[i];
        SCOPED_TRACE(e.name);
        EXPECT_EQ(a.id, e.id);
        EXPECT_EQ(a.name, e.name);
        EXPECT_EQ(a.parent, e.parent);
        EXPECT_EQ(a.children, e.children);
        EXPECT_EQ(a.material, e.material);
        EXPECT_EQ(a.visible, e.visible);
        EXPECT_EQ(a.locked, e.locked);
        EXPECT_EQ(a.marker, e.marker);
        EXPECT_EQ(static_cast<int>(a.collision.type), static_cast<int>(e.collision.type));
        EXPECT_EQ(static_cast<int>(a.collision.axis), static_cast<int>(e.collision.axis));
        EXPECT_VEC3_NEAR(a.collision.scales, e.collision.scales, 1e-5f);
        EXPECT_VEC3_NEAR(a.collision.offsets, e.collision.offsets, 1e-5f);
        EXPECT_VEC3_NEAR(a.transform.position, e.transform.position, 1e-5f);
        EXPECT_TRUE(nearQuat(a.transform.rotation, e.transform.rotation, 1e-5f));
        EXPECT_VEC3_NEAR(a.transform.scale, e.transform.scale, 1e-5f);
        EXPECT_VEC3_NEAR(a.restOriginLocal, e.restOriginLocal, 1e-5f);
        ASSERT_EQ(a.mesh.vertices.size(), e.mesh.vertices.size());
        for (size_t v = 0; v < e.mesh.vertices.size(); ++v) {
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].position, e.mesh.vertices[v].position, 1e-5f);
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].normal, e.mesh.vertices[v].normal, 1e-5f);
            EXPECT_TRUE(nearVec2(a.mesh.vertices[v].uv, e.mesh.vertices[v].uv, 1e-5f));
        }
        EXPECT_EQ(a.mesh.indices, e.mesh.indices);
    }
}

// Simulates the Recoil S3O runtime hierarchy:
//   local(piece) = translate(offset + moveDelta) * R_engine(turn) * scale
//   world(piece) = world(parent) * local(piece)
// R_engine matches CQuaternion::FromEulerYPR(rot) used by S3DModelPiece.
struct RecoilPoseState {
    Vec3 moveDelta{0.0f};
    Vec3 turnRadians{0.0f}; // x=pitch, y=yaw, z=roll
    float scale = 1.0f;
};

Mat4 recoilTurnMatrix(const Vec3& turnRadians) {
    const Quat qx = glm::angleAxis(turnRadians.x, Vec3(1.0f, 0.0f, 0.0f));
    const Quat qy = glm::angleAxis(turnRadians.y, Vec3(0.0f, 1.0f, 0.0f));
    const Quat qz = glm::angleAxis(turnRadians.z, Vec3(0.0f, 0.0f, 1.0f));
    return glm::mat4_cast(glm::normalize(qy * qx * qz));
}

class RecoilPivotSimulator {
public:
    explicit RecoilPivotSimulator(const Model& model) : model_(model) {
        for (const Piece& piece : model_.pieces) {
            states_.emplace(piece.id, RecoilPoseState{});
        }
    }

    void applyLuaTurn(PieceId id, int axisOneBased, float radians) {
        ASSERT_GE(axisOneBased, 1);
        ASSERT_LE(axisOneBased, 3);
        states_.at(id).turnRadians[axisOneBased - 1] = radians;
    }

    Mat4 localMatrix(const Piece& piece) const {
        const RecoilPoseState& state = states_.at(piece.id);
        return glm::translate(Mat4(1.0f), piece.transform.position + state.moveDelta) *
               recoilTurnMatrix(state.turnRadians) *
               glm::scale(Mat4(1.0f), Vec3(state.scale));
    }

    Mat4 worldMatrix(PieceId id) const {
        const Piece* piece = model_.findPiece(id);
        if (!piece) return Mat4(1.0f);
        Mat4 parentWorld(1.0f);
        if (piece->parent != kInvalidPiece) parentWorld = worldMatrix(piece->parent);
        return parentWorld * localMatrix(*piece);
    }

    Vec3 worldPivot(PieceId id) const {
        return Vec3(worldMatrix(id)[3]);
    }

    std::vector<Vec3> worldVertices(PieceId id) const {
        std::vector<Vec3> result;
        const Piece* piece = model_.findPiece(id);
        if (!piece) return result;
        const Mat4 world = worldMatrix(id);
        result.reserve(piece->mesh.vertices.size());
        for (const Vertex& vertex : piece->mesh.vertices) {
            result.push_back(Vec3(world * Vec4(vertex.position, 1.0f)));
        }
        return result;
    }

private:
    const Model& model_;
    std::unordered_map<PieceId, RecoilPoseState> states_;
};

std::string stripLineComments(const std::string& code) {
    std::string out;
    out.reserve(code.size());
    size_t lineStart = 0;
    while (lineStart <= code.size()) {
        const size_t lineEnd = code.find('\n', lineStart);
        const size_t actualEnd = lineEnd == std::string::npos ? code.size() : lineEnd;
        const size_t comment = code.find("--", lineStart);
        const size_t contentEnd =
            (comment != std::string::npos && comment < actualEnd) ? comment : actualEnd;
        out.append(code, lineStart, contentEnd - lineStart);
        if (lineEnd == std::string::npos) break;
        out.push_back('\n');
        lineStart = lineEnd + 1;
    }
    return out;
}

std::vector<std::vector<std::string>> findFunctionCalls(const std::string& code,
                                                        const std::string& name) {
    std::vector<std::vector<std::string>> calls;
    const std::string needle = name + "(";
    size_t pos = 0;
    while ((pos = code.find(needle, pos)) != std::string::npos) {
        if (pos > 0) {
            const unsigned char prev = static_cast<unsigned char>(code[pos - 1]);
            if (std::isalnum(prev) || prev == '_') {
                pos += needle.size();
                continue;
            }
        }
        const size_t open = pos + needle.size() - 1;
        int depth = 0;
        size_t close = std::string::npos;
        for (size_t i = open; i < code.size(); ++i) {
            if (code[i] == '(') {
                ++depth;
            } else if (code[i] == ')') {
                --depth;
                if (depth == 0) {
                    close = i;
                    break;
                }
            }
        }
        if (close == std::string::npos) break;
        const std::string argsText = code.substr(open + 1, close - open - 1);
        std::vector<std::string> args;
        size_t start = 0;
        while (start <= argsText.size()) {
            const size_t comma = argsText.find(',', start);
            const size_t end = comma == std::string::npos ? argsText.size() : comma;
            std::string arg = argsText.substr(start, end - start);
            while (!arg.empty() && std::isspace(static_cast<unsigned char>(arg.front()))) {
                arg.erase(arg.begin());
            }
            while (!arg.empty() && std::isspace(static_cast<unsigned char>(arg.back()))) {
                arg.pop_back();
            }
            args.push_back(std::move(arg));
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        calls.push_back(std::move(args));
        pos = close + 1;
    }
    return calls;
}

bool removeJsonArrayField(std::string& text, const std::string& quotedKey) {
    bool removedAny = false;
    for (;;) {
        const size_t pos = text.find(quotedKey);
        if (pos == std::string::npos) break;
        const size_t colon = text.find(':', pos + quotedKey.size());
        if (colon == std::string::npos) break;
        const size_t open = text.find('[', colon + 1);
        if (open == std::string::npos) break;
        int depth = 0;
        size_t close = std::string::npos;
        for (size_t i = open; i < text.size(); ++i) {
            if (text[i] == '[') {
                ++depth;
            } else if (text[i] == ']') {
                --depth;
                if (depth == 0) {
                    close = i;
                    break;
                }
            }
        }
        if (close == std::string::npos) break;
        const size_t end = close + 1;
        size_t after = end;
        while (after < text.size() && std::isspace(static_cast<unsigned char>(text[after]))) ++after;
        if (after < text.size() && text[after] == ',') {
            text.erase(pos, after - pos + 1);
        } else {
            size_t before = pos;
            while (before > 0 && std::isspace(static_cast<unsigned char>(text[before - 1]))) --before;
            if (before > 0 && text[before - 1] == ',') {
                text.erase(before - 1, end - (before - 1));
            } else {
                text.erase(pos, end - pos);
            }
        }
        removedAny = true;
    }
    return removedAny;
}

std::vector<uint8_t> rewriteManifest(const std::vector<uint8_t>& projectBytes,
                                     const std::string& replacementFrom,
                                     const std::string& replacementTo) {
    auto entries = project::readZip(projectBytes);
    EXPECT_TRUE(entries.ok()) << joinDiagnostics(entries.diagnostics);
    if (!entries.ok()) return {};
    bool found = false;
    for (project::ZipEntry& entry : *entries) {
        if (entry.name != "manifest.json") continue;
        std::string text(entry.data.begin(), entry.data.end());
        const size_t pos = text.find(replacementFrom);
        if (pos != std::string::npos) {
            text.replace(pos, replacementFrom.size(), replacementTo);
            found = true;
        }
        entry.data.assign(text.begin(), text.end());
    }
    EXPECT_TRUE(found);
    auto built = project::buildZip(*entries);
    EXPECT_TRUE(built.ok()) << joinDiagnostics(built.diagnostics);
    return built.ok() ? *built : std::vector<uint8_t>{};
}

TEST(PivotRoundtripTest, S3OPreservesEditedPivotsHierarchyGeometryAndChildOffsets) {
    PivotRig rig = makePivotRig(false);
    editRigPivots(rig);
    const Model& original = rig.model;

    const std::vector<PieceId> order = preorderPieces(original);
    ASSERT_EQ(order.size(), 6u);
    std::vector<Vec3> originalPivots(order.size());
    std::vector<std::vector<Vec3>> originalWorld(order.size());
    for (size_t i = 0; i < order.size(); ++i) {
        originalPivots[i] = worldPivot(original, order[i]);
        originalWorld[i] = worldVertices(original, order[i]);
    }

    std::vector<Diagnostic> diagnostics;
    auto exported = s3o::exportModel(original, &diagnostics);
    ASSERT_TRUE(exported.ok()) << joinDiagnostics(diagnostics);
    auto imported = s3o::importModel(*exported, "pivot_rig");
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    const Model& im = imported->model;
    ASSERT_EQ(im.pieces.size(), original.pieces.size());

    for (size_t i = 0; i < order.size(); ++i) {
        const Piece* op = original.findPiece(order[i]);
        ASSERT_NE(op, nullptr);
        const Piece* ip = findPieceByName(im, op->name);
        ASSERT_NE(ip, nullptr) << op->name;
        SCOPED_TRACE(op->name);

        EXPECT_EQ(ip->parent == kInvalidPiece ? std::string() : parentName(im, *ip),
                  parentName(original, *op));
        EXPECT_EQ(childNames(im, *ip), childNames(original, *op));
        EXPECT_VEC3_NEAR(worldPivot(im, ip->id), originalPivots[i], 2e-4f);
        EXPECT_TRUE(isIdentityRotation(ip->transform.rotation, 1e-5f));
        EXPECT_VEC3_NEAR(ip->transform.scale, Vec3(1.0f), 1e-5f);

        const Vec3 expectedOffset =
            op->parent == kInvalidPiece
                ? originalPivots[i]
                : originalPivots[i] - worldPivot(original, op->parent);
        EXPECT_VEC3_NEAR(ip->transform.position, expectedOffset, 2e-4f);
        EXPECT_EQ(static_cast<int>(ip->collision.type),
                  static_cast<int>(CollisionType::Disabled));

        ASSERT_EQ(ip->mesh.vertices.size(), op->mesh.vertices.size());
        ASSERT_EQ(ip->mesh.indices, op->mesh.indices);
        for (size_t v = 0; v < op->mesh.vertices.size(); ++v) {
            EXPECT_VEC3_NEAR(ip->mesh.vertices[v].position, op->mesh.vertices[v].position, 2e-4f);
            EXPECT_VEC3_NEAR(ip->mesh.vertices[v].normal, op->mesh.vertices[v].normal, 2e-4f);
            EXPECT_TRUE(nearVec2(ip->mesh.vertices[v].uv, op->mesh.vertices[v].uv, 1e-5f));
        }

        const std::vector<Vec3> importedWorld = worldVertices(im, ip->id);
        ASSERT_EQ(importedWorld.size(), originalWorld[i].size());
        for (size_t v = 0; v < importedWorld.size(); ++v) {
            EXPECT_VEC3_NEAR(importedWorld[v], originalWorld[i][v], 2e-4f);
        }
    }
}

TEST(PivotRoundtripTest, S3OPreservesWorldPivotsWithParentRotationAndScale) {
    PivotRig rig = makePivotRig(true);
    editRigPivots(rig);
    const Model& original = rig.model;

    std::vector<PieceId> order = preorderPieces(original);
    std::vector<Vec3> pivots;
    std::vector<std::vector<Vec3>> world;
    for (PieceId id : order) {
        pivots.push_back(worldPivot(original, id));
        world.push_back(worldVertices(original, id));
    }

    auto exported = s3o::exportModel(original);
    ASSERT_TRUE(exported.ok());
    auto imported = s3o::importModel(*exported, "pivot_rig_rs");
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    const Model& im = imported->model;
    ASSERT_EQ(im.pieces.size(), original.pieces.size());

    for (size_t i = 0; i < order.size(); ++i) {
        const Piece* op = original.findPiece(order[i]);
        const Piece* ip = findPieceByName(im, op->name);
        ASSERT_NE(ip, nullptr);
        SCOPED_TRACE(op->name);
        EXPECT_EQ(parentName(im, *ip), parentName(original, *op));
        EXPECT_EQ(childNames(im, *ip), childNames(original, *op));
        EXPECT_VEC3_NEAR(worldPivot(im, ip->id), pivots[i], 2e-3f);

        const Vec3 expectedOffset =
            op->parent == kInvalidPiece
                ? pivots[i]
                : pivots[i] - worldPivot(original, op->parent);
        EXPECT_VEC3_NEAR(ip->transform.position, expectedOffset, 2e-3f);
        EXPECT_TRUE(isIdentityRotation(ip->transform.rotation, 1e-5f));
        EXPECT_VEC3_NEAR(ip->transform.scale, Vec3(1.0f), 1e-5f);
        EXPECT_VEC3_NEAR(ip->restOriginLocal, Vec3(0.0f), 1e-6f);

        const std::vector<Vec3> importedWorld = worldVertices(im, ip->id);
        ASSERT_EQ(importedWorld.size(), world[i].size());
        for (size_t v = 0; v < importedWorld.size(); ++v) {
            EXPECT_VEC3_NEAR(importedWorld[v], world[i][v], 2e-3f);
        }
    }
}

TEST(PivotRoundtripTest, RecoilPivotSimulationTracksTurretAndBarrelRotation) {
    PivotRig rig = makePivotRig(false);
    editRigPivots(rig);
    auto exported = s3o::exportModel(rig.model);
    ASSERT_TRUE(exported.ok());
    auto imported = s3o::importModel(*exported, "pivot_rig");
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    const Model& im = imported->model;

    const PieceId turret = findIdByName(im, "turret");
    const PieceId barrel = findIdByName(im, "barrel");
    const PieceId optic = findIdByName(im, "optic");
    const PieceId wheelLeft = findIdByName(im, "wheel_left");
    const PieceId wheelRight = findIdByName(im, "wheel_right");
    ASSERT_NE(turret, kInvalidPiece);
    ASSERT_NE(barrel, kInvalidPiece);
    ASSERT_NE(optic, kInvalidPiece);
    ASSERT_NE(wheelLeft, kInvalidPiece);
    ASSERT_NE(wheelRight, kInvalidPiece);

    // Verify the Lua generator exports turns for the imported preorder indices.
    Model animModel = im;
    Animation aim;
    aim.name = "aim";
    aim.duration = 2.0;
    aim.loop = false;
    setKeyframe(aim, turret, AnimationChannel::Rotation, 0.0, Vec3(0.0f));
    setKeyframe(aim, turret, AnimationChannel::Rotation, 1.0, Vec3(0.0f, 90.0f, 0.0f));
    setKeyframe(aim, barrel, AnimationChannel::Rotation, 0.0, Vec3(0.0f));
    setKeyframe(aim, barrel, AnimationChannel::Rotation, 1.0, Vec3(45.0f, 0.0f, 0.0f));
    animModel.animations.push_back(aim);
    std::vector<Diagnostic> luaDiags;
    const std::string script = generateAnimationUnitScriptLua(animModel, "pivot_rig", &luaDiags);
    ASSERT_FALSE(script.empty());
    const std::string code = stripLineComments(script);
    const std::string turretPrefix =
        "Turn(" + std::to_string(pieceLuaIndex(animModel, turret)) + ", 2, ";
    const std::string barrelPrefix =
        "Turn(" + std::to_string(pieceLuaIndex(animModel, barrel)) + ", 1, ";
    EXPECT_NE(code.find(turretPrefix), std::string::npos);
    EXPECT_NE(code.find(barrelPrefix), std::string::npos);
    const LuaCheckResult syntax = checkLuaSyntax(script);
    if (syntax.available) {
        EXPECT_TRUE(syntax.ok) << syntax.output;
    }

    RecoilPivotSimulator sim(im);
    const std::vector<PieceId> order = preorderPieces(im);
    for (PieceId id : order) {
        EXPECT_TRUE(nearMat4(sim.worldMatrix(id), worldMatrix(im, id), 1e-5f));
        const std::vector<Vec3> restWorld = worldVertices(im, id);
        const std::vector<Vec3> simWorld = sim.worldVertices(id);
        ASSERT_EQ(simWorld.size(), restWorld.size());
        for (size_t v = 0; v < restWorld.size(); ++v) {
            EXPECT_VEC3_NEAR(simWorld[v], restWorld[v], 1e-5f);
        }
    }

    const Vec3 turretPivotRest = worldPivot(im, turret);
    const Vec3 barrelPivotRest = worldPivot(im, barrel);
    const std::vector<Vec3> turretRest = worldVertices(im, turret);
    const std::vector<Vec3> barrelRest = worldVertices(im, barrel);
    const std::vector<Vec3> opticRest = worldVertices(im, optic);
    const Vec3 wheelLeftRest = worldPivot(im, wheelLeft);
    const Vec3 wheelRightRest = worldPivot(im, wheelRight);

    const Mat4 turretRot = glm::rotate(Mat4(1.0f), kPi * 0.5f, Vec3(0.0f, 1.0f, 0.0f));
    auto rotateAbout = [](const Vec3& point, const Vec3& pivot, const Mat4& rot) {
        return pivot + Vec3(rot * Vec4(point - pivot, 0.0f));
    };

    // Lua Turn(turret, y_axis, pi/2): turret, barrel, optic follow; wheels stay.
    sim.applyLuaTurn(turret, 2, kPi * 0.5f);
    EXPECT_VEC3_NEAR(sim.worldPivot(turret), turretPivotRest, 1e-5f);
    const std::vector<Vec3> turretTurnedPivot = sim.worldVertices(turret);
    ASSERT_EQ(turretTurnedPivot.size(), turretRest.size());
    for (size_t v = 0; v < turretRest.size(); ++v) {
        EXPECT_VEC3_NEAR(turretTurnedPivot[v],
                         rotateAbout(turretRest[v], turretPivotRest, turretRot), 1e-4f);
    }
    const Vec3 barrelPivotAfterTurret =
        rotateAbout(barrelPivotRest, turretPivotRest, turretRot);
    EXPECT_VEC3_NEAR(sim.worldPivot(barrel), barrelPivotAfterTurret, 1e-4f);
    EXPECT_GT(glm::length(barrelPivotAfterTurret - barrelPivotRest), 0.1f);

    const std::vector<Vec3> barrelAfterTurret = sim.worldVertices(barrel);
    const std::vector<Vec3> opticAfterTurret = sim.worldVertices(optic);
    ASSERT_EQ(barrelAfterTurret.size(), barrelRest.size());
    ASSERT_EQ(opticAfterTurret.size(), opticRest.size());
    for (size_t v = 0; v < barrelRest.size(); ++v) {
        EXPECT_VEC3_NEAR(barrelAfterTurret[v],
                         rotateAbout(barrelRest[v], turretPivotRest, turretRot), 1e-4f);
    }
    for (size_t v = 0; v < opticRest.size(); ++v) {
        EXPECT_VEC3_NEAR(opticAfterTurret[v],
                         rotateAbout(opticRest[v], turretPivotRest, turretRot), 1e-4f);
    }
    EXPECT_TRUE(nearMat4(sim.worldMatrix(wheelLeft), worldMatrix(im, wheelLeft), 1e-5f));
    EXPECT_TRUE(nearMat4(sim.worldMatrix(wheelRight), worldMatrix(im, wheelRight), 1e-5f));
    EXPECT_VEC3_NEAR(sim.worldPivot(wheelLeft), wheelLeftRest, 1e-5f);
    EXPECT_VEC3_NEAR(sim.worldPivot(wheelRight), wheelRightRest, 1e-5f);

    // Lua Turn(barrel, x_axis, pi/4): barrel and its optic child rotate
    // around the barrel pivot; turret/root/wheels do not move.
    const Mat4 turretWorldBeforeBarrel = sim.worldMatrix(turret);
    const std::vector<Vec3> turretBeforeBarrel = sim.worldVertices(turret);
    const Vec3 barrelPivotBeforeBarrel = sim.worldPivot(barrel);
    const Mat4 barrelRot = glm::rotate(Mat4(1.0f), kPi * 0.25f, Vec3(1.0f, 0.0f, 0.0f));
    sim.applyLuaTurn(barrel, 1, kPi * 0.25f);

    EXPECT_TRUE(nearMat4(sim.worldMatrix(turret), turretWorldBeforeBarrel, 1e-5f));
    const std::vector<Vec3> turretAfterBarrel = sim.worldVertices(turret);
    ASSERT_EQ(turretAfterBarrel.size(), turretBeforeBarrel.size());
    for (size_t v = 0; v < turretBeforeBarrel.size(); ++v) {
        EXPECT_VEC3_NEAR(turretAfterBarrel[v], turretBeforeBarrel[v], 1e-5f);
    }
    EXPECT_VEC3_NEAR(sim.worldPivot(barrel), barrelPivotBeforeBarrel, 1e-5f);
    EXPECT_VEC3_NEAR(sim.worldPivot(turret), turretPivotRest, 1e-5f);
    EXPECT_TRUE(nearMat4(sim.worldMatrix(wheelLeft), worldMatrix(im, wheelLeft), 1e-5f));
    EXPECT_TRUE(nearMat4(sim.worldMatrix(wheelRight), worldMatrix(im, wheelRight), 1e-5f));

    auto expectedAfterTurns = [&](const Vec3& restWorld) {
        const Vec3 local = Vec3(barrelRot * Vec4(restWorld - barrelPivotRest, 0.0f));
        const Vec3 inTurret = (barrelPivotRest - turretPivotRest) + local;
        return turretPivotRest + Vec3(turretRot * Vec4(inTurret, 0.0f));
    };
    const std::vector<Vec3> barrelAfterBarrel = sim.worldVertices(barrel);
    const std::vector<Vec3> opticAfterBarrel = sim.worldVertices(optic);
    ASSERT_EQ(barrelAfterBarrel.size(), barrelRest.size());
    ASSERT_EQ(opticAfterBarrel.size(), opticRest.size());
    bool barrelMoved = false;
    for (size_t v = 0; v < barrelRest.size(); ++v) {
        EXPECT_VEC3_NEAR(barrelAfterBarrel[v], expectedAfterTurns(barrelRest[v]), 1e-4f);
        if (glm::length(barrelAfterBarrel[v] - barrelAfterTurret[v]) > 1e-3f) barrelMoved = true;
    }
    EXPECT_TRUE(barrelMoved);
    bool opticMoved = false;
    for (size_t v = 0; v < opticRest.size(); ++v) {
        EXPECT_VEC3_NEAR(opticAfterBarrel[v], expectedAfterTurns(opticRest[v]), 1e-4f);
        if (glm::length(opticAfterBarrel[v] - opticAfterTurret[v]) > 1e-3f) opticMoved = true;
    }
    EXPECT_TRUE(opticMoved);
}

TEST(PivotRoundtripTest, RModelPreservesRestOriginPivotsMeshChildrenAndResetPivot) {
    PivotRig rig = makePivotRig(true);
    editRigPivots(rig);
    ASSERT_TRUE(movePivotKeepGeometry(rig.model, rig.wheelLeft, Vec3(0.02f, -0.03f, 0.04f)));
    const Model& original = rig.model;

    for (const char* name : {"turret", "barrel", "optic", "wheel_left", "wheel_right"}) {
        const Piece* piece = findPieceByName(original, name);
        ASSERT_NE(piece, nullptr) << name;
        EXPECT_GT(glm::length(piece->restOriginLocal), 1e-4f) << name;
    }

    auto bytes1 = project::serializeProject(original);
    ASSERT_TRUE(bytes1.ok()) << joinDiagnostics(bytes1.diagnostics);
    auto bytes2 = project::serializeProject(original);
    ASSERT_TRUE(bytes2.ok());
    EXPECT_EQ(*bytes1, *bytes2);

    auto loaded = project::deserializeProject(*bytes1);
    ASSERT_TRUE(loaded.ok()) << joinDiagnostics(loaded.diagnostics);
    expectModelsEqual(original, *loaded);

    TempDir dir("pivot_rmodel_");
    const std::string path = dir.file("pivot_rig.rmodel");
    auto saved = project::saveProjectFile(original, path);
    ASSERT_TRUE(saved.ok()) << joinDiagnostics(saved.diagnostics);
    auto loadedFile = project::loadProjectFile(path);
    ASSERT_TRUE(loadedFile.ok()) << joinDiagnostics(loadedFile.diagnostics);
    expectModelsEqual(original, *loadedFile);

    auto bytes3 = project::serializeProject(*loaded);
    ASSERT_TRUE(bytes3.ok());
    EXPECT_EQ(*bytes1, *bytes3);

    // Reset Pivot must restore the same rest origins after loading.
    Model originalReset = original;
    Model loadedReset = *loaded;
    const std::vector<PieceId> order = preorderPieces(originalReset);
    for (PieceId id : order) {
        ASSERT_TRUE(resetPivot(originalReset, id));
        ASSERT_TRUE(resetPivot(loadedReset, id));
    }
    expectModelsEqual(originalReset, loadedReset);

    // Non-finite restOriginLocal is rejected by serialization.
    Model bad = original;
    findPieceByName(bad, "turret")->restOriginLocal.x = std::numeric_limits<float>::quiet_NaN();
    auto badBytes = project::serializeProject(bad);
    EXPECT_FALSE(badBytes.ok());
    EXPECT_TRUE(hasError(badBytes.diagnostics));
}

TEST(PivotRoundtripTest, RModelRestOriginLocalFieldIsOptionalAndNextPieceIdIsValidated) {
    PivotRig rig = makePivotRig(true);
    editRigPivots(rig);
    const Model& original = rig.model;
    auto bytes = project::serializeProject(original);
    ASSERT_TRUE(bytes.ok()) << joinDiagnostics(bytes.diagnostics);

    // Legacy project without Piece::restOriginLocal loads with zero rest origin.
    auto entries = project::readZip(*bytes);
    ASSERT_TRUE(entries.ok());
    std::vector<project::ZipEntry> legacyEntries = *entries;
    bool stripped = false;
    for (project::ZipEntry& entry : legacyEntries) {
        if (entry.name != "manifest.json") continue;
        std::string text(entry.data.begin(), entry.data.end());
        stripped = removeJsonArrayField(text, "\"restOriginLocal\"");
        entry.data.assign(text.begin(), text.end());
    }
    ASSERT_TRUE(stripped);
    auto legacyZip = project::buildZip(legacyEntries);
    ASSERT_TRUE(legacyZip.ok()) << joinDiagnostics(legacyZip.diagnostics);
    auto legacy = project::deserializeProject(*legacyZip);
    ASSERT_TRUE(legacy.ok()) << joinDiagnostics(legacy.diagnostics);
    ASSERT_EQ(legacy->pieces.size(), original.pieces.size());
    for (const Piece& piece : legacy->pieces) {
        EXPECT_VEC3_NEAR(piece.restOriginLocal, Vec3(0.0f), 1e-6f) << piece.name;
    }
    for (size_t i = 0; i < original.pieces.size(); ++i) {
        EXPECT_VEC3_NEAR(legacy->pieces[i].transform.position,
                         original.pieces[i].transform.position, 1e-5f);
        EXPECT_EQ(legacy->pieces[i].mesh.indices, original.pieces[i].mesh.indices);
    }

    // A manifest with nextPieceId not greater than any existing piece id is rejected.
    const uint32_t maxId = [&]() {
        uint32_t result = 0;
        for (const Piece& piece : original.pieces) result = std::max(result, piece.id);
        return result;
    }();
    const std::string nextFrom = "\"nextPieceId\":" + std::to_string(original.nextPieceId);
    const std::string nextTo = "\"nextPieceId\":" + std::to_string(maxId);
    auto staleNextBytes = rewriteManifest(*bytes, nextFrom, nextTo);
    ASSERT_FALSE(staleNextBytes.empty());
    auto staleNext = project::deserializeProject(staleNextBytes);
    EXPECT_FALSE(staleNext.ok());
    EXPECT_TRUE(hasError(staleNext.diagnostics));
    EXPECT_TRUE(hasDiagContainingAny(staleNext.diagnostics, Severity::Error, {"nextPieceId"}))
        << joinDiagnostics(staleNext.diagnostics);
}

TEST(PivotRoundtripTest, LuaAnimationCompensatesPositionAndWarnsForAncestorRotation) {
    Model model = Model::makeDefault("lua_frame");
    model.root().name = "root";
    model.root().mesh = makeCubeMesh(1.0f);
    model.root().transform.position = Vec3(0.5f, 0.0f, 0.0f);
    model.root().transform.rotation = fromEulerDegrees(Vec3(0.0f, 90.0f, 0.0f));
    model.root().transform.scale = Vec3(2.0f, 1.0f, 1.5f);
    const PieceId child = addTestPiece(model, kRootPieceId, "child", makeCubeMesh(0.4f), Transform{});

    Animation anim;
    anim.name = "shift_and_turn";
    anim.duration = 1.0;
    anim.loop = false;
    setKeyframe(anim, child, AnimationChannel::Position, 0.0, Vec3(0.0f));
    setKeyframe(anim, child, AnimationChannel::Position, 1.0, Vec3(1.0f, 0.5f, -0.25f));
    setKeyframe(anim, child, AnimationChannel::Rotation, 0.0, Vec3(0.0f));
    setKeyframe(anim, child, AnimationChannel::Rotation, 1.0, Vec3(0.0f, 90.0f, 0.0f));
    model.animations.push_back(anim);

    std::vector<Diagnostic> diagnostics;
    const std::string script = generateAnimationUnitScriptLua(model, "lua_frame", &diagnostics);
    ASSERT_FALSE(script.empty());
    EXPECT_TRUE(hasDiagContainingAny(diagnostics, Severity::Warning, {"ancestor"}))
        << joinDiagnostics(diagnostics);
    EXPECT_TRUE(hasDiagContainingAny(diagnostics, Severity::Warning, {"child"}))
        << joinDiagnostics(diagnostics);
    EXPECT_TRUE(hasDiagContainingAny(diagnostics, Severity::Warning, {"baked", "Turn"}))
        << joinDiagnostics(diagnostics);

    const Mat3 ancestorLinear(localMatrix(model.root()));
    const Vec3 expectedDelta = ancestorLinear * Vec3(1.0f, 0.5f, -0.25f);
    const std::string childIndex = std::to_string(pieceLuaIndex(model, child));
    const std::vector<std::vector<std::string>> moves =
        findFunctionCalls(stripLineComments(script), "Move");
    bool sawAxis[3] = {false, false, false};
    Vec3 finalDestination(0.0f);
    for (const auto& args : moves) {
        if (args.size() < 4 || args[0] != childIndex) continue;
        int axis = 0;
        try {
            axis = std::stoi(args[1]);
        } catch (...) {
            continue;
        }
        if (axis < 1 || axis > 3) continue;
        finalDestination[axis - 1] = std::stof(args[2]);
        sawAxis[axis - 1] = true;
    }
    EXPECT_TRUE(sawAxis[0]);
    EXPECT_TRUE(sawAxis[1]);
    EXPECT_TRUE(sawAxis[2]);
    for (int axis = 0; axis < 3; ++axis) {
        EXPECT_NEAR(finalDestination[axis], expectedDelta[axis], 1e-4f)
            << "axis " << (axis + 1) << " script:\n" << script;
    }

    // A uniform scalar ancestor scales Position deltas but is rotation-safe.
    Model scalarModel = model;
    scalarModel.root().transform.rotation = Quat(1.0f, 0.0f, 0.0f, 0.0f);
    scalarModel.root().transform.scale = Vec3(2.0f, 2.0f, 2.0f);
    std::vector<Diagnostic> scalarDiags;
    const std::string scalarScript =
        generateAnimationUnitScriptLua(scalarModel, "lua_frame", &scalarDiags);
    ASSERT_FALSE(scalarScript.empty());
    EXPECT_TRUE(scalarScript.find("Turn(") != std::string::npos);
    EXPECT_FALSE(hasDiagContainingAny(scalarDiags, Severity::Warning, {"ancestor"}))
        << joinDiagnostics(scalarDiags);
}

} // namespace
} // namespace rme
