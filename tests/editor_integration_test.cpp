#include <gtest/gtest.h>

#include "TestUtils.h"

#include "core/Geometry.h"
#include "core/Transform.h"
#include "core/Validation.h"
#include "editor/Document.h"
#include "formats/s3o/S3OFormat.h"
#include "project/ProjectIO.h"
#include "scene/SceneOps.h"
#include "scene/TransformOps.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

constexpr float kPositionEps = 4e-3f;
constexpr float kMatrixEps = 4e-3f;

Mesh makeAsymmetricMesh() {
    Mesh mesh;
    mesh.vertices = {
        makeVertex({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}),
        makeVertex({3.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}),
        makeVertex({0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}),
        makeVertex({4.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}),
        makeVertex({5.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}),
        makeVertex({4.0f, 0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}),
    };
    mesh.indices = {0, 1, 2, 3, 4, 5};
    return mesh;
}

struct TankRig {
    Model model;
    PieceId body = kInvalidPiece;
    PieceId turret = kInvalidPiece;
    PieceId barrel = kInvalidPiece;
    PieceId muzzle = kInvalidPiece;
    PieceId optic = kInvalidPiece;
    PieceId wheel1 = kInvalidPiece;
    PieceId wheel2 = kInvalidPiece;
    PieceId wheel3 = kInvalidPiece;
    PieceId radar = kInvalidPiece;
};

TankRig makeTankRig() {
    TankRig rig;
    rig.model = Model::makeDefault("tank");
    rig.model.root().name = "root";
    rig.model.root().mesh = makeCubeMesh(0.4f);
    rig.model.root().material = 0;
    rig.model.root().transform =
        Transform{Vec3(0.5f, -0.2f, 0.75f), fromEulerDegrees(Vec3(5.0f, 15.0f, -8.0f)),
                  Vec3(1.25f, 1.25f, 1.25f)};

    rig.body = addTestPiece(rig.model, kRootPieceId, "body", makeAsymmetricMesh(),
                            Transform{Vec3(0.0f, 1.0f, 0.0f),
                                      fromEulerDegrees(Vec3(0.0f, 10.0f, 0.0f)),
                                      Vec3(1.2f, 0.8f, 1.0f)},
                            0);

    rig.turret = addTestPiece(rig.model, rig.body, "turret", makeAsymmetricMesh(),
                              Transform{Vec3(0.0f, 0.9f, 0.0f),
                                        fromEulerDegrees(Vec3(0.0f, -15.0f, 0.0f)),
                                        Vec3(1.0f, 1.0f, 1.0f)},
                              0);
    rig.model.findPiece(rig.turret)->restOriginLocal = Vec3(0.12f, 0.18f, -0.04f);

    rig.barrel = addTestPiece(rig.model, rig.turret, "barrel", makeQuadMesh(1.5f, 0.25f),
                              Transform{Vec3(0.55f, 0.15f, 0.05f),
                                        fromEulerDegrees(Vec3(0.0f, 0.0f, -8.0f)),
                                        Vec3(1.1f, 0.9f, 1.0f)},
                              0);
    rig.model.findPiece(rig.barrel)->restOriginLocal = Vec3(0.05f, -0.02f, 0.0f);

    rig.muzzle = addTestPiece(rig.model, rig.barrel, "muzzle", Mesh{},
                              Transform{Vec3(1.6f, 0.05f, -0.1f),
                                        fromEulerDegrees(Vec3(0.0f, 5.0f, 0.0f)),
                                        Vec3(1.0f, 1.0f, 1.0f)},
                              -1, true);

    rig.optic = addTestPiece(rig.model, rig.turret, "optic", makeCubeMesh(0.4f, Vec3(0.0f, 0.2f, 0.0f)),
                             Transform{Vec3(0.35f, 0.55f, 0.25f),
                                       fromEulerDegrees(Vec3(15.0f, 0.0f, 0.0f)),
                                       Vec3(0.8f, 1.0f, 0.9f)},
                             0);

    rig.wheel1 = addTestPiece(rig.model, rig.body, "wheel_01", makeCubeMesh(0.5f),
                              Transform{Vec3(0.85f, -0.25f, 0.65f),
                                        fromEulerDegrees(Vec3(0.0f, 0.0f, 10.0f)),
                                        Vec3(0.85f, 0.85f, 0.85f)},
                              0);
    rig.wheel2 = addTestPiece(rig.model, rig.body, "wheel_02", makeCubeMesh(0.5f),
                              Transform{Vec3(-0.15f, -0.2f, 0.65f),
                                        fromEulerDegrees(Vec3(0.0f, 0.0f, 20.0f)),
                                        Vec3(0.75f, 0.9f, 0.8f)},
                              0);
    rig.wheel3 = addTestPiece(rig.model, rig.body, "wheel_03", makeCubeMesh(0.5f),
                              Transform{Vec3(1.1f, -0.15f, -0.65f),
                                        fromEulerDegrees(Vec3(0.0f, 0.0f, -12.0f)),
                                        Vec3(0.9f, 0.85f, 1.0f)},
                              0);

    rig.radar = addTestPiece(rig.model, kRootPieceId, "radar", makeQuadMesh(0.6f, 0.35f),
                             Transform{Vec3(-0.8f, 1.3f, 0.2f),
                                       fromEulerDegrees(Vec3(0.0f, 35.0f, 0.0f)),
                                       Vec3(0.75f, 0.75f, 0.75f)},
                             0);
    return rig;
}

std::vector<Vec3> worldPositions(const Model& model, PieceId id) {
    std::vector<Vec3> out;
    const Piece* piece = model.findPiece(id);
    if (!piece) return out;
    const Mat4 world = worldMatrix(model, id);
    out.reserve(piece->mesh.vertices.size());
    for (const Vertex& vertex : piece->mesh.vertices) {
        out.push_back(Vec3(world * Vec4(vertex.position, 1.0f)));
    }
    return out;
}

void expectPositionsNear(const std::vector<Vec3>& expected, const std::vector<Vec3>& actual,
                         float eps) {
    ASSERT_EQ(actual.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        EXPECT_VEC3_NEAR(actual[i], expected[i], eps) << "vertex " << i;
    }
}

void expectTransformsNear(const Transform& expected, const Transform& actual, float eps) {
    EXPECT_VEC3_NEAR(actual.position, expected.position, eps);
    EXPECT_TRUE(nearQuat(actual.rotation, expected.rotation, eps))
        << "expected (" << expected.rotation.w << ", " << expected.rotation.x << ", "
        << expected.rotation.y << ", " << expected.rotation.z << ") got (" << actual.rotation.w
        << ", " << actual.rotation.x << ", " << actual.rotation.y << ", " << actual.rotation.z
        << ")";
    EXPECT_VEC3_NEAR(actual.scale, expected.scale, eps);
}

void expectModelsNear(const Model& expected, const Model& actual, float eps = 1e-4f) {
    EXPECT_EQ(actual.name, expected.name);
    EXPECT_EQ(actual.nextPieceId, expected.nextPieceId);
    ASSERT_EQ(actual.pieces.size(), expected.pieces.size());
    for (size_t i = 0; i < expected.pieces.size(); ++i) {
        const Piece& e = expected.pieces[i];
        const Piece& a = actual.pieces[i];
        SCOPED_TRACE("piece index " + std::to_string(i) + " id " + std::to_string(e.id));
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
        EXPECT_VEC3_NEAR(a.collision.scales, e.collision.scales, eps);
        EXPECT_VEC3_NEAR(a.collision.offsets, e.collision.offsets, eps);
        expectTransformsNear(e.transform, a.transform, eps);
        EXPECT_VEC3_NEAR(a.restOriginLocal, e.restOriginLocal, eps);
        ASSERT_EQ(a.mesh.vertices.size(), e.mesh.vertices.size());
        ASSERT_EQ(a.mesh.indices, e.mesh.indices);
        for (size_t v = 0; v < e.mesh.vertices.size(); ++v) {
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].position, e.mesh.vertices[v].position, eps);
            EXPECT_VEC3_NEAR(a.mesh.vertices[v].normal, e.mesh.vertices[v].normal, eps);
            EXPECT_TRUE(nearVec2(a.mesh.vertices[v].uv, e.mesh.vertices[v].uv, eps));
        }
    }
    ASSERT_EQ(actual.materials.size(), expected.materials.size());
    for (size_t i = 0; i < expected.materials.size(); ++i) {
        EXPECT_EQ(actual.materials[i].name, expected.materials[i].name);
        EXPECT_EQ(actual.materials[i].colorTexture, expected.materials[i].colorTexture);
        EXPECT_EQ(actual.materials[i].otherTexture, expected.materials[i].otherTexture);
    }
}

std::unordered_map<PieceId, Mat4> allWorldMatrices(const Model& model) {
    std::unordered_map<PieceId, Mat4> result;
    for (PieceId id : preorderPieces(model)) result.emplace(id, worldMatrix(model, id));
    return result;
}

std::unordered_map<PieceId, Vec3> allPivots(const Model& model) {
    std::unordered_map<PieceId, Vec3> result;
    for (PieceId id : preorderPieces(model)) result.emplace(id, worldPivot(model, id));
    return result;
}

void expectOtherWorldMatricesNear(const Model& expected, const Model& actual, PieceId ignore,
                                  float eps = kMatrixEps) {
    const auto expectedMatrices = allWorldMatrices(expected);
    for (PieceId id : preorderPieces(expected)) {
        if (id == ignore) continue;
        ASSERT_TRUE(actual.findPiece(id) != nullptr);
        EXPECT_TRUE(nearMat4(worldMatrix(actual, id), expectedMatrices.at(id), eps))
            << "piece " << expected.findPiece(id)->name;
    }
}

void expectPivotMovePreserved(const Model& before, const Model& after, PieceId target,
                              const Vec3& expectedWorldPivot, float eps = kPositionEps) {
    const Piece* beforePiece = before.findPiece(target);
    const Piece* afterPiece = after.findPiece(target);
    ASSERT_NE(beforePiece, nullptr);
    ASSERT_NE(afterPiece, nullptr);
    SCOPED_TRACE("target " + beforePiece->name);

    expectPositionsNear(worldPositions(before, target), worldPositions(after, target), eps);
    EXPECT_TRUE(nearQuat(afterPiece->transform.rotation, beforePiece->transform.rotation, 1e-4f));
    EXPECT_VEC3_NEAR(afterPiece->transform.scale, beforePiece->transform.scale, 1e-4f);
    EXPECT_VEC3_NEAR(worldPivot(after, target), expectedWorldPivot, eps);

    expectOtherWorldMatricesNear(before, after, target, eps);
    for (PieceId id : preorderPieces(before)) {
        if (id == target) continue;
        EXPECT_VEC3_NEAR(worldPivot(after, id), worldPivot(before, id), eps)
            << "other piece pivot " << before.findPiece(id)->name;
    }
}

void expectSingleUndoRedo(Document& doc, const std::string& label, const Model& before,
                          const Model& after) {
    EXPECT_EQ(doc.undoLabel(), label);
    EXPECT_EQ(doc.undoDepth(), 1u);
    EXPECT_EQ(doc.redoDepth(), 0u);
    const Model afterSnapshot = after;
    ASSERT_TRUE(doc.undo());
    EXPECT_EQ(doc.undoDepth(), 0u);
    EXPECT_EQ(doc.redoDepth(), 1u);
    expectModelsNear(before, doc.model());
    ASSERT_TRUE(doc.redo());
    EXPECT_EQ(doc.undoDepth(), 1u);
    EXPECT_EQ(doc.redoDepth(), 0u);
    expectModelsNear(afterSnapshot, doc.model());
}

Mat4 rotationAbout(const Vec3& center, const Vec3& axis, float angle) {
    const Quat q = glm::angleAxis(angle, glm::normalize(axis));
    const Mat4 r = glm::mat4_cast(q);
    return glm::translate(Mat4(1.0f), center) * r * glm::translate(Mat4(1.0f), -center);
}

bool containsId(const std::vector<PieceId>& ids, PieceId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

size_t subtreeSize(const Model& model, PieceId root) {
    std::unordered_set<PieceId> visited;
    std::vector<PieceId> stack{root};
    size_t count = 0;
    while (!stack.empty()) {
        const PieceId id = stack.back();
        stack.pop_back();
        if (!visited.insert(id).second) continue;
        const Piece* piece = model.findPiece(id);
        if (!piece) continue;
        ++count;
        for (PieceId child : piece->children) stack.push_back(child);
    }
    return count;
}

// ---------------------------------------------------------------------------
// 1. Individual pivots on every part of the tank hierarchy
// ---------------------------------------------------------------------------

TEST(EditorIntegrationTest, IndividualPiecePivotToolsPreserveGeometryAndSubtree) {
    const TankRig base = makeTankRig();
    const std::vector<PieceId> targets = {base.body,   base.turret, base.barrel, base.muzzle,
                                          base.optic,  base.wheel1, base.wheel2, base.wheel3,
                                          base.radar};

    for (PieceId target : targets) {
        const Piece* basePiece = base.model.findPiece(target);
        ASSERT_NE(basePiece, nullptr);
        const std::string targetName = basePiece->name;
        const Transform baseTransform = basePiece->transform;
        const Vec3 baseRestLocal = basePiece->restOriginLocal;
        const Vec3 originalRestWorld =
            Vec3(worldMatrix(base.model, target) * Vec4(baseRestLocal, 1.0f));
        SCOPED_TRACE("target " + targetName);

        auto runSingle = [&](const std::string& label,
                             const std::function<bool(Model&, PieceId)>& operation,
                             const Vec3& expectedPivot) {
            SCOPED_TRACE(label);
            Document doc(base.model);
            const Model before = doc.model();
            ASSERT_TRUE(doc.modify(label, [&](Model& m) { return operation(m, target); }));
            const Model after = doc.model();
            expectPivotMovePreserved(before, after, target, expectedPivot);
            expectSingleUndoRedo(doc, label, before, after);
        };

        const Vec3 oldPivot = worldPivot(base.model, target);
        const Vec3 setTarget = oldPivot + Vec3(0.65f, -0.35f, 0.4f);
        runSingle("setWorldPivotKeepGeometry",
                  [setTarget](Model& m, PieceId id) {
                      return setWorldPivotKeepGeometry(m, id, setTarget);
                  },
                  setTarget);

        const Vec3 delta(-0.4f, 0.25f, 0.2f);
        runSingle("movePivotKeepGeometry",
                  [delta](Model& m, PieceId id) { return movePivotKeepGeometry(m, id, delta); },
                  oldPivot + delta);

        runSingle("preset GeometryCenter",
                  [](Model& m, PieceId id) {
                      return applyPivotPreset(m, id, PivotPreset::GeometryCenter);
                  },
                  pieceGeometryCenterWorld(base.model, target));
        runSingle("preset BoundsCenter",
                  [](Model& m, PieceId id) {
                      return applyPivotPreset(m, id, PivotPreset::BoundsCenter);
                  },
                  pieceBoundsCenterWorld(base.model, target));
        runSingle("preset WorldOrigin",
                  [](Model& m, PieceId id) {
                      return applyPivotPreset(m, id, PivotPreset::WorldOrigin);
                  },
                  Vec3(0.0f));
        runSingle("preset ParentOrigin",
                  [](Model& m, PieceId id) {
                      return applyPivotPreset(m, id, PivotPreset::ParentOrigin);
                  },
                  pieceParentOriginWorld(base.model, target));

        // Reset Pivot after two moves restores the initial rest origin, local
        // pivot/restOrigin, geometry and the whole subtree snapshot.
        {
            SCOPED_TRACE("resetPivot");
            Document doc(base.model);
            const Model initial = doc.model();
            ASSERT_TRUE(doc.modify("Move pivot before reset", [&](Model& m) {
                return movePivotKeepGeometry(m, target, Vec3(0.55f, -0.25f, 0.35f));
            }));
            ASSERT_TRUE(doc.modify("WorldOrigin before reset", [&](Model& m) {
                return applyPivotPreset(m, target, PivotPreset::WorldOrigin);
            }));
            const Model beforeReset = doc.model();
            ASSERT_TRUE(doc.modify("resetPivot",
                                   [&](Model& m) { return resetPivot(m, target); }));
            const Model afterReset = doc.model();
            expectPivotMovePreserved(beforeReset, afterReset, target, originalRestWorld);
            EXPECT_VEC3_NEAR(afterReset.findPiece(target)->restOriginLocal, Vec3(0.0f), 4e-3f);
            Transform expectedResetTransform = baseTransform;
            expectedResetTransform.position = Vec3(
                glm::inverse(parentWorldMatrix(initial, target)) * Vec4(originalRestWorld, 1.0f));
            expectTransformsNear(expectedResetTransform,
                                 afterReset.findPiece(target)->transform, 4e-3f);
            expectOtherWorldMatricesNear(initial, afterReset, target);
            const Model afterResetCopy = afterReset;
            ASSERT_TRUE(doc.undo());
            expectModelsNear(beforeReset, doc.model());
            ASSERT_TRUE(doc.redo());
            expectModelsNear(afterResetCopy, doc.model());
        }

        // Selected vertex pivot validity: out-of-range/marker/missing indices
        // fail without recording undo.
        {
            SCOPED_TRACE("setPivotToVertex validity");
            Document bad(base.model);
            const Model snapshot = bad.model();
            const uint32_t invalidIndex =
                static_cast<uint32_t>(snapshot.findPiece(target)->mesh.vertices.size());
            EXPECT_FALSE(bad.modify("invalid vertex index", [&](Model& m) {
                return setPivotToVertex(m, target, invalidIndex);
            }));
            expectModelsNear(snapshot, bad.model());
            EXPECT_EQ(bad.undoDepth(), 0u);
            EXPECT_FALSE(bad.modify("missing piece vertex", [&](Model& m) {
                return setPivotToVertex(m, 99999u, 0u);
            }));
            expectModelsNear(snapshot, bad.model());
            EXPECT_EQ(bad.undoDepth(), 0u);
        }

        if (!basePiece->mesh.vertices.empty()) {
            SCOPED_TRACE("setPivotToVertex valid");
            Document doc(base.model);
            const Model before = doc.model();
            const uint32_t vertexIndex =
                static_cast<uint32_t>(before.findPiece(target)->mesh.vertices.size() - 1);
            const Vec3 expected =
                Vec3(worldMatrix(before, target) *
                     Vec4(before.findPiece(target)->mesh.vertices[vertexIndex].position, 1.0f));
            ASSERT_TRUE(doc.modify("setPivotToVertex", [&](Model& m) {
                return setPivotToVertex(m, target, vertexIndex);
            }));
            const Model after = doc.model();
            expectPivotMovePreserved(before, after, target, expected);
            expectSingleUndoRedo(doc, "setPivotToVertex", before, after);
        }
    }
}

// ---------------------------------------------------------------------------
// 2. Rotation behavior on turret, barrel and wheel
// ---------------------------------------------------------------------------

TEST(EditorIntegrationTest, RotationsOrbitChildrenAndKeepPivotsFixed) {
    TankRig rig = makeTankRig();
    Document doc(rig.model);
    const Model initial = doc.model();
    const auto initialMatrices = allWorldMatrices(initial);
    const auto initialPivots = allPivots(initial);

    // --- Rotate turret: children barrel/muzzle/optic orbit around turret pivot.
    {
        const Vec3 newEuler(12.0f, 38.0f, -9.0f);
        const Transform turretBefore = initial.findPiece(rig.turret)->transform;
        Transform expectedTurretTransform = turretBefore;
        expectedTurretTransform.rotation = fromEulerDegrees(newEuler);
        const Mat4 expectedTurretWorld =
            parentWorldMatrix(initial, rig.turret) * transformMatrix(expectedTurretTransform);
        const Mat4 expectedBarrelWorld =
            expectedTurretWorld * localMatrix(*initial.findPiece(rig.barrel));
        const Mat4 expectedMuzzleWorld =
            expectedBarrelWorld * localMatrix(*initial.findPiece(rig.muzzle));
        const Mat4 expectedOpticWorld =
            expectedTurretWorld * localMatrix(*initial.findPiece(rig.optic));

        ASSERT_TRUE(doc.modify("Rotate turret", [&](Model& m) {
            return setPieceRotationEuler(m, rig.turret, newEuler);
        }));
        const Model afterTurret = doc.model();
        EXPECT_EQ(doc.undoDepth(), 1u);
        EXPECT_TRUE(nearMat4(worldMatrix(afterTurret, rig.turret), expectedTurretWorld,
                             kMatrixEps));
        EXPECT_TRUE(nearMat4(worldMatrix(afterTurret, rig.barrel), expectedBarrelWorld,
                             kMatrixEps));
        EXPECT_TRUE(nearMat4(worldMatrix(afterTurret, rig.muzzle), expectedMuzzleWorld,
                             kMatrixEps));
        EXPECT_TRUE(nearMat4(worldMatrix(afterTurret, rig.optic), expectedOpticWorld,
                             kMatrixEps));
        EXPECT_VEC3_NEAR(worldPivot(afterTurret, rig.turret), initialPivots.at(rig.turret),
                         1e-4f);
        for (PieceId child : {rig.barrel, rig.muzzle, rig.optic}) {
            EXPECT_GT(glm::length(worldPivot(afterTurret, child) - initialPivots.at(child)), 1e-2f)
                << afterTurret.findPiece(child)->name;
            expectTransformsNear(initial.findPiece(child)->transform,
                                 afterTurret.findPiece(child)->transform, 1e-4f);
        }
        for (PieceId unchanged :
             {kRootPieceId, rig.body, rig.wheel1, rig.wheel2, rig.wheel3, rig.radar}) {
            EXPECT_TRUE(nearMat4(worldMatrix(afterTurret, unchanged),
                                 initialMatrices.at(unchanged), 1e-4f))
                << afterTurret.findPiece(unchanged)->name;
        }

        ASSERT_TRUE(doc.undo());
        expectModelsNear(initial, doc.model());
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterTurret, doc.model());
        ASSERT_TRUE(doc.undo());
        expectModelsNear(initial, doc.model());
        EXPECT_TRUE(doc.canRedo());
    }

    // --- Rotate barrel: turret and optic stay fixed, muzzle orbits barrel pivot.
    {
        const Vec3 newEuler(22.0f, -18.0f, 25.0f);
        const Transform barrelBefore = initial.findPiece(rig.barrel)->transform;
        Transform expectedBarrelTransform = barrelBefore;
        expectedBarrelTransform.rotation = fromEulerDegrees(newEuler);
        const Mat4 expectedBarrelWorld =
            parentWorldMatrix(initial, rig.barrel) * transformMatrix(expectedBarrelTransform);
        const Mat4 expectedMuzzleWorld =
            expectedBarrelWorld * localMatrix(*initial.findPiece(rig.muzzle));

        ASSERT_TRUE(doc.modify("Rotate barrel", [&](Model& m) {
            return setPieceRotationEuler(m, rig.barrel, newEuler);
        }));
        EXPECT_FALSE(doc.canRedo());
        const Model afterBarrel = doc.model();
        EXPECT_TRUE(nearMat4(worldMatrix(afterBarrel, rig.barrel), expectedBarrelWorld,
                             kMatrixEps));
        EXPECT_VEC3_NEAR(worldPivot(afterBarrel, rig.barrel), initialPivots.at(rig.barrel),
                         1e-4f);
        EXPECT_TRUE(nearMat4(worldMatrix(afterBarrel, rig.turret),
                             initialMatrices.at(rig.turret), 1e-4f));
        EXPECT_TRUE(nearMat4(worldMatrix(afterBarrel, rig.optic),
                             initialMatrices.at(rig.optic), 1e-4f));
        EXPECT_TRUE(nearMat4(worldMatrix(afterBarrel, rig.muzzle), expectedMuzzleWorld,
                             kMatrixEps));
        EXPECT_GT(glm::length(worldPivot(afterBarrel, rig.muzzle) -
                              initialPivots.at(rig.muzzle)),
                  1e-2f);
        for (PieceId unchanged :
             {kRootPieceId, rig.body, rig.turret, rig.optic, rig.wheel1, rig.wheel2,
              rig.wheel3, rig.radar}) {
            EXPECT_TRUE(nearMat4(worldMatrix(afterBarrel, unchanged),
                                 initialMatrices.at(unchanged), 1e-4f))
                << afterBarrel.findPiece(unchanged)->name;
        }

        ASSERT_TRUE(doc.undo());
        expectModelsNear(initial, doc.model());
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterBarrel, doc.model());
        ASSERT_TRUE(doc.undo());
        expectModelsNear(initial, doc.model());
    }

    // --- Rotate wheel around its own pivot: center fixed, geometry orbits.
    {
        const Vec3 newEuler(30.0f, -15.0f, 20.0f);
        const Transform wheelBefore = initial.findPiece(rig.wheel1)->transform;
        Transform expectedWheelTransform = wheelBefore;
        expectedWheelTransform.rotation = fromEulerDegrees(newEuler);
        const Mat4 expectedWheelWorld =
            parentWorldMatrix(initial, rig.wheel1) * transformMatrix(expectedWheelTransform);
        const Vec3 oldCenter = pieceBoundsCenterWorld(initial, rig.wheel1);

        ASSERT_TRUE(doc.modify("Rotate wheel", [&](Model& m) {
            return setPieceRotationEuler(m, rig.wheel1, newEuler);
        }));
        const Model afterWheel = doc.model();
        EXPECT_VEC3_NEAR(worldPivot(afterWheel, rig.wheel1),
                         initialPivots.at(rig.wheel1), 1e-4f);
        EXPECT_VEC3_NEAR(pieceBoundsCenterWorld(afterWheel, rig.wheel1), oldCenter, 2e-3f);
        EXPECT_TRUE(nearMat4(worldMatrix(afterWheel, rig.wheel1), expectedWheelWorld,
                             kMatrixEps));

        const std::vector<Vec3> oldPositions = worldPositions(initial, rig.wheel1);
        const std::vector<Vec3> newPositions = worldPositions(afterWheel, rig.wheel1);
        ASSERT_EQ(newPositions.size(), oldPositions.size());
        bool moved = false;
        const Piece* wheelPiece = initial.findPiece(rig.wheel1);
        ASSERT_NE(wheelPiece, nullptr);
        for (size_t i = 0; i < newPositions.size(); ++i) {
            const Vec3 expected =
                Vec3(expectedWheelWorld * Vec4(wheelPiece->mesh.vertices[i].position, 1.0f));
            EXPECT_VEC3_NEAR(newPositions[i], expected, kPositionEps) << "vertex " << i;
            if (glm::length(newPositions[i] - oldPositions[i]) > 1e-3f) moved = true;
        }
        EXPECT_TRUE(moved);

        for (PieceId unchanged :
             {kRootPieceId, rig.body, rig.turret, rig.barrel, rig.muzzle, rig.optic,
              rig.wheel2, rig.wheel3, rig.radar}) {
            EXPECT_TRUE(nearMat4(worldMatrix(afterWheel, unchanged),
                                 initialMatrices.at(unchanged), 1e-4f))
                << afterWheel.findPiece(unchanged)->name;
        }

        const Model afterWheelCopy = afterWheel;
        ASSERT_TRUE(doc.undo());
        expectModelsNear(initial, doc.model());
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterWheelCopy, doc.model());
    }
}

// ---------------------------------------------------------------------------
// 3. Multi-selection transforms, rotation modes, undo/redo and failures
// ---------------------------------------------------------------------------

TEST(EditorIntegrationTest, MultiSelectionMoveRotateScaleAllRotationModesUndoRedo) {
    const Vec3 axis(0.25f, 0.85f, -0.45f);
    const float angle = 0.7f;

    for (RotationMode mode :
         {RotationMode::IndividualOrigins, RotationMode::MedianPoint,
          RotationMode::ActiveObject, RotationMode::WorldOrigin}) {
        SCOPED_TRACE("rotation mode " + std::to_string(static_cast<int>(mode)));
        TankRig rig = makeTankRig();
        Document doc(rig.model);
        const Model before = doc.model();
        const auto oldMatrices = allWorldMatrices(before);
        const auto oldPivots = allPivots(before);
        const std::vector<PieceId> selection = {rig.body, rig.turret};
        const PieceId active = rig.turret;

        Vec3 expectedCenter(0.0f);
        if (mode == RotationMode::MedianPoint) {
            expectedCenter = (oldPivots.at(rig.body) + oldPivots.at(rig.turret)) / 2.0f;
        } else if (mode == RotationMode::ActiveObject) {
            expectedCenter = oldPivots.at(active);
        } else if (mode == RotationMode::IndividualOrigins) {
            expectedCenter = oldPivots.at(active);
        }
        EXPECT_VEC3_NEAR(selectionRotationCenter(before, selection, active, mode),
                         expectedCenter, 1e-3f);

        std::vector<PieceTransformChange> changes;
        std::string error;
        ASSERT_TRUE(computeSelectionRotate(before, selection, active, mode, axis, angle,
                                           changes, &error))
            << error;
        EXPECT_TRUE(error.empty());
        ASSERT_EQ(changes.size(), selection.size());
        const std::unordered_set<PieceId> changedIds{
            changes[0].id, changes[1].id};
        EXPECT_EQ(changedIds.count(rig.body), 1u);
        EXPECT_EQ(changedIds.count(rig.turret), 1u);
        expectModelsNear(before, doc.model());

        const uint64_t revisionBefore = doc.revision();
        ASSERT_TRUE(doc.modify("Rotate selection", [&](Model& m) {
            return applyTransformChanges(m, changes);
        }));
        EXPECT_EQ(doc.undoDepth(), 1u);
        EXPECT_EQ(doc.revision(), revisionBefore + 1);
        const Model after = doc.model();

        Mat4 expectedBodyWorld;
        Mat4 expectedTurretWorld;
        if (mode == RotationMode::IndividualOrigins) {
            expectedBodyWorld =
                rotationAbout(oldPivots.at(rig.body), axis, angle) * oldMatrices.at(rig.body);
            expectedTurretWorld =
                rotationAbout(oldPivots.at(rig.turret), axis, angle) * oldMatrices.at(rig.turret);
        } else {
            const Mat4 worldDelta = rotationAbout(expectedCenter, axis, angle);
            expectedBodyWorld = worldDelta * oldMatrices.at(rig.body);
            expectedTurretWorld = worldDelta * oldMatrices.at(rig.turret);
        }
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.body), expectedBodyWorld, kMatrixEps));
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.turret), expectedTurretWorld,
                             kMatrixEps));

        // Pivots outside the selected subtree stay fixed.
        EXPECT_TRUE(nearMat4(worldMatrix(after, kRootPieceId),
                             oldMatrices.at(kRootPieceId), 1e-4f));
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.radar), oldMatrices.at(rig.radar), 1e-4f));
        EXPECT_VEC3_NEAR(worldPivot(after, kRootPieceId), oldPivots.at(kRootPieceId), 1e-4f);
        EXPECT_VEC3_NEAR(worldPivot(after, rig.radar), oldPivots.at(rig.radar), 1e-4f);

        auto expectUnselectedChildFollows = [&](PieceId child, const Mat4& newParentWorld) {
            const Piece* beforeChild = before.findPiece(child);
            ASSERT_NE(beforeChild, nullptr);
            const Mat4 expectedWorld = newParentWorld * localMatrix(*beforeChild);
            EXPECT_TRUE(nearMat4(worldMatrix(after, child), expectedWorld, kMatrixEps))
                << beforeChild->name;
            expectTransformsNear(beforeChild->transform, after.findPiece(child)->transform,
                                 1e-4f);
        };
        expectUnselectedChildFollows(rig.barrel, expectedTurretWorld);
        expectUnselectedChildFollows(rig.optic, expectedTurretWorld);
        expectUnselectedChildFollows(rig.wheel1, expectedBodyWorld);
        expectUnselectedChildFollows(rig.wheel2, expectedBodyWorld);
        expectUnselectedChildFollows(rig.wheel3, expectedBodyWorld);
        const Mat4 expectedBarrelWorld =
            expectedTurretWorld * localMatrix(*before.findPiece(rig.barrel));
        expectUnselectedChildFollows(rig.muzzle, expectedBarrelWorld);

        if (mode != RotationMode::IndividualOrigins) {
            // Selected parent + child share the same rigid world delta, so the
            // child's local transform must not be double-transformed.
            expectTransformsNear(before.findPiece(rig.turret)->transform,
                                 after.findPiece(rig.turret)->transform, 2e-3f);
        }

        const Model afterCopy = after;
        ASSERT_TRUE(doc.undo());
        expectModelsNear(before, doc.model());
        EXPECT_EQ(doc.undoDepth(), 0u);
        EXPECT_EQ(doc.redoDepth(), 1u);
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterCopy, doc.model());
        EXPECT_EQ(doc.undoDepth(), 1u);
        EXPECT_EQ(doc.redoDepth(), 0u);
    }

    // --- Selection move with selected parent + child and unselected children.
    {
        TankRig rig = makeTankRig();
        Document doc(rig.model);
        const Model before = doc.model();
        const auto oldMatrices = allWorldMatrices(before);
        const std::vector<PieceId> selection = {rig.body, rig.turret};
        const Vec3 delta(1.2f, -0.4f, 0.7f);
        std::vector<PieceTransformChange> changes;
        std::string error;
        ASSERT_TRUE(computeSelectionMove(before, selection, delta, changes, &error)) << error;
        ASSERT_EQ(changes.size(), selection.size());
        ASSERT_TRUE(doc.modify("Move selection", [&](Model& m) {
            return applyTransformChanges(m, changes);
        }));
        EXPECT_EQ(doc.undoDepth(), 1u);
        const Model after = doc.model();
        const Mat4 translation = glm::translate(Mat4(1.0f), delta);
        const Mat4 expectedBodyWorld = translation * oldMatrices.at(rig.body);
        const Mat4 expectedTurretWorld = translation * oldMatrices.at(rig.turret);
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.body), expectedBodyWorld, kMatrixEps));
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.turret), expectedTurretWorld,
                             kMatrixEps));
        for (PieceId child : {rig.barrel, rig.optic, rig.wheel1, rig.wheel2, rig.wheel3}) {
            const Mat4 expectedWorld =
                (child == rig.barrel || child == rig.optic ? expectedTurretWorld
                                                           : expectedBodyWorld) *
                localMatrix(*before.findPiece(child));
            EXPECT_TRUE(nearMat4(worldMatrix(after, child), expectedWorld, kMatrixEps))
                << after.findPiece(child)->name;
            expectTransformsNear(before.findPiece(child)->transform,
                                 after.findPiece(child)->transform, 1e-4f);
        }
        const Mat4 expectedBarrelWorld =
            expectedTurretWorld * localMatrix(*before.findPiece(rig.barrel));
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.muzzle),
                             expectedBarrelWorld * localMatrix(*before.findPiece(rig.muzzle)),
                             kMatrixEps));
        EXPECT_TRUE(nearMat4(worldMatrix(after, kRootPieceId),
                             oldMatrices.at(kRootPieceId), 1e-4f));
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.radar), oldMatrices.at(rig.radar), 1e-4f));
        const Model afterCopy = after;
        ASSERT_TRUE(doc.undo());
        expectModelsNear(before, doc.model());
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterCopy, doc.model());
    }

    // --- Selection scale (uniform factors keep rotated/non-uniform parents TRS-safe).
    {
        TankRig rig = makeTankRig();
        Document doc(rig.model);
        const Model before = doc.model();
        const auto oldMatrices = allWorldMatrices(before);
        const std::vector<PieceId> selection = {rig.body, rig.turret};
        const PieceId active = rig.turret;
        const Vec3 center =
            selectionRotationCenter(before, selection, active, RotationMode::MedianPoint);
        const Quat basisQuat =
            glm::angleAxis(0.45f, glm::normalize(Vec3(1.0f, 0.3f, -0.5f)));
        const Mat3 basis = glm::mat3_cast(basisQuat);
        const Vec3 factors(1.25f, 1.25f, 1.25f);

        Mat3 diag(0.0f);
        diag[0][0] = factors.x;
        diag[1][1] = factors.y;
        diag[2][2] = factors.z;
        const Mat3 linear = basis * diag * glm::inverse(basis);
        Mat4 worldDelta(1.0f);
        for (int col = 0; col < 3; ++col) {
            for (int row = 0; row < 3; ++row) worldDelta[col][row] = linear[col][row];
        }
        worldDelta[3] = Vec4(center - linear * center, 1.0f);

        std::vector<PieceTransformChange> changes;
        std::string error;
        ASSERT_TRUE(computeSelectionScale(before, selection, center, basis, factors, changes,
                                          &error))
            << error;
        ASSERT_EQ(changes.size(), selection.size());
        ASSERT_TRUE(doc.modify("Scale selection", [&](Model& m) {
            return applyTransformChanges(m, changes);
        }));
        EXPECT_EQ(doc.undoDepth(), 1u);
        const Model after = doc.model();
        const Mat4 expectedBodyWorld = worldDelta * oldMatrices.at(rig.body);
        const Mat4 expectedTurretWorld = worldDelta * oldMatrices.at(rig.turret);
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.body), expectedBodyWorld, kMatrixEps));
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.turret), expectedTurretWorld,
                             kMatrixEps));
        for (PieceId child : {rig.barrel, rig.optic, rig.wheel1, rig.wheel2, rig.wheel3}) {
            const Mat4 expectedWorld =
                (child == rig.barrel || child == rig.optic ? expectedTurretWorld
                                                           : expectedBodyWorld) *
                localMatrix(*before.findPiece(child));
            EXPECT_TRUE(nearMat4(worldMatrix(after, child), expectedWorld, kMatrixEps))
                << after.findPiece(child)->name;
            expectTransformsNear(before.findPiece(child)->transform,
                                 after.findPiece(child)->transform, 1e-4f);
        }
        const Mat4 expectedBarrelWorld =
            expectedTurretWorld * localMatrix(*before.findPiece(rig.barrel));
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.muzzle),
                             expectedBarrelWorld * localMatrix(*before.findPiece(rig.muzzle)),
                             kMatrixEps));
        EXPECT_TRUE(nearMat4(worldMatrix(after, kRootPieceId),
                             oldMatrices.at(kRootPieceId), 1e-4f));
        EXPECT_TRUE(nearMat4(worldMatrix(after, rig.radar), oldMatrices.at(rig.radar), 1e-4f));
        const Model afterCopy = after;
        ASSERT_TRUE(doc.undo());
        expectModelsNear(before, doc.model());
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterCopy, doc.model());
    }
}

TEST(EditorIntegrationTest, MultiSelectionFailuresRollBackAndPreserveRedo) {
    TankRig rig = makeTankRig();
    Document doc(rig.model);
    const Model initial = doc.model();

    const Vec3 pivotDelta(0.3f, 0.2f, 0.1f);
    ASSERT_TRUE(doc.modify("Move turret pivot", [&](Model& m) {
        return movePivotKeepGeometry(m, rig.turret, pivotDelta);
    }));
    const Model movedState = doc.model();
    ASSERT_TRUE(doc.undo());
    const Model snapshot = doc.model();
    expectModelsNear(initial, snapshot);
    EXPECT_EQ(doc.undoDepth(), 0u);
    EXPECT_EQ(doc.redoDepth(), 1u);
    const uint64_t revisionBefore = doc.revision();

    const Vec3 moveDelta(0.5f, 0.25f, -0.15f);
    std::vector<PieceTransformChange> changes;
    std::string error;

    // Missing selection fails before Document::modify; redo stack is intact.
    EXPECT_FALSE(computeSelectionMove(doc.model(), {rig.body, 99999u}, moveDelta, changes,
                                      &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(changes.empty());
    EXPECT_FALSE(doc.modify("Move with missing piece", [&](Model& m) {
        std::vector<PieceTransformChange> local;
        std::string localError;
        if (!computeSelectionMove(m, {rig.body, 99999u}, moveDelta, local, &localError)) {
            return false;
        }
        return applyTransformChanges(m, local);
    }));
    expectModelsNear(snapshot, doc.model());
    EXPECT_EQ(doc.undoDepth(), 0u);
    EXPECT_EQ(doc.redoDepth(), 1u);
    EXPECT_EQ(doc.revision(), revisionBefore);

    // A locked piece inside a multi-selection is rejected atomically and the
    // Document snapshot restores even direct mutations made by the callback.
    EXPECT_FALSE(doc.modify("Move with locked piece", [&](Model& m) {
        m.findPiece(rig.turret)->locked = true;
        std::vector<PieceTransformChange> local;
        std::string localError;
        if (!computeSelectionMove(m, {rig.body, rig.turret}, moveDelta, local, &localError)) {
            return false;
        }
        return applyTransformChanges(m, local);
    }));
    expectModelsNear(snapshot, doc.model());
    EXPECT_FALSE(doc.model().findPiece(rig.turret)->locked);
    EXPECT_EQ(doc.undoDepth(), 0u);
    EXPECT_EQ(doc.redoDepth(), 1u);
    EXPECT_EQ(doc.revision(), revisionBefore);

    // Rotate/scale with locked or missing pieces are also rejected.
    Model locked = snapshot;
    locked.findPiece(rig.body)->locked = true;
    EXPECT_FALSE(computeSelectionRotate(locked, {rig.body, rig.turret}, rig.turret,
                                        RotationMode::MedianPoint, Vec3(0.0f, 1.0f, 0.0f),
                                        0.5f, changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(changes.empty());
    error.clear();
    EXPECT_FALSE(computeSelectionScale(locked, {rig.body, rig.turret}, Vec3(0.0f),
                                       Mat3(1.0f), Vec3(1.2f, 1.2f, 1.2f), changes, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(changes.empty());
    error.clear();
    EXPECT_FALSE(computeSelectionRotate(doc.model(), {rig.body, 99999u}, rig.body,
                                        RotationMode::WorldOrigin, Vec3(0.0f, 1.0f, 0.0f),
                                        0.5f, changes, &error));
    EXPECT_FALSE(computeSelectionScale(doc.model(), {rig.body, 99999u}, Vec3(0.0f),
                                       Mat3(1.0f), Vec3(1.2f, 1.2f, 1.2f), changes, &error));
    EXPECT_FALSE(computeSelectionScale(doc.model(), {rig.body}, Vec3(0.0f), Mat3(1.0f),
                                       Vec3(1.2f, 0.0f, 1.2f), changes, &error));

    // Partial application failure: callback mutates before applyTransformChanges
    // rejects a missing/locked change; Document must restore the full snapshot.
    ASSERT_TRUE(computeSelectionMove(snapshot, {rig.body}, moveDelta, changes, &error)) << error;
    EXPECT_FALSE(doc.modify("Apply changes with missing piece", [&](Model& m) {
        m.findPiece(rig.body)->transform.position += Vec3(9.0f, 9.0f, 9.0f);
        std::vector<PieceTransformChange> local = changes;
        local.push_back({99999u, Transform{}});
        return applyTransformChanges(m, local);
    }));
    expectModelsNear(snapshot, doc.model());
    EXPECT_EQ(doc.undoDepth(), 0u);
    EXPECT_EQ(doc.redoDepth(), 1u);
    EXPECT_EQ(doc.revision(), revisionBefore);

    EXPECT_FALSE(doc.modify("Apply changes with locked piece", [&](Model& m) {
        m.findPiece(rig.turret)->locked = true;
        std::vector<PieceTransformChange> local = changes;
        local.push_back({rig.turret, m.findPiece(rig.turret)->transform});
        return applyTransformChanges(m, local);
    }));
    expectModelsNear(snapshot, doc.model());
    EXPECT_FALSE(doc.model().findPiece(rig.turret)->locked);
    EXPECT_EQ(doc.undoDepth(), 0u);
    EXPECT_EQ(doc.redoDepth(), 1u);

    // The preserved redo entry still reapplies the original pivot move.
    ASSERT_TRUE(doc.redo());
    expectModelsNear(movedState, doc.model());
    EXPECT_EQ(doc.undoDepth(), 1u);
    EXPECT_EQ(doc.redoDepth(), 0u);
}

// ---------------------------------------------------------------------------
// 4. Pivot preset tools on selections, copy/paste via world targets, vertices
// ---------------------------------------------------------------------------

TEST(EditorIntegrationTest, PivotPresetToolsSelectionCopyPasteAndVertexValidation) {
    TankRig rig = makeTankRig();
    const std::vector<PieceId> selection = {rig.body, rig.turret, rig.barrel, rig.wheel1,
                                            rig.wheel2};

    // GeometryCenter and BoundsCenter are distinct for the asymmetric meshes.
    EXPECT_GT(glm::length(pieceGeometryCenterWorld(rig.model, rig.body) -
                          pieceBoundsCenterWorld(rig.model, rig.body)),
              1e-2f);
    EXPECT_GT(glm::length(pieceGeometryCenterWorld(rig.model, rig.turret) -
                          pieceBoundsCenterWorld(rig.model, rig.turret)),
              1e-2f);

    for (PivotPreset preset :
         {PivotPreset::GeometryCenter, PivotPreset::BoundsCenter, PivotPreset::WorldOrigin,
          PivotPreset::ParentOrigin}) {
        SCOPED_TRACE("preset " + std::to_string(static_cast<int>(preset)));
        Document doc(rig.model);
        const Model before = doc.model();
        std::unordered_map<PieceId, Vec3> expectedPivots;
        for (PieceId id : selection) {
            switch (preset) {
                case PivotPreset::GeometryCenter:
                    expectedPivots[id] = pieceGeometryCenterWorld(before, id);
                    break;
                case PivotPreset::BoundsCenter:
                    expectedPivots[id] = pieceBoundsCenterWorld(before, id);
                    break;
                case PivotPreset::WorldOrigin:
                    expectedPivots[id] = Vec3(0.0f);
                    break;
                case PivotPreset::ParentOrigin:
                    expectedPivots[id] = pieceParentOriginWorld(before, id);
                    break;
            }
        }
        const std::unordered_set<PieceId> selectedSet(selection.begin(), selection.end());
        ASSERT_TRUE(doc.modify("applyPivotPresetToPieces", [&](Model& m) {
            return applyPivotPresetToPieces(m, selection, preset);
        }));
        EXPECT_EQ(doc.undoDepth(), 1u);
        const Model after = doc.model();

        for (PieceId id : selection) {
            EXPECT_VEC3_NEAR(worldPivot(after, id), expectedPivots.at(id), kPositionEps)
                << before.findPiece(id)->name;
            EXPECT_TRUE(nearQuat(after.findPiece(id)->transform.rotation,
                                 before.findPiece(id)->transform.rotation, 1e-4f));
            EXPECT_VEC3_NEAR(after.findPiece(id)->transform.scale,
                             before.findPiece(id)->transform.scale, 1e-4f);
            const auto geometryBefore = worldPositions(before, id);
            const auto geometryAfter = worldPositions(after, id);
            expectPositionsNear(geometryBefore, geometryAfter, kPositionEps);
        }
        // Every piece's world geometry stays put, including unselected children.
        for (PieceId id : preorderPieces(before)) {
            expectPositionsNear(worldPositions(before, id), worldPositions(after, id),
                                kPositionEps);
            if (selectedSet.count(id) == 0) {
                EXPECT_TRUE(nearMat4(worldMatrix(after, id), worldMatrix(before, id),
                                     kMatrixEps))
                    << before.findPiece(id)->name;
                EXPECT_VEC3_NEAR(worldPivot(after, id), worldPivot(before, id), kPositionEps)
                    << before.findPiece(id)->name;
            }
        }

        const Model afterCopy = after;
        ASSERT_TRUE(doc.undo());
        expectModelsNear(before, doc.model());
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterCopy, doc.model());
    }

    // Empty/missing pivot selections fail atomically without recording undo.
    {
        Document doc(rig.model);
        const Model snapshot = doc.model();
        EXPECT_FALSE(doc.modify("empty pivot preset", [&](Model& m) {
            return applyPivotPresetToPieces(m, {}, PivotPreset::GeometryCenter);
        }));
        expectModelsNear(snapshot, doc.model());
        EXPECT_EQ(doc.undoDepth(), 0u);
        EXPECT_FALSE(doc.modify("missing pivot preset", [&](Model& m) {
            return applyPivotPresetToPieces(m, {rig.body, 99999u}, PivotPreset::WorldOrigin);
        }));
        expectModelsNear(snapshot, doc.model());
        EXPECT_EQ(doc.undoDepth(), 0u);
    }

    // Multi movePivotsKeepGeometry keeps geometry and other pieces fixed.
    {
        Document doc(rig.model);
        const Model before = doc.model();
        const std::vector<PieceId> moveSelection = {rig.body, rig.turret, rig.wheel1,
                                                     rig.radar};
        const Vec3 delta(-0.25f, 0.3f, -0.15f);
        const auto oldPivots = allPivots(before);
        ASSERT_TRUE(doc.modify("movePivotsKeepGeometry", [&](Model& m) {
            return movePivotsKeepGeometry(m, moveSelection, delta);
        }));
        const Model after = doc.model();
        for (PieceId id : moveSelection) {
            EXPECT_VEC3_NEAR(worldPivot(after, id), oldPivots.at(id) + delta, kPositionEps)
                << before.findPiece(id)->name;
            EXPECT_TRUE(nearQuat(after.findPiece(id)->transform.rotation,
                                 before.findPiece(id)->transform.rotation, 1e-4f));
            EXPECT_VEC3_NEAR(after.findPiece(id)->transform.scale,
                             before.findPiece(id)->transform.scale, 1e-4f);
        }
        const std::unordered_set<PieceId> movedSet(moveSelection.begin(),
                                                   moveSelection.end());
        for (PieceId id : preorderPieces(before)) {
            expectPositionsNear(worldPositions(before, id), worldPositions(after, id),
                                kPositionEps);
            if (movedSet.count(id) == 0) {
                EXPECT_TRUE(nearMat4(worldMatrix(after, id), worldMatrix(before, id),
                                     kMatrixEps));
            }
        }
        const Model afterCopy = after;
        ASSERT_TRUE(doc.undo());
        expectModelsNear(before, doc.model());
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterCopy, doc.model());
    }

    // Reset Pivot after multi presets restores every selected piece's rest origin.
    {
        Document doc(rig.model);
        const Model initial = doc.model();
        const std::unordered_map<PieceId, Vec3> initialRestLocal = [&] {
            std::unordered_map<PieceId, Vec3> map;
            for (PieceId id : selection) {
                map[id] = initial.findPiece(id)->restOriginLocal;
            }
            return map;
        }();
        ASSERT_TRUE(doc.modify("preset all", [&](Model& m) {
            return applyPivotPresetToPieces(m, selection, PivotPreset::GeometryCenter);
        }));
        ASSERT_TRUE(doc.modify("reset selected pivots", [&](Model& m) {
            bool ok = true;
            for (PieceId id : selection) {
                if (!resetPivot(m, id)) ok = false;
            }
            return ok;
        }));
        const Model afterReset = doc.model();
        for (PieceId id : selection) {
            const Vec3 initialRestWorld =
                Vec3(worldMatrix(initial, id) * Vec4(initialRestLocal.at(id), 1.0f));
            EXPECT_VEC3_NEAR(worldPivot(afterReset, id), initialRestWorld, kPositionEps)
                << initial.findPiece(id)->name;
            EXPECT_VEC3_NEAR(afterReset.findPiece(id)->restOriginLocal, Vec3(0.0f),
                             kPositionEps);
            const Vec3 expectedPosition =
                Vec3(glm::inverse(parentWorldMatrix(afterReset, id)) *
                     Vec4(initialRestWorld, 1.0f));
            EXPECT_VEC3_NEAR(afterReset.findPiece(id)->transform.position, expectedPosition,
                             kPositionEps);
            EXPECT_TRUE(nearQuat(afterReset.findPiece(id)->transform.rotation,
                                 initial.findPiece(id)->transform.rotation, 1e-4f));
            EXPECT_VEC3_NEAR(afterReset.findPiece(id)->transform.scale,
                             initial.findPiece(id)->transform.scale, 1e-4f);
        }
        for (PieceId id : preorderPieces(initial)) {
            expectPositionsNear(worldPositions(initial, id), worldPositions(afterReset, id),
                                kPositionEps);
        }
        ASSERT_TRUE(doc.undo());
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterReset, doc.model());
    }

    // Copy/paste pivot semantics: paste a copied world pivot target onto two
    // pieces without moving their geometry or the source.
    {
        Document doc(rig.model);
        const Model before = doc.model();
        const PieceId source = rig.optic;
        const std::vector<PieceId> destinations = {rig.wheel2, rig.wheel3};
        const Vec3 copiedTarget = worldPivot(before, source);
        const auto destinationGeometry = [&] {
            std::unordered_map<PieceId, std::vector<Vec3>> map;
            for (PieceId id : destinations) map[id] = worldPositions(before, id);
            return map;
        }();
        ASSERT_TRUE(doc.modify("paste copied pivot target", [&](Model& m) {
            for (PieceId id : destinations) {
                if (!setWorldPivotKeepGeometry(m, id, copiedTarget)) return false;
            }
            return true;
        }));
        const Model after = doc.model();
        for (PieceId id : destinations) {
            EXPECT_VEC3_NEAR(worldPivot(after, id), copiedTarget, kPositionEps);
            expectPositionsNear(destinationGeometry.at(id), worldPositions(after, id),
                                kPositionEps);
        }
        EXPECT_VEC3_NEAR(worldPivot(after, source), copiedTarget, 1e-4f);
        for (PieceId id : preorderPieces(before)) {
            if (id == destinations[0] || id == destinations[1]) continue;
            EXPECT_TRUE(nearMat4(worldMatrix(after, id), worldMatrix(before, id),
                                 kMatrixEps))
                << before.findPiece(id)->name;
        }
        const Model afterCopy = after;
        ASSERT_TRUE(doc.undo());
        expectModelsNear(before, doc.model());
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterCopy, doc.model());
    }

    // Selected vertex index validity on a mesh piece and a marker piece.
    {
        Document doc(rig.model);
        const Model before = doc.model();
        const Piece* barrelPiece = before.findPiece(rig.barrel);
        ASSERT_NE(barrelPiece, nullptr);
        ASSERT_GE(barrelPiece->mesh.vertices.size(), 2u);
        const uint32_t validIndex =
            static_cast<uint32_t>(barrelPiece->mesh.vertices.size() - 1);
        const Vec3 expectedVertexWorld =
            Vec3(worldMatrix(before, rig.barrel) *
                 Vec4(barrelPiece->mesh.vertices[validIndex].position, 1.0f));

        const Model snapshot = doc.model();
        const uint32_t invalidIndex = static_cast<uint32_t>(barrelPiece->mesh.vertices.size());
        EXPECT_FALSE(doc.modify("invalid barrel vertex", [&](Model& m) {
            return setPivotToVertex(m, rig.barrel, invalidIndex);
        }));
        expectModelsNear(snapshot, doc.model());
        EXPECT_EQ(doc.undoDepth(), 0u);
        EXPECT_FALSE(doc.modify("marker has no vertices", [&](Model& m) {
            return setPivotToVertex(m, rig.muzzle, 0u);
        }));
        expectModelsNear(snapshot, doc.model());
        EXPECT_EQ(doc.undoDepth(), 0u);

        ASSERT_TRUE(doc.modify("setPivotToVertex", [&](Model& m) {
            return setPivotToVertex(m, rig.barrel, validIndex);
        }));
        const Model after = doc.model();
        EXPECT_VEC3_NEAR(worldPivot(after, rig.barrel), expectedVertexWorld, kPositionEps);
        expectPivotMovePreserved(before, after, rig.barrel, expectedVertexWorld);
        expectSingleUndoRedo(doc, "setPivotToVertex", before, after);
    }
}

// ---------------------------------------------------------------------------
// 5. Hierarchy workflows: reparent, duplicate, delete with undo/redo
// ---------------------------------------------------------------------------

TEST(EditorIntegrationTest, HierarchyReparentDuplicateDeleteUndoRedo) {
    // Reparent a selected parent + child into a new mount: only the top-level
    // piece moves; the child stays nested and all world transforms survive.
    {
        TankRig rig = makeTankRig();
        Model hierarchyModel = rig.model;
        const PieceId mount = addTestPiece(hierarchyModel, rig.body, "turret_mount", Mesh{},
                                           Transform{});
        Document doc(hierarchyModel);
        const Model beforeReparent = doc.model();
        const auto oldMatrices = allWorldMatrices(beforeReparent);
        const auto oldPivots = allPivots(beforeReparent);

        EXPECT_EQ(topLevelSelectedPieces(beforeReparent, {rig.barrel, rig.turret, rig.turret}),
                  (std::vector<PieceId>{rig.turret}));

        ASSERT_TRUE(doc.modify("Reparent turret and barrel", [&](Model& m) {
            return reparentPieces(m, {rig.barrel, rig.turret}, mount, true);
        }));
        EXPECT_EQ(doc.undoDepth(), 1u);
        const Model& afterReparent = doc.model();
        ASSERT_NE(afterReparent.findPiece(rig.turret), nullptr);
        ASSERT_NE(afterReparent.findPiece(rig.barrel), nullptr);
        EXPECT_EQ(afterReparent.findPiece(rig.turret)->parent, mount);
        EXPECT_EQ(afterReparent.findPiece(rig.barrel)->parent, rig.turret);
        EXPECT_EQ(afterReparent.findPiece(rig.optic)->parent, rig.turret);
        EXPECT_EQ(afterReparent.findPiece(rig.muzzle)->parent, rig.barrel);
        EXPECT_EQ(afterReparent.findPiece(rig.wheel1)->parent, rig.body);
        EXPECT_EQ(afterReparent.findPiece(rig.radar)->parent, kRootPieceId);
        ASSERT_NE(afterReparent.findPiece(mount), nullptr);
        EXPECT_TRUE(containsId(afterReparent.findPiece(mount)->children, rig.turret));
        EXPECT_FALSE(containsId(afterReparent.findPiece(mount)->children, rig.barrel));
        EXPECT_FALSE(containsId(afterReparent.findPiece(rig.body)->children, rig.turret));
        for (PieceId id : preorderPieces(beforeReparent)) {
            ASSERT_TRUE(afterReparent.findPiece(id) != nullptr);
            EXPECT_TRUE(nearMat4(worldMatrix(afterReparent, id), oldMatrices.at(id),
                                 kMatrixEps))
                << beforeReparent.findPiece(id)->name;
            EXPECT_VEC3_NEAR(worldPivot(afterReparent, id), oldPivots.at(id), kPositionEps)
                << beforeReparent.findPiece(id)->name;
        }

        const Model afterCopy = afterReparent;
        ASSERT_TRUE(doc.undo());
        expectModelsNear(beforeReparent, doc.model());
        EXPECT_EQ(doc.model().findPiece(rig.turret)->parent, rig.body);
        EXPECT_EQ(doc.model().findPiece(rig.barrel)->parent, rig.turret);
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterCopy, doc.model());
        EXPECT_EQ(doc.model().findPiece(rig.turret)->parent, mount);
        EXPECT_EQ(doc.model().findPiece(rig.barrel)->parent, rig.turret);
    }

    // duplicatePiece rejects its own subtree; topLevelSelectedPieces drives a
    // single recursive duplicate of a selected parent+child.
    {
        TankRig rig = makeTankRig();
        Document doc(rig.model);
        const Model snapshot = doc.model();
        EXPECT_FALSE(doc.modify("duplicate into descendant", [&](Model& m) {
            return duplicatePiece(m, rig.turret, true, rig.barrel, true).ok();
        }));
        expectModelsNear(snapshot, doc.model());
        EXPECT_EQ(doc.undoDepth(), 0u);
        EXPECT_FALSE(doc.modify("duplicate into self", [&](Model& m) {
            return duplicatePiece(m, rig.turret, true, rig.turret, true).ok();
        }));
        expectModelsNear(snapshot, doc.model());
        EXPECT_EQ(doc.undoDepth(), 0u);

        const Model before = doc.model();
        const std::vector<PieceId> top =
            topLevelSelectedPieces(before, {rig.barrel, rig.turret});
        ASSERT_EQ(top, (std::vector<PieceId>{rig.turret}));
        const size_t originalCount = before.pieces.size();
        const size_t subtreePieces = subtreeSize(before, rig.turret);
        ASSERT_EQ(subtreePieces, 4u);
        PieceId cloneId = kInvalidPiece;
        ASSERT_TRUE(doc.modify("Duplicate selection", [&](Model& m) {
            auto result = duplicatePiece(m, top.front(), true);
            if (!result.ok()) return false;
            cloneId = *result;
            return true;
        }));
        const Model after = doc.model();
        EXPECT_EQ(after.pieces.size(), originalCount + subtreePieces);
        const Piece* clone = after.findPiece(cloneId);
        ASSERT_NE(clone, nullptr);
        EXPECT_EQ(clone->parent, rig.body);
        EXPECT_EQ(subtreeSize(after, cloneId), subtreePieces);
        EXPECT_EQ(after.findPiece(rig.turret)->parent, rig.body);
        EXPECT_EQ(after.findPiece(rig.barrel)->parent, rig.turret);
        EXPECT_EQ(topLevelSelectedPieces(after, {rig.barrel, rig.turret}).size(), 1u);

        const Model afterCopy = after;
        ASSERT_TRUE(doc.undo());
        expectModelsNear(before, doc.model());
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterCopy, doc.model());
    }

    // Deleting a parent+child selection deepest-first inside one Document
    // modification removes the expected subtrees and restores them on undo.
    {
        TankRig rig = makeTankRig();
        Document doc(rig.model);
        const Model before = doc.model();
        const Vec3 turretPivotBefore = worldPivot(before, rig.turret);
        auto depthOf = [&](PieceId id) {
            int depth = 0;
            const Piece* piece = before.findPiece(id);
            while (piece && piece->parent != kInvalidPiece) {
                ++depth;
                piece = before.findPiece(piece->parent);
            }
            return depth;
        };
        std::vector<PieceId> ordered = {rig.body, rig.turret, rig.barrel};
        std::sort(ordered.begin(), ordered.end(), [&](PieceId a, PieceId b) {
            return depthOf(a) > depthOf(b);
        });
        ASSERT_EQ(ordered, (std::vector<PieceId>{rig.barrel, rig.turret, rig.body}));

        ASSERT_TRUE(doc.modify("Delete selected subtree", [&](Model& m) {
            for (PieceId id : ordered) {
                if (!m.findPiece(id)) continue;
                if (!removePiece(m, id)) return false;
            }
            return true;
        }));
        EXPECT_EQ(doc.undoDepth(), 1u);
        const Model afterDelete = doc.model();
        EXPECT_EQ(afterDelete.findPiece(rig.body), nullptr);
        EXPECT_EQ(afterDelete.findPiece(rig.turret), nullptr);
        EXPECT_EQ(afterDelete.findPiece(rig.barrel), nullptr);
        EXPECT_EQ(afterDelete.findPiece(rig.muzzle), nullptr);
        EXPECT_EQ(afterDelete.findPiece(rig.optic), nullptr);
        EXPECT_EQ(afterDelete.findPiece(rig.wheel1), nullptr);
        EXPECT_NE(afterDelete.findPiece(kRootPieceId), nullptr);
        EXPECT_NE(afterDelete.findPiece(rig.radar), nullptr);
        EXPECT_EQ(afterDelete.findPiece(kRootPieceId)->children,
                  (std::vector<PieceId>{rig.radar}));

        const Model afterDeleteCopy = afterDelete;
        ASSERT_TRUE(doc.undo());
        expectModelsNear(before, doc.model());
        ASSERT_NE(doc.model().findPiece(rig.turret), nullptr);
        EXPECT_VEC3_NEAR(worldPivot(doc.model(), rig.turret), turretPivotBefore, 1e-4f);
        ASSERT_TRUE(doc.redo());
        expectModelsNear(afterDeleteCopy, doc.model());
        EXPECT_EQ(doc.model().findPiece(rig.body), nullptr);
    }
}

// ---------------------------------------------------------------------------
// 6. Persistence roundtrips after pivot edits
// ---------------------------------------------------------------------------

TEST(EditorIntegrationTest, ProjectAndS3ORoundtripAfterPivotEdits) {
    TankRig rig = makeTankRig();
    Document doc(rig.model);

    ASSERT_TRUE(doc.modify("Move turret pivot", [&](Model& m) {
        return setWorldPivotKeepGeometry(
            m, rig.turret, worldPivot(m, rig.turret) + Vec3(0.45f, -0.2f, 0.3f));
    }));
    ASSERT_TRUE(doc.modify("Center barrel pivot", [&](Model& m) {
        return applyPivotPreset(m, rig.barrel, PivotPreset::GeometryCenter);
    }));
    ASSERT_TRUE(doc.modify("Move body pivot", [&](Model& m) {
        return movePivotKeepGeometry(m, rig.body, Vec3(-0.3f, 0.15f, 0.2f));
    }));
    ASSERT_TRUE(doc.modify("Set wheel pivot to vertex", [&](Model& m) {
        return setPivotToVertex(m, rig.wheel1, 3u);
    }));
    ASSERT_TRUE(doc.modify("Center radar pivot", [&](Model& m) {
        return applyPivotPreset(m, rig.radar, PivotPreset::BoundsCenter);
    }));

    const Model edited = doc.model();
    const auto validation = validateModel(edited);
    ASSERT_FALSE(hasValidationErrors(validation)) << formatValidationIssues(validation);
    const auto oldOrder = preorderPieces(edited);
    const auto oldMatrices = allWorldMatrices(edited);
    const auto oldPivots = allPivots(edited);

    // .rmodel roundtrip preserves pivots, rest origins, hierarchy and geometry.
    auto projectBytes = project::serializeProject(edited);
    ASSERT_TRUE(projectBytes.ok()) << joinDiagnostics(projectBytes.diagnostics);
    auto loadedProject = project::deserializeProject(*projectBytes);
    ASSERT_TRUE(loadedProject.ok()) << joinDiagnostics(loadedProject.diagnostics);
    expectModelsNear(edited, *loadedProject, 1e-4f);
    for (PieceId id : oldOrder) {
        ASSERT_TRUE(loadedProject->findPiece(id) != nullptr);
        EXPECT_TRUE(nearMat4(worldMatrix(*loadedProject, id), oldMatrices.at(id), 1e-4f));
        EXPECT_VEC3_NEAR(worldPivot(*loadedProject, id), oldPivots.at(id), 1e-4f);
        expectPositionsNear(worldPositions(edited, id),
                            worldPositions(*loadedProject, id), 1e-4f);
    }

    // S3O export bakes rotation/scale and writes pivots as parent-relative
    // offsets; import reconstructs hierarchy, world pivots and world geometry.
    std::vector<Diagnostic> diagnostics;
    auto s3oBytes = s3o::exportModel(edited, &diagnostics);
    ASSERT_TRUE(s3oBytes.ok()) << joinDiagnostics(diagnostics);
    EXPECT_FALSE(hasError(diagnostics));
    auto s3oImported = s3o::importModel(*s3oBytes, "tank");
    ASSERT_TRUE(s3oImported.ok()) << joinDiagnostics(s3oImported.diagnostics);
    EXPECT_FALSE(hasError(s3oImported.diagnostics));
    const Model& imported = s3oImported->model;

    const auto newOrder = preorderPieces(imported);
    ASSERT_EQ(newOrder.size(), oldOrder.size());
    std::unordered_map<PieceId, size_t> oldIndex;
    std::unordered_map<PieceId, size_t> newIndex;
    for (size_t i = 0; i < oldOrder.size(); ++i) {
        oldIndex.emplace(oldOrder[i], i);
        newIndex.emplace(newOrder[i], i);
        EXPECT_EQ(imported.findPiece(newOrder[i])->name,
                  edited.findPiece(oldOrder[i])->name)
            << "piece index " << i;
    }
    for (size_t i = 0; i < oldOrder.size(); ++i) {
        const Piece& oldPiece = *edited.findPiece(oldOrder[i]);
        const Piece& newPiece = *imported.findPiece(newOrder[i]);
        if (oldPiece.parent == kInvalidPiece) {
            EXPECT_EQ(newPiece.parent, kInvalidPiece);
        } else {
            ASSERT_TRUE(newIndex.count(newPiece.parent) == 1u);
            EXPECT_EQ(newIndex.at(newPiece.parent), oldIndex.at(oldPiece.parent))
                << oldPiece.name;
        }
        EXPECT_VEC3_NEAR(worldPivot(imported, newOrder[i]), oldPivots.at(oldOrder[i]),
                         kPositionEps)
            << oldPiece.name;
        const auto importedPositions = worldPositions(imported, newOrder[i]);
        const auto originalPositions = worldPositions(edited, oldOrder[i]);
        expectPositionsNear(originalPositions, importedPositions, kPositionEps);
        EXPECT_EQ(newPiece.mesh.indices.size(), oldPiece.mesh.indices.size())
            << oldPiece.name;
    }
}

} // namespace
} // namespace rme
