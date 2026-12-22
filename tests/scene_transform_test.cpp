#include <gtest/gtest.h>

#include "TestUtils.h"

#include "animation/Animation.h"
#include "core/Geometry.h"
#include "core/Transform.h"
#include "core/Validation.h"
#include "editor/Document.h"
#include "scene/SceneOps.h"
#include "scene/TransformOps.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

std::vector<Vec3> worldPositions(const Model& model, PieceId id) {
    std::vector<Vec3> out;
    const Piece* piece = model.findPiece(id);
    if (!piece) return out;
    const Mat4 m = worldMatrix(model, id);
    out.reserve(piece->mesh.vertices.size());
    for (const Vertex& v : piece->mesh.vertices) {
        out.push_back(Vec3(m * Vec4(v.position, 1.0f)));
    }
    return out;
}

void expectPositionsNear(const std::vector<Vec3>& a, const std::vector<Vec3>& b, float eps = 1e-3f) {
    ASSERT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        EXPECT_VEC3_NEAR(a[i], b[i], eps) << "vertex " << i;
    }
}

void expectTransformsNear(const Transform& a, const Transform& b, float eps = 1e-4f) {
    EXPECT_VEC3_NEAR(a.position, b.position, eps);
    EXPECT_TRUE(nearQuat(a.rotation, b.rotation, eps));
    EXPECT_VEC3_NEAR(a.scale, b.scale, eps);
}

void expectPieceMeshSame(const Piece& a, const Piece& b, float eps = 1e-5f) {
    ASSERT_EQ(a.mesh.vertices.size(), b.mesh.vertices.size());
    for (size_t i = 0; i < a.mesh.vertices.size(); ++i) {
        EXPECT_VEC3_NEAR(a.mesh.vertices[i].position, b.mesh.vertices[i].position, eps);
        EXPECT_VEC3_NEAR(a.mesh.vertices[i].normal, b.mesh.vertices[i].normal, eps);
        EXPECT_TRUE(nearVec2(a.mesh.vertices[i].uv, b.mesh.vertices[i].uv, eps));
    }
    EXPECT_EQ(a.mesh.indices, b.mesh.indices);
}

void expectModelsEquivalent(const Model& expected, const Model& actual) {
    ASSERT_EQ(actual.pieces.size(), expected.pieces.size());
    ASSERT_EQ(actual.materials.size(), expected.materials.size());
    ASSERT_EQ(actual.animations.size(), expected.animations.size());
    EXPECT_EQ(actual.nextPieceId, expected.nextPieceId);
    for (size_t i = 0; i < expected.pieces.size(); ++i) {
        const Piece& e = expected.pieces[i];
        const Piece& a = actual.pieces[i];
        EXPECT_EQ(a.id, e.id);
        EXPECT_EQ(a.name, e.name);
        EXPECT_EQ(a.parent, e.parent);
        EXPECT_EQ(a.children, e.children);
        EXPECT_EQ(a.material, e.material);
        EXPECT_EQ(a.visible, e.visible);
        EXPECT_EQ(a.locked, e.locked);
        EXPECT_EQ(a.marker, e.marker);
        EXPECT_EQ(static_cast<int>(a.collision.type), static_cast<int>(e.collision.type));
        EXPECT_VEC3_NEAR(a.collision.scales, e.collision.scales, 1e-5f);
        EXPECT_VEC3_NEAR(a.collision.offsets, e.collision.offsets, 1e-5f);
        expectTransformsNear(a.transform, e.transform, 1e-5f);
        expectPieceMeshSame(a, e);
    }
    for (size_t i = 0; i < expected.animations.size(); ++i) {
        const Animation& e = expected.animations[i];
        const Animation& a = actual.animations[i];
        EXPECT_EQ(a.name, e.name);
        ASSERT_EQ(a.tracks.size(), e.tracks.size());
        for (size_t t = 0; t < e.tracks.size(); ++t) {
            EXPECT_EQ(a.tracks[t].piece, e.tracks[t].piece);
            EXPECT_EQ(static_cast<int>(a.tracks[t].channel), static_cast<int>(e.tracks[t].channel));
            EXPECT_EQ(a.tracks[t].keyframes.size(), e.tracks[t].keyframes.size());
        }
    }
}

bool containsId(const std::vector<PieceId>& ids, PieceId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

// ---------------------------------------------------------------------------
// Scene operations: names, add/remove/duplicate/rename
// ---------------------------------------------------------------------------

TEST(SceneOpsTest, NormalizesAndGeneratesUniqueNames) {
    EXPECT_EQ(normalizePieceName("  Hello World  "), "hello_world");
    EXPECT_EQ(normalizePieceName(""), "piece");
    EXPECT_EQ(normalizePieceName("   \t\n "), "piece");
    EXPECT_EQ(normalizePieceName("Turret\nMain\tGun"), "turret_main_gun");
    EXPECT_EQ(normalizePieceName("A"), "a");
    EXPECT_EQ(normalizePieceName(std::string("a\0b", 3)), "ab");
    EXPECT_EQ(normalizePieceName("Stra?e!"), "stra_e_");

    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    EXPECT_EQ(uniquePieceName(model, "Piece"), "piece");
    EXPECT_EQ(uniquePieceName(model, "ROOT"), "root_2");
    EXPECT_EQ(uniquePieceName(model, "root", kRootPieceId), "root");

    auto p1 = addPiece(model, kRootPieceId, "Piece");
    ASSERT_TRUE(p1.ok());
    EXPECT_EQ(model.findPiece(*p1)->name, "piece");
    auto p2 = addPiece(model, kRootPieceId, "PIECE");
    ASSERT_TRUE(p2.ok());
    EXPECT_EQ(model.findPiece(*p2)->name, "piece_2");
    auto p3 = addPiece(model, kRootPieceId, "");
    ASSERT_TRUE(p3.ok());
    EXPECT_EQ(model.findPiece(*p3)->name, "piece_3");
    // uniquePieceName respects ignored id.
    EXPECT_EQ(uniquePieceName(model, "piece", *p1), "piece");
}

TEST(SceneOpsTest, AddMarkerRenameAndLockEnforcement) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";

    auto added = addPiece(model, kRootPieceId, "Turret Main", makeTriangleMesh(),
                          Transform{Vec3(1, 2, 3), Quat(1, 0, 0, 0), Vec3(2, 2, 2)});
    ASSERT_TRUE(added.ok()) << joinDiagnostics(added.diagnostics);
    PieceId turret = *added;
    const Piece* tp = model.findPiece(turret);
    ASSERT_NE(tp, nullptr);
    EXPECT_EQ(tp->name, "turret_main");
    EXPECT_EQ(tp->material, 0);
    EXPECT_TRUE(containsId(model.root().children, turret));
    EXPECT_EQ(model.findPiece(kInvalidPiece), nullptr);

    // Missing parent / locked parent / invalid mesh / invalid transform.
    EXPECT_FALSE(addPiece(model, 999, "x").ok());
    EXPECT_FALSE(addPiece(model, kRootPieceId, "x", makeTriangleMesh(),
                          Transform{Vec3(std::numeric_limits<float>::quiet_NaN(), 0, 0),
                                    Quat(1, 0, 0, 0), Vec3(1, 1, 1)})
                     .ok());
    Mesh badMesh = makeTriangleMesh();
    badMesh.indices[0] = 9;
    EXPECT_FALSE(addPiece(model, kRootPieceId, "x", badMesh).ok());
    model.root().locked = true;
    EXPECT_FALSE(addPiece(model, kRootPieceId, "x").ok());
    EXPECT_FALSE(addMarker(model, kRootPieceId, "m").ok());
    model.root().locked = false;

    auto marker = addMarker(model, kRootPieceId, "Muzzle Point", Vec3(0.1f, 0.2f, 0.3f));
    ASSERT_TRUE(marker.ok());
    const Piece* mp = model.findPiece(*marker);
    ASSERT_NE(mp, nullptr);
    EXPECT_TRUE(mp->marker);
    EXPECT_TRUE(mp->mesh.empty());
    EXPECT_EQ(mp->material, -1);
    EXPECT_EQ(mp->parent, kRootPieceId);
    EXPECT_VEC3_NEAR(mp->transform.position, Vec3(0.1f, 0.2f, 0.3f), 1e-6f);
    EXPECT_EQ(mp->name, "muzzle_point");
    EXPECT_FALSE(addMarker(model, kRootPieceId, "m2", Vec3(std::numeric_limits<float>::infinity(), 0, 0)).ok());

    // Rename: normalization, uniqueness, locked enforcement.
    EXPECT_TRUE(renamePiece(model, turret, "  Main Gun "));
    EXPECT_EQ(model.findPiece(turret)->name, "main_gun");
    PieceId second = *addPiece(model, kRootPieceId, "other");
    EXPECT_TRUE(renamePiece(model, second, "Main Gun"));
    EXPECT_EQ(model.findPiece(second)->name, "main_gun_2");
    EXPECT_FALSE(renamePiece(model, second, "Main Gun", false));
    EXPECT_EQ(model.findPiece(second)->name, "main_gun_2");
    EXPECT_TRUE(renamePiece(model, second, "Unique Name", false));
    EXPECT_EQ(model.findPiece(second)->name, "unique_name");
    EXPECT_FALSE(renamePiece(model, 999, "x"));
    model.findPiece(second)->locked = true;
    EXPECT_FALSE(renamePiece(model, second, "blocked"));
    EXPECT_EQ(model.findPiece(second)->name, "unique_name");

    // Visibility and locking toggles.
    EXPECT_TRUE(setPieceVisible(model, second, false));
    EXPECT_FALSE(model.findPiece(second)->visible);
    EXPECT_TRUE(setPieceVisible(model, second, true));
    EXPECT_TRUE(model.findPiece(second)->visible);
    EXPECT_FALSE(setPieceVisible(model, 999, true));
    EXPECT_TRUE(setPieceLocked(model, second, false));
    EXPECT_FALSE(model.findPiece(second)->locked);
    EXPECT_TRUE(setPieceLocked(model, second, true));
    EXPECT_TRUE(model.findPiece(second)->locked);
    EXPECT_FALSE(setPieceLocked(model, 999, true));
}

TEST(SceneOpsTest, RemovePieceRemovesSubtreeAndCleansAnimations) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    PieceId a = *addPiece(model, kRootPieceId, "a", makeTriangleMesh());
    PieceId aChild = *addPiece(model, a, "a_child", makeTriangleMesh());
    PieceId aGrand = *addPiece(model, aChild, "a_grand", makeTriangleMesh());
    PieceId b = *addPiece(model, kRootPieceId, "b", makeTriangleMesh());

    Animation anim;
    anim.name = "anim";
    anim.duration = 2.0;
    setKeyframe(anim, a, AnimationChannel::Rotation, 0.0, Vec3(0));
    setKeyframe(anim, aGrand, AnimationChannel::Position, 0.5, Vec3(0, 1, 0));
    setKeyframe(anim, b, AnimationChannel::Scale, 1.0, Vec3(2));
    model.animations.push_back(anim);

    EXPECT_FALSE(removePiece(model, kRootPieceId));
    EXPECT_FALSE(removePiece(model, kInvalidPiece));
    EXPECT_FALSE(removePiece(model, 9999));

    // Locked descendant blocks the whole removal atomically.
    model.findPiece(aGrand)->locked = true;
    Model snapshot = model;
    EXPECT_FALSE(removePiece(model, a));
    expectModelsEquivalent(snapshot, model);
    model.findPiece(aGrand)->locked = false;

    // Locked target itself also blocks removal.
    model.findPiece(a)->locked = true;
    EXPECT_FALSE(removePiece(model, a));
    model.findPiece(a)->locked = false;

    EXPECT_TRUE(removePiece(model, a));
    EXPECT_EQ(model.findPiece(a), nullptr);
    EXPECT_EQ(model.findPiece(aChild), nullptr);
    EXPECT_EQ(model.findPiece(aGrand), nullptr);
    EXPECT_NE(model.findPiece(b), nullptr);
    EXPECT_FALSE(containsId(model.root().children, a));
    EXPECT_TRUE(containsId(model.root().children, b));
    EXPECT_EQ(model.pieces.size(), 2u); // root + b
    ASSERT_EQ(model.animations.size(), 1u);
    const Animation& after = model.animations[0];
    EXPECT_EQ(findTrack(after, a, AnimationChannel::Rotation), nullptr);
    EXPECT_EQ(findTrack(after, aGrand, AnimationChannel::Position), nullptr);
    const AnimationTrack* bTrack = findTrack(after, b, AnimationChannel::Scale);
    ASSERT_NE(bTrack, nullptr);
    ASSERT_EQ(bTrack->keyframes.size(), 1u);
    EXPECT_TRUE(containsId(model.root().children, b));
}

TEST(SceneOpsTest, DuplicatePieceCopiesHierarchyAndPreservesWorld) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    Transform rootT;
    rootT.position = Vec3(1, 0, 0);
    model.root().transform = rootT;

    Transform parentAT;
    parentAT.position = Vec3(2, 1, 0);
    parentAT.rotation = fromEulerDegrees(Vec3(0, 0, 90));
    parentAT.scale = Vec3(2, 2, 2);
    PieceId parentA = addTestPiece(model, kRootPieceId, "parent_a", {}, parentAT, -1);

    Transform srcT;
    srcT.position = Vec3(0.5f, 1.0f, 0.25f);
    srcT.rotation = fromEulerDegrees(Vec3(0, 30, 0));
    srcT.scale = Vec3(1.5f, 1.5f, 1.5f);
    PieceId src = addTestPiece(model, parentA, "source", makeTriangleMesh(), srcT, 0);
    model.findPiece(src)->locked = true;
    PieceId srcChild = addTestPiece(model, src, "source_child", makeQuadMesh());
    model.findPiece(srcChild)->locked = true;

    Transform parentBT;
    parentBT.position = Vec3(-1, 2, 0);
    parentBT.rotation = fromEulerDegrees(Vec3(0, 30, 0));
    parentBT.scale = Vec3(3, 3, 3);
    PieceId parentB = addTestPiece(model, kRootPieceId, "parent_b", {}, parentBT, -1);

    const Mat4 srcWorld = worldMatrix(model, src);
    const size_t piecesBefore = model.pieces.size();

    // Recursive duplicate under a new parent preserves world transform and unlocks copies.
    auto dup = duplicatePiece(model, src, true, parentB, true);
    ASSERT_TRUE(dup.ok()) << joinDiagnostics(dup.diagnostics);
    PieceId cloneId = *dup;
    EXPECT_NE(cloneId, src);
    EXPECT_EQ(model.pieces.size(), piecesBefore + 2);
    const Piece* clone = model.findPiece(cloneId);
    ASSERT_NE(clone, nullptr);
    EXPECT_EQ(clone->name, "source_copy");
    EXPECT_EQ(clone->parent, parentB);
    EXPECT_TRUE(containsId(model.findPiece(parentB)->children, cloneId));
    EXPECT_FALSE(clone->locked);
    EXPECT_TRUE(nearMat4(worldMatrix(model, cloneId), srcWorld, 1e-3f));
    ASSERT_EQ(clone->children.size(), 1u);
    PieceId cloneChildId = clone->children[0];
    const Piece* cloneChild = model.findPiece(cloneChildId);
    ASSERT_NE(cloneChild, nullptr);
    EXPECT_EQ(cloneChild->name, "source_child_copy");
    EXPECT_EQ(cloneChild->parent, cloneId);
    EXPECT_FALSE(cloneChild->locked);
    EXPECT_TRUE(nearMat4(worldMatrix(model, cloneChildId), worldMatrix(model, srcChild), 1e-3f));
    expectPieceMeshSame(*model.findPiece(src), *clone);
    expectPieceMeshSame(*model.findPiece(srcChild), *cloneChild);
    // Original subtree untouched (still locked).
    EXPECT_TRUE(model.findPiece(src)->locked);
    EXPECT_TRUE(model.findPiece(srcChild)->locked);

    // Non-recursive duplicate as sibling.
    auto dupFlat = duplicatePiece(model, src, false);
    ASSERT_TRUE(dupFlat.ok());
    const Piece* flat = model.findPiece(*dupFlat);
    ASSERT_NE(flat, nullptr);
    EXPECT_EQ(flat->parent, parentA);
    EXPECT_TRUE(flat->children.empty());
    EXPECT_EQ(flat->name, "source_copy_2");
    EXPECT_EQ(model.pieces.size(), piecesBefore + 3);
    EXPECT_FALSE(flat->locked);

    // Error paths.
    EXPECT_FALSE(duplicatePiece(model, 999).ok());
    EXPECT_FALSE(duplicatePiece(model, kRootPieceId).ok());
    EXPECT_FALSE(duplicatePiece(model, src, true, 999).ok());
    model.findPiece(parentB)->locked = true;
    EXPECT_FALSE(duplicatePiece(model, src, false, parentB).ok());
    model.findPiece(parentB)->locked = false;
}

// ---------------------------------------------------------------------------
// Reparenting
// ---------------------------------------------------------------------------

Model makeReparentModel(PieceId& childOut, PieceId& grandOut, PieceId& parentAOut,
                        PieceId& parentBOut) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    model.root().transform.position = Vec3(1, 0, 0);

    Transform a;
    a.position = Vec3(2, 1, 0);
    a.rotation = fromEulerDegrees(Vec3(0, 0, 90));
    a.scale = Vec3(2, 2, 2);
    parentAOut = addTestPiece(model, kRootPieceId, "parent_a", {}, a, -1);

    Transform b;
    b.position = Vec3(-1, 2, 0);
    b.rotation = fromEulerDegrees(Vec3(0, 30, 0));
    b.scale = Vec3(3, 3, 3);
    parentBOut = addTestPiece(model, kRootPieceId, "parent_b", {}, b, -1);

    Transform ct;
    ct.position = Vec3(0.5f, 1.0f, 0.25f);
    ct.rotation = fromEulerDegrees(Vec3(30, 0, 0));
    ct.scale = Vec3(1, 2, 0.5f);
    childOut = addTestPiece(model, parentAOut, "child", makeTriangleMesh(), ct, 0);

    Transform gt;
    gt.position = Vec3(0, 1, 0);
    gt.rotation = fromEulerDegrees(Vec3(0, 45, 0));
    gt.scale = Vec3(2, 2, 2);
    grandOut = addTestPiece(model, childOut, "grand", makeQuadMesh(), gt, 0);
    return model;
}

TEST(SceneOpsTest, ReparentKeepWorldAndLocal) {
    PieceId child = 0, grand = 0, parentA = 0, parentB = 0;
    Model model = makeReparentModel(child, grand, parentA, parentB);

    EXPECT_TRUE(canReparentPiece(model, child, parentB));
    EXPECT_FALSE(canReparentPiece(model, child, child));
    EXPECT_FALSE(canReparentPiece(model, child, grand));
    EXPECT_FALSE(canReparentPiece(model, parentA, child));
    EXPECT_FALSE(canReparentPiece(model, kRootPieceId, parentB));
    EXPECT_FALSE(canReparentPiece(model, child, 999));
    EXPECT_FALSE(canReparentPiece(model, 999, parentB));

    const Mat4 childWorld = worldMatrix(model, child);
    const Mat4 grandWorld = worldMatrix(model, grand);

    // Keep world preserves the world matrix of the piece and its subtree.
    EXPECT_TRUE(reparentPiece(model, child, parentB, true));
    EXPECT_EQ(model.findPiece(child)->parent, parentB);
    EXPECT_FALSE(containsId(model.findPiece(parentA)->children, child));
    EXPECT_TRUE(containsId(model.findPiece(parentB)->children, child));
    EXPECT_TRUE(nearMat4(worldMatrix(model, child), childWorld, 1e-3f));
    EXPECT_TRUE(nearMat4(worldMatrix(model, grand), grandWorld, 1e-3f));
    EXPECT_EQ(model.findPiece(grand)->parent, child);

    // Same-parent reparent is a no-op success.
    const Mat4 beforeNoop = worldMatrix(model, child);
    EXPECT_TRUE(reparentPiece(model, child, parentB, true));
    EXPECT_TRUE(nearMat4(worldMatrix(model, child), beforeNoop, 1e-5f));

    // Keeping local transform preserves the local transform values.
    const Transform localBefore = model.findPiece(child)->transform;
    EXPECT_TRUE(reparentPiece(model, child, parentA, false));
    EXPECT_EQ(model.findPiece(child)->parent, parentA);
    expectTransformsNear(model.findPiece(child)->transform, localBefore);
    EXPECT_TRUE(containsId(model.findPiece(parentA)->children, child));
    EXPECT_FALSE(containsId(model.findPiece(parentB)->children, child));

    // Reject cycles without mutation.
    Model snapshot = model;
    EXPECT_FALSE(reparentPiece(model, child, child, true));
    EXPECT_FALSE(reparentPiece(model, child, grand, true));
    EXPECT_FALSE(reparentPiece(model, parentA, grand, true));
    expectModelsEquivalent(snapshot, model);

    // Lock enforcement.
    model.findPiece(child)->locked = true;
    EXPECT_FALSE(canReparentPiece(model, child, parentB));
    snapshot = model;
    EXPECT_FALSE(reparentPiece(model, child, parentB, true));
    expectModelsEquivalent(snapshot, model);
    model.findPiece(child)->locked = false;

    model.findPiece(parentB)->locked = true;
    EXPECT_FALSE(canReparentPiece(model, child, parentB));
    EXPECT_FALSE(reparentPiece(model, child, parentB, true));
    model.findPiece(parentB)->locked = false;

    model.findPiece(parentA)->locked = true;
    EXPECT_FALSE(canReparentPiece(model, child, parentB));
    EXPECT_FALSE(reparentPiece(model, child, parentB, true));
    model.findPiece(parentA)->locked = false;
    EXPECT_TRUE(canReparentPiece(model, child, parentB));
}

TEST(SceneOpsTest, ReparentFailureRollsBack) {
    PieceId child = 0, grand = 0, parentA = 0, parentB = 0;
    Model model = makeReparentModel(child, grand, parentA, parentB);

    // Singular target parent.
    model.findPiece(parentB)->transform.scale = Vec3(0.0f, 1.0f, 1.0f);
    Model snapshot = model;
    EXPECT_FALSE(reparentPiece(model, child, parentB, true));
    expectModelsEquivalent(snapshot, model);

    // Non-invertible old parent transform also fails without mutation.
    model = snapshot;
    model.findPiece(parentA)->transform.scale = Vec3(1.0f, 0.0f, 1.0f);
    snapshot = model;
    EXPECT_FALSE(reparentPiece(model, child, parentB, true));
    expectModelsEquivalent(snapshot, model);

    // Valid transforms still work after restoring.
    model = makeReparentModel(child, grand, parentA, parentB);
    EXPECT_TRUE(canReparentPiece(model, child, parentB));
    EXPECT_TRUE(reparentPiece(model, child, parentB, true));
}

// ---------------------------------------------------------------------------
// Transform operations
// ---------------------------------------------------------------------------

TEST(TransformOpsTest, SettersResetAndLocking) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    PieceId id = addTestPiece(model, kRootPieceId, "piece", makeTriangleMesh(), {}, 0);
    Piece* piece = model.findPiece(id);
    ASSERT_NE(piece, nullptr);

    EXPECT_FALSE(setPiecePosition(model, 999, Vec3(1)));
    EXPECT_TRUE(setPiecePosition(model, id, Vec3(1, 2, 3)));
    EXPECT_VEC3_NEAR(piece->transform.position, Vec3(1, 2, 3), 1e-6f);
    EXPECT_FALSE(setPiecePosition(model, id, Vec3(std::numeric_limits<float>::quiet_NaN(), 0, 0)));
    EXPECT_VEC3_NEAR(piece->transform.position, Vec3(1, 2, 3), 1e-6f);

    EXPECT_TRUE(setPieceRotationEuler(model, id, Vec3(0, 90, 0)));
    EXPECT_TRUE(nearQuat(piece->transform.rotation, fromEulerDegrees(Vec3(0, 90, 0)), 1e-4f));
    EXPECT_FALSE(isIdentityRotation(piece->transform.rotation));
    EXPECT_FALSE(setPieceRotationEuler(model, id, Vec3(0, std::numeric_limits<float>::infinity(), 0)));

    EXPECT_TRUE(setPieceScale(model, id, Vec3(2, 3, 4)));
    EXPECT_VEC3_NEAR(piece->transform.scale, Vec3(2, 3, 4), 1e-6f);
    EXPECT_FALSE(setPieceScale(model, id, Vec3(1, 0, 1)));
    EXPECT_FALSE(setPieceScale(model, id, Vec3(1, std::numeric_limits<float>::quiet_NaN(), 1)));
    EXPECT_VEC3_NEAR(piece->transform.scale, Vec3(2, 3, 4), 1e-6f);

    Transform t;
    t.position = Vec3(4, 5, 6);
    t.rotation = Quat(0, 0, 0, 2); // non-normalized but valid
    t.scale = Vec3(1, 2, 1);
    EXPECT_TRUE(setPieceTransform(model, id, t));
    EXPECT_VEC3_NEAR(piece->transform.position, Vec3(4, 5, 6), 1e-6f);
    EXPECT_NEAR(glm::length(piece->transform.rotation), 1.0f, 1e-5f);
    EXPECT_VEC3_NEAR(piece->transform.scale, Vec3(1, 2, 1), 1e-6f);
    EXPECT_TRUE(setPieceTransform(model, id, Transform{}));
    EXPECT_TRUE(isIdentityRotation(piece->transform.rotation));
    EXPECT_VEC3_NEAR(piece->transform.scale, Vec3(1), 1e-6f);
    Transform invalid;
    invalid.scale = Vec3(1, 0, 1);
    EXPECT_FALSE(setPieceTransform(model, id, invalid));
    invalid = Transform{};
    invalid.rotation = Quat(0, 0, 0, 0);
    EXPECT_FALSE(setPieceTransform(model, id, invalid));
    invalid = Transform{};
    invalid.position = Vec3(std::numeric_limits<float>::quiet_NaN(), 0, 0);
    EXPECT_FALSE(setPieceTransform(model, id, invalid));
    EXPECT_FALSE(setPieceTransform(model, 999, Transform{}));

    // Locked piece rejects every mutation.
    piece->locked = true;
    const Transform lockedBefore = piece->transform;
    EXPECT_FALSE(setPiecePosition(model, id, Vec3(9, 9, 9)));
    EXPECT_FALSE(setPieceRotationEuler(model, id, Vec3(45, 0, 0)));
    EXPECT_FALSE(setPieceScale(model, id, Vec3(5, 5, 5)));
    EXPECT_FALSE(setPieceTransform(model, id, Transform{}));
    EXPECT_FALSE(resetPieceTransform(model, id));
    expectTransformsNear(piece->transform, lockedBefore, 1e-6f);
    piece->locked = false;

    EXPECT_TRUE(resetPieceTransform(model, id));
    EXPECT_VEC3_NEAR(piece->transform.position, Vec3(0), 1e-6f);
    EXPECT_TRUE(isIdentityRotation(piece->transform.rotation));
    EXPECT_VEC3_NEAR(piece->transform.scale, Vec3(1), 1e-6f);
    EXPECT_FALSE(resetPieceTransform(model, 999));
}

TEST(TransformOpsTest, MirrorPieceGeometryFlipsWindingAndNormals) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    PieceId id = addTestPiece(model, kRootPieceId, "piece", makeTriangleMesh());
    Piece* piece = model.findPiece(id);
    ASSERT_NE(piece, nullptr);
    piece->mesh.vertices[0].normal = glm::normalize(Vec3(1, 2, 2));
    const Vec2 uvBefore = piece->mesh.vertices[1].uv;

    // Mirror across X: positions and the X component of normals flip.
    EXPECT_TRUE(mirrorPieceGeometry(model, id, Axis::X));
    EXPECT_VEC3_NEAR(piece->mesh.vertices[1].position, Vec3(-1, 0, 0), 1e-6f);
    EXPECT_VEC3_NEAR(piece->mesh.vertices[2].position, Vec3(0, 1, 0), 1e-6f);
    EXPECT_VEC3_NEAR(piece->mesh.vertices[0].normal, glm::normalize(Vec3(-1, 2, 2)), 1e-5f);
    EXPECT_EQ(piece->mesh.indices, (std::vector<uint32_t>{0, 2, 1}));
    {
        const Vec3 a = piece->mesh.vertices[0].position;
        const Vec3 b = piece->mesh.vertices[piece->mesh.indices[1]].position;
        const Vec3 c = piece->mesh.vertices[piece->mesh.indices[2]].position;
        const Vec3 geom = glm::normalize(glm::cross(b - a, c - a));
        // Reversed winding keeps the geometric normal +Z, in the same
        // hemisphere as the mirrored vertex normal.
        EXPECT_VEC3_NEAR(geom, Vec3(0, 0, 1), 1e-5f);
        EXPECT_GT(glm::dot(geom, piece->mesh.vertices[0].normal), 0.0f);
    }
    EXPECT_TRUE(nearVec2(piece->mesh.vertices[1].uv, uvBefore, 1e-6f));
    // Mirror across Z flips the Z normal component and winding again.
    EXPECT_TRUE(mirrorPieceGeometry(model, id, Axis::Z));
    const Vec3 normalAfterZ = piece->mesh.vertices[0].normal;
    EXPECT_NEAR(normalAfterZ.z, -glm::normalize(Vec3(-1, 2, 2)).z, 1e-5f);
    EXPECT_TRUE(mirrorPieceGeometry(model, id, Axis::Z));

    // Mirror Y twice returns to original winding and positions.
    EXPECT_TRUE(mirrorPieceGeometry(model, id, Axis::Y));
    EXPECT_TRUE(mirrorPieceGeometry(model, id, Axis::Y));
    EXPECT_VEC3_NEAR(piece->mesh.vertices[1].position, Vec3(-1, 0, 0), 1e-6f);
    EXPECT_EQ(piece->mesh.indices, (std::vector<uint32_t>{0, 2, 1}));

    piece->locked = true;
    Model snapshot = model;
    EXPECT_FALSE(mirrorPieceGeometry(model, id, Axis::Z));
    expectModelsEquivalent(snapshot, model);
    EXPECT_FALSE(mirrorPieceGeometry(model, 999, Axis::X));
}

TEST(TransformOpsTest, ApplyPieceTransformBakesAndPreservesSubtree) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    Transform rootT;
    rootT.position = Vec3(1, 2, 3);
    rootT.rotation = fromEulerDegrees(Vec3(0, 15, 0));
    rootT.scale = Vec3(2, 2, 2);
    model.root().transform = rootT;
    model.root().mesh = makeTriangleMesh();

    Transform aT;
    aT.position = Vec3(0.5f, -1.0f, 2.0f);
    aT.rotation = fromEulerDegrees(Vec3(0, 35, 0));
    aT.scale = Vec3(2, 2, 2);
    PieceId a = addTestPiece(model, kRootPieceId, "piece_a", makeTriangleMesh(), aT, 0);

    Transform bT;
    bT.position = Vec3(1, 0, 0);
    bT.rotation = fromEulerDegrees(Vec3(0, 0, 20));
    bT.scale = Vec3(1, 2, 1);
    PieceId b = addTestPiece(model, a, "piece_b", makeQuadMesh(), bT, 0);

    Transform cT;
    cT.position = Vec3(0, 1, 0);
    cT.scale = Vec3(2, 2, 2);
    PieceId c = addTestPiece(model, b, "piece_c", makeTriangleMesh(), cT, 0);
    (void)c;

    const auto order = preorderPieces(model);
    std::vector<std::vector<Vec3>> worldBefore;
    std::vector<Mat4> matricesBefore;
    for (PieceId id : order) {
        worldBefore.push_back(worldPositions(model, id));
        matricesBefore.push_back(worldMatrix(model, id));
    }
    const Transform posBefore = model.findPiece(a)->transform;

    // Locked child refuses baking atomically.
    model.findPiece(b)->locked = true;
    Model lockedSnapshot = model;
    auto lockedRes = applyPieceTransform(model, a);
    EXPECT_FALSE(lockedRes.ok);
    EXPECT_FALSE(lockedRes.error.empty());
    expectModelsEquivalent(lockedSnapshot, model);
    model.findPiece(b)->locked = false;
    model.findPiece(a)->locked = true;
    lockedSnapshot = model;
    EXPECT_FALSE(applyPieceTransform(model, a).ok);
    expectModelsEquivalent(lockedSnapshot, model);
    model.findPiece(a)->locked = false;

    // Apply rotation/scale of piece A.
    TransformEditResult result = applyPieceTransform(model, a);
    ASSERT_TRUE(result.ok) << result.error;
    const Piece* pa = model.findPiece(a);
    ASSERT_NE(pa, nullptr);
    EXPECT_VEC3_NEAR(pa->transform.position, posBefore.position, 1e-5f);
    EXPECT_TRUE(isIdentityRotation(pa->transform.rotation));
    EXPECT_VEC3_NEAR(pa->transform.scale, Vec3(1, 1, 1), 1e-5f);

    // World-space geometry and normals of the whole subtree are unchanged;
    // descendant world matrices stay identical while piece A's local rotation/
    // scale has been baked into its mesh.
    for (size_t i = 0; i < order.size(); ++i) {
        expectPositionsNear(worldPositions(model, order[i]), worldBefore[i], 1e-3f);
        if (order[i] != a) {
            EXPECT_TRUE(nearMat4(worldMatrix(model, order[i]), matricesBefore[i], 1e-3f))
                << "world matrix " << i;
        }
    }
    // Child local rotation/scale changed to compensate for baked parent transform.
    const Piece* pb = model.findPiece(b);
    ASSERT_NE(pb, nullptr);
    EXPECT_FALSE(isIdentityRotation(pb->transform.rotation));

    // Singular scale is rejected without changes.
    model.findPiece(a)->transform.scale = Vec3(0, 1, 1);
    Model singularSnapshot = model;
    result = applyPieceTransform(model, a);
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.error.empty());
    expectModelsEquivalent(singularSnapshot, model);
    model = singularSnapshot;

    // Missing piece / invalid mesh.
    EXPECT_FALSE(applyPieceTransform(model, 999).ok);
    model.findPiece(a)->mesh.indices[0] = 99;
    EXPECT_FALSE(applyPieceTransform(model, a).ok);
}

TEST(TransformOpsTest, ApplyNegativeScaleFlipsWinding) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    Transform t;
    t.scale = Vec3(-2, 1, 1);
    PieceId id = addTestPiece(model, kRootPieceId, "mirror", makeTriangleMesh(), t, 0);
    auto res = applyPieceTransform(model, id);
    ASSERT_TRUE(res.ok) << res.error;
    const Piece* p = model.findPiece(id);
    ASSERT_NE(p, nullptr);
    EXPECT_TRUE(isIdentityRotation(p->transform.rotation));
    EXPECT_VEC3_NEAR(p->transform.scale, Vec3(1), 1e-6f);
    EXPECT_VEC3_NEAR(p->mesh.vertices[1].position, Vec3(-2, 0, 0), 1e-5f);
    EXPECT_VEC3_NEAR(p->mesh.vertices[2].position, Vec3(0, 1, 0), 1e-5f);
    EXPECT_EQ(p->mesh.indices, (std::vector<uint32_t>{0, 2, 1}));
    const Vec3 a = p->mesh.vertices[0].position;
    const Vec3 b = p->mesh.vertices[p->mesh.indices[1]].position;
    const Vec3 c = p->mesh.vertices[p->mesh.indices[2]].position;
    const Vec3 geom = glm::normalize(glm::cross(b - a, c - a));
    EXPECT_GT(glm::dot(geom, p->mesh.vertices[0].normal), 0.99f);
}

// ---------------------------------------------------------------------------
// Pivot operations
// ---------------------------------------------------------------------------

TEST(TransformOpsTest, PivotOperationsPreserveWorldGeometry) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    Transform rootT;
    rootT.position = Vec3(1, -2, 0.5f);
    rootT.rotation = fromEulerDegrees(Vec3(0, 30, 0));
    rootT.scale = Vec3(2, 2, 2);
    model.root().transform = rootT;

    Transform pt;
    pt.position = Vec3(0.5f, 1.0f, -0.25f);
    pt.rotation = fromEulerDegrees(Vec3(10, 40, -15));
    pt.scale = Vec3(1.5f, 0.75f, 2.0f);
    PieceId id = addTestPiece(model, kRootPieceId, "piece", makeQuadMesh(2.0f, 1.0f), pt, 0);
    // Add a second child so parent origin is not the piece pivot.
    addTestPiece(model, kRootPieceId, "sibling", makeTriangleMesh(),
                 Transform{Vec3(-3, 0, 0), Quat(1, 0, 0, 0), Vec3(1)}, 0);

    Piece* piece = model.findPiece(id);
    ASSERT_NE(piece, nullptr);
    auto beforePositions = worldPositions(model, id);
    auto beforeUVs = piece->mesh.vertices;
    const Vec3 target(2.0f, -1.0f, 0.5f);

    // setWorldPivotKeepGeometry moves the world pivot while keeping geometry.
    EXPECT_TRUE(setWorldPivotKeepGeometry(model, id, target));
    EXPECT_VEC3_NEAR(worldPivot(model, id), target, 1e-3f);
    expectPositionsNear(worldPositions(model, id), beforePositions, 1e-3f);
    for (size_t i = 0; i < beforeUVs.size(); ++i) {
        EXPECT_TRUE(nearVec2(piece->mesh.vertices[i].uv, beforeUVs[i].uv, 1e-6f));
    }

    // rotation/scale preserved by pivot move.
    EXPECT_TRUE(nearQuat(piece->transform.rotation, pt.rotation, 1e-4f));
    EXPECT_VEC3_NEAR(piece->transform.scale, pt.scale, 1e-4f);

    // movePivotKeepGeometry applies a world delta.
    const Vec3 pivotBeforeMove = worldPivot(model, id);
    EXPECT_TRUE(movePivotKeepGeometry(model, id, Vec3(0.5f, -0.25f, 1.0f)));
    EXPECT_VEC3_NEAR(worldPivot(model, id), pivotBeforeMove + Vec3(0.5f, -0.25f, 1.0f), 1e-3f);
    expectPositionsNear(worldPositions(model, id), beforePositions, 1e-3f);

    // BoundsCenter preset puts the pivot at the piece's world bounds center.
    const BoundingBox lb = localBounds(piece->mesh);
    ASSERT_TRUE(lb.valid);
    const Vec3 expectedCenter = Vec3(worldMatrix(model, id) * Vec4(lb.center(), 1.0f));
    EXPECT_TRUE(applyPivotPreset(model, id, PivotPreset::BoundsCenter));
    EXPECT_VEC3_NEAR(worldPivot(model, id), expectedCenter, 1e-3f);
    expectPositionsNear(worldPositions(model, id), beforePositions, 1e-3f);

    // ParentOrigin preset.
    const Vec3 expectedParentOrigin = Vec3(parentWorldMatrix(model, id) * Vec4(0, 0, 0, 1));
    EXPECT_TRUE(applyPivotPreset(model, id, PivotPreset::ParentOrigin));
    EXPECT_VEC3_NEAR(worldPivot(model, id), expectedParentOrigin, 1e-3f);
    expectPositionsNear(worldPositions(model, id), beforePositions, 1e-3f);

    // WorldOrigin preset.
    EXPECT_TRUE(applyPivotPreset(model, id, PivotPreset::WorldOrigin));
    EXPECT_VEC3_NEAR(worldPivot(model, id), Vec3(0.0f), 1e-3f);
    expectPositionsNear(worldPositions(model, id), beforePositions, 1e-3f);

    // Errors and lock enforcement.
    EXPECT_FALSE(setWorldPivotKeepGeometry(model, 999, Vec3(0)));
    EXPECT_FALSE(setWorldPivotKeepGeometry(model, id, Vec3(std::numeric_limits<float>::quiet_NaN(), 0, 0)));
    EXPECT_FALSE(movePivotKeepGeometry(model, id, Vec3(0, std::numeric_limits<float>::infinity(), 0)));
    EXPECT_FALSE(movePivotKeepGeometry(model, 999, Vec3(0)));
    EXPECT_FALSE(applyPivotPreset(model, 999, PivotPreset::WorldOrigin));
    piece->locked = true;
    Model snapshot = model;
    EXPECT_FALSE(setWorldPivotKeepGeometry(model, id, Vec3(5, 5, 5)));
    EXPECT_FALSE(movePivotKeepGeometry(model, id, Vec3(1, 1, 1)));
    EXPECT_FALSE(applyPivotPreset(model, id, PivotPreset::BoundsCenter));
    expectModelsEquivalent(snapshot, model);
    piece->locked = false;

    // Singular parent cannot be inverted.
    model.findPiece(kRootPieceId)->transform.scale = Vec3(0, 1, 1);
    snapshot = model;
    EXPECT_FALSE(setWorldPivotKeepGeometry(model, id, Vec3(1, 1, 1)));
    expectModelsEquivalent(snapshot, model);
}

// ---------------------------------------------------------------------------
// Merge / split
// ---------------------------------------------------------------------------

TEST(SceneOpsTest, MergePiecesPreservesGeometryAndReparentsChildren) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";

    Transform cT;
    cT.position = Vec3(0, 0, 1);
    cT.rotation = fromEulerDegrees(Vec3(0, 25, 0));
    cT.scale = Vec3(2, 2, 2);
    PieceId targetParent = addTestPiece(model, kRootPieceId, "target_parent", {}, cT, -1);

    Transform aT;
    aT.position = Vec3(1, 2, 0);
    aT.rotation = fromEulerDegrees(Vec3(0, 0, 40));
    aT.scale = Vec3(2, 2, 2);
    PieceId sourceA = addTestPiece(model, kRootPieceId, "source_a", makeTriangleMesh(), aT, 0);
    Piece* pa = model.findPiece(sourceA);
    pa->collision.type = CollisionType::Box;
    pa->collision.scales = Vec3(1, 2, 3);
    pa->collision.offsets = Vec3(0.1f, 0.2f, 0.3f);
    pa->visible = false; // merged piece becomes visible, geometry still merged

    Transform moveAChildT;
    moveAChildT.position = Vec3(0.5f, 0, 0.25f);
    moveAChildT.rotation = fromEulerDegrees(Vec3(10, 0, 20));
    moveAChildT.scale = Vec3(1, 2, 3);
    PieceId childA = addTestPiece(model, sourceA, "child_a", makeQuadMesh(), moveAChildT, 1);

    Transform bT;
    bT.position = Vec3(-1, 0.5f, 2);
    bT.rotation = fromEulerDegrees(Vec3(90, 0, 0));
    bT.scale = Vec3(1.5f, 1.5f, 1.5f);
    PieceId sourceB = addTestPiece(model, targetParent, "source_b", makeQuadMesh(), bT, 0);
    PieceId childB = addTestPiece(model, sourceB, "child_b", makeTriangleMesh(),
                                  Transform{Vec3(0, 1, 0), Quat(1, 0, 0, 0), Vec3(2)}, 0);

    Animation anim;
    anim.name = "anim";
    anim.duration = 2.0;
    setKeyframe(anim, sourceA, AnimationChannel::Rotation, 0.0, Vec3(0));
    setKeyframe(anim, sourceB, AnimationChannel::Position, 0.0, Vec3(0));
    setKeyframe(anim, childA, AnimationChannel::Scale, 1.0, Vec3(2));
    model.animations.push_back(anim);

    const Mat4 targetWorld = worldMatrix(model, targetParent);
    const Mat4 targetInv = glm::inverse(targetWorld);
    const Mat4 childAWorld = worldMatrix(model, childA);
    const Mat4 childBWorld = worldMatrix(model, childB);

    struct ExpectedVertex {
        Vec3 position;
        Vec3 normal;
        Vec2 uv;
    };
    auto collectExpected = [&](PieceId sourceId) {
        std::vector<ExpectedVertex> out;
        const Piece* src = model.findPiece(sourceId);
        const Mat4 toTarget = targetInv * worldMatrix(model, sourceId);
        const Mat3 linear(toTarget);
        const Mat3 normalMatrix = glm::transpose(glm::inverse(linear));
        for (const Vertex& v : src->mesh.vertices) {
            ExpectedVertex ev;
            ev.position = Vec3(toTarget * Vec4(v.position, 1.0f));
            ev.normal = glm::normalize(normalMatrix * v.normal);
            ev.uv = v.uv;
            out.push_back(ev);
        }
        return out;
    };
    std::vector<ExpectedVertex> expectedVertices;
    {
        auto aVerts = collectExpected(sourceA);
        expectedVertices.insert(expectedVertices.end(), aVerts.begin(), aVerts.end());
        auto bVerts = collectExpected(sourceB);
        expectedVertices.insert(expectedVertices.end(), bVerts.begin(), bVerts.end());
    }

    auto mergedRes = mergePieces(model, {sourceA, sourceB}, targetParent, "merged_custom");
    ASSERT_TRUE(mergedRes.ok()) << joinDiagnostics(mergedRes.diagnostics);
    const PieceId mergedId = *mergedRes;

    EXPECT_EQ(model.findPiece(sourceA), nullptr);
    EXPECT_EQ(model.findPiece(sourceB), nullptr);
    const Piece* merged = model.findPiece(mergedId);
    ASSERT_NE(merged, nullptr);
    EXPECT_EQ(merged->name, "merged_custom");
    EXPECT_EQ(merged->parent, targetParent);
    EXPECT_EQ(merged->material, 0);
    EXPECT_TRUE(containsId(model.findPiece(targetParent)->children, mergedId));
    EXPECT_FALSE(containsId(model.root().children, sourceA));
    EXPECT_FALSE(containsId(model.findPiece(targetParent)->children, sourceB));
    EXPECT_TRUE(merged->children.empty());
    EXPECT_TRUE(merged->visible);
    EXPECT_FALSE(merged->locked);
    EXPECT_EQ(merged->mesh.triangleCount(), 3u);
    EXPECT_EQ(merged->mesh.vertices.size(), 7u);
    EXPECT_EQ(merged->collision.type, CollisionType::Box);
    EXPECT_VEC3_NEAR(merged->collision.scales, Vec3(1, 2, 3), 1e-6f);
    EXPECT_VEC3_NEAR(merged->collision.offsets, Vec3(0.1f, 0.2f, 0.3f), 1e-6f);
    EXPECT_TRUE(isIdentityRotation(merged->transform.rotation));
    EXPECT_VEC3_NEAR(merged->transform.scale, Vec3(1), 1e-6f);
    EXPECT_VEC3_NEAR(merged->transform.position, Vec3(0), 1e-6f);
    EXPECT_GT(model.nextPieceId, mergedId);

    // Children were reparented to targetParent with preserved world transforms.
    const Piece* newChildA = model.findPiece(childA);
    ASSERT_NE(newChildA, nullptr);
    EXPECT_EQ(newChildA->parent, targetParent);
    EXPECT_TRUE(containsId(model.findPiece(targetParent)->children, childA));
    EXPECT_TRUE(nearMat4(worldMatrix(model, childA), childAWorld, 1e-3f));
    const Piece* newChildB = model.findPiece(childB);
    ASSERT_NE(newChildB, nullptr);
    EXPECT_EQ(newChildB->parent, targetParent);
    EXPECT_TRUE(containsId(model.findPiece(targetParent)->children, childB));
    EXPECT_TRUE(nearMat4(worldMatrix(model, childB), childBWorld, 1e-3f));

    // Positions, normals and UVs in target-parent space are preserved.
    ASSERT_EQ(merged->mesh.vertices.size(), expectedVertices.size());
    ASSERT_EQ(expectedVertices.size(), 7u);
    std::vector<bool> matched(expectedVertices.size(), false);
    for (const Vertex& mv : merged->mesh.vertices) {
        EXPECT_NEAR(glm::length(mv.normal), 1.0f, 1e-4f);
        bool found = false;
        for (size_t i = 0; i < expectedVertices.size(); ++i) {
            if (matched[i]) continue;
            if (nearVec3(mv.position, expectedVertices[i].position, 1e-3f) &&
                nearVec2(mv.uv, expectedVertices[i].uv, 1e-5f)) {
                matched[i] = true;
                EXPECT_VEC3_NEAR(mv.normal, expectedVertices[i].normal, 1e-3f);
                found = true;
                break;
            }
        }
        EXPECT_TRUE(found) << "merged vertex at (" << mv.position.x << ", " << mv.position.y
                           << ", " << mv.position.z << ") does not match any source vertex";
    }
    for (bool m : matched) EXPECT_TRUE(m);

    // All merged triangles are valid and non-degenerate with positive area.
    ASSERT_EQ(merged->mesh.indices.size(), 9u);
    double mergedArea = 0.0;
    for (size_t t = 0; t + 2 < merged->mesh.indices.size(); t += 3) {
        const uint32_t ia = merged->mesh.indices[t];
        const uint32_t ib = merged->mesh.indices[t + 1];
        const uint32_t ic = merged->mesh.indices[t + 2];
        ASSERT_LT(ia, merged->mesh.vertices.size());
        ASSERT_LT(ib, merged->mesh.vertices.size());
        ASSERT_LT(ic, merged->mesh.vertices.size());
        const Vec3& a = merged->mesh.vertices[ia].position;
        const Vec3& b = merged->mesh.vertices[ib].position;
        const Vec3& c = merged->mesh.vertices[ic].position;
        const float area = glm::length(glm::cross(b - a, c - a));
        EXPECT_GT(area, 1e-5f);
        mergedArea += 0.5 * static_cast<double>(area);
    }
    EXPECT_GT(mergedArea, 0.0);

    const BoundingBox mergedBounds = localBounds(merged->mesh);
    ASSERT_TRUE(mergedBounds.valid);
    BoundingBox expectedBounds;
    for (const ExpectedVertex& ev : expectedVertices) expectedBounds.expand(ev.position);
    EXPECT_VEC3_NEAR(mergedBounds.min, expectedBounds.min, 1e-3f);
    EXPECT_VEC3_NEAR(mergedBounds.max, expectedBounds.max, 1e-3f);

    // Animations referencing removed sources are cleaned; surviving child track remains.
    ASSERT_EQ(model.animations.size(), 1u);
    const Animation& afterAnim = model.animations[0];
    EXPECT_EQ(findTrack(afterAnim, sourceA, AnimationChannel::Rotation), nullptr);
    EXPECT_EQ(findTrack(afterAnim, sourceB, AnimationChannel::Position), nullptr);
    EXPECT_NE(findTrack(afterAnim, childA, AnimationChannel::Scale), nullptr);
}

Model makeMergeErrorModel() {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    PieceId a = addTestPiece(model, kRootPieceId, "a", makeTriangleMesh(), {}, 0);
    PieceId b = addTestPiece(model, kRootPieceId, "b", makeTriangleMesh(), {}, 0);
    addTestPiece(model, a, "a_child", makeQuadMesh(), {}, 0);
    (void)b;
    return model;
}

TEST(SceneOpsTest, MergePiecesRejectsInvalidAndIsTransactional) {
    auto expectMergeFails = [](Model& model, const std::vector<PieceId>& ids, PieceId parent,
                               const std::string& what) {
        SCOPED_TRACE(what);
        const Model snapshot = model;
        auto r = mergePieces(model, ids, parent);
        EXPECT_FALSE(r.ok());
        EXPECT_TRUE(hasError(r.diagnostics));
        expectModelsEquivalent(snapshot, model);
    };

    {
        Model m = makeMergeErrorModel();
        expectMergeFails(m, {}, kInvalidPiece, "empty id list");
        expectMergeFails(m, {999}, kInvalidPiece, "missing id");
        expectMergeFails(m, {kRootPieceId, 2}, kInvalidPiece, "root in merge list");
    }
    {
        Model m = makeMergeErrorModel();
        // Material mismatch.
        PieceId b = 3;
        m.findPiece(b)->material = 1;
        m.materials.push_back(Material{});
        m.materials[1].name = "other";
        expectMergeFails(m, {2, b}, kInvalidPiece, "material mismatch");
    }
    {
        Model m = makeMergeErrorModel();
        // Ancestor/descendant.
        expectMergeFails(m, {2, 4}, kInvalidPiece, "ancestor and descendant");
    }
    {
        Model m = makeMergeErrorModel();
        // Locked source.
        m.findPiece(2)->locked = true;
        expectMergeFails(m, {2, 3}, kInvalidPiece, "locked source");
        m.findPiece(2)->locked = false;
        // Locked moving child.
        m.findPiece(4)->locked = true;
        expectMergeFails(m, {2, 3}, kInvalidPiece, "locked child of source");
        m.findPiece(4)->locked = false;
        // Target parent is one of the sources.
        expectMergeFails(m, {2, 3}, 2, "target parent is a source");
        // Target parent is descendant of source.
        expectMergeFails(m, {2, 3}, 4, "target parent is descendant of source");
        // Missing target parent.
        expectMergeFails(m, {2, 3}, 999, "target parent missing");
    }
    {
        Model m = makeMergeErrorModel();
        // Root is a locked target parent -> fails.
        m.root().locked = true;
        expectMergeFails(m, {2, 3}, kInvalidPiece, "locked target parent");
        m.root().locked = false;
        // Singular target parent transform -> transactional failure.
        m.root().transform.scale = Vec3(0, 1, 1);
        expectMergeFails(m, {2, 3}, kInvalidPiece, "singular target parent");
    }
    {
        Model m = makeMergeErrorModel();
        // Locked target parent itself (non-root).
        PieceId parent = addTestPiece(m, kRootPieceId, "locked_parent", {}, {}, -1);
        m.findPiece(parent)->locked = true;
        expectMergeFails(m, {2, 3}, parent, "locked non-root target parent");
    }
    {
        // Valid merge into a different non-singular parent still succeeds.
        Model m = makeMergeErrorModel();
        PieceId parent = addTestPiece(m, kRootPieceId, "parent", {}, {}, -1);
        auto r = mergePieces(m, {2, 3}, parent, "ok_merge");
        ASSERT_TRUE(r.ok()) << joinDiagnostics(r.diagnostics);
        EXPECT_EQ(m.findPiece(*r)->parent, parent);
    }
    {
        // Default targetParent is the parent of the first source piece; world
        // geometry of the merged result is preserved.
        Model m = Model::makeDefault("default_parent");
        Transform ta;
        ta.position = Vec3(1, 0, 0);
        PieceId a = addTestPiece(m, kRootPieceId, "a", makeTriangleMesh(), ta, 0);
        Transform tb;
        tb.position = Vec3(0, 2, 0);
        tb.rotation = fromEulerDegrees(Vec3(0, 0, 90));
        PieceId b = addTestPiece(m, kRootPieceId, "b", makeTriangleMesh(), tb, 0);
        std::vector<Vec3> worldBefore = worldPositions(m, a);
        auto bWorld = worldPositions(m, b);
        worldBefore.insert(worldBefore.end(), bWorld.begin(), bWorld.end());
        EXPECT_TRUE(reparentPiece(m, a, kRootPieceId, true)); // no-op sanity
        auto r = mergePieces(m, {a, b});
        ASSERT_TRUE(r.ok()) << joinDiagnostics(r.diagnostics);
        const Piece* merged = m.findPiece(*r);
        ASSERT_NE(merged, nullptr);
        EXPECT_EQ(merged->parent, kRootPieceId);
        EXPECT_EQ(merged->mesh.triangleCount(), 2u);
        ASSERT_EQ(merged->mesh.vertices.size(), 6u);
        const Mat4 mergedWorld = worldMatrix(m, *r);
        for (const Vec3& expected : worldBefore) {
            bool found = false;
            for (const Vertex& v : merged->mesh.vertices) {
                const Vec3 worldPos = Vec3(mergedWorld * Vec4(v.position, 1.0f));
                if (nearVec3(worldPos, expected, 1e-3f)) found = true;
            }
            EXPECT_TRUE(found);
        }
    }
}

Mesh makeDisconnectedMesh(int components) {
    Mesh mesh;
    for (int c = 0; c < components; ++c) {
        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        const float x = static_cast<float>(c) * 2.0f;
        mesh.vertices.push_back(makeVertex({x, 0, 0}, {0, 0, 1}, {0, 0}));
        mesh.vertices.push_back(makeVertex({x + 1, 0, 0}, {0, 0, 1}, {1, 0}));
        mesh.vertices.push_back(makeVertex({x, 1, 0}, {0, 0, 1}, {0, 1}));
        mesh.indices.push_back(base + 0);
        mesh.indices.push_back(base + 1);
        mesh.indices.push_back(base + 2);
    }
    return mesh;
}

TEST(SceneOpsTest, SplitPieceByLooseParts) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";

    Transform rt;
    rt.position = Vec3(1, 0, 0);
    model.root().transform = rt;

    Transform pt;
    pt.position = Vec3(0.5f, 0, 0);
    pt.rotation = fromEulerDegrees(Vec3(0, 0, 20));
    pt.scale = Vec3(1.5f, 1.0f, 2.0f);
    PieceId piece = addTestPiece(model, kRootPieceId, "parts", makeDisconnectedMesh(3), pt, 0);
    Piece* p = model.findPiece(piece);
    ASSERT_NE(p, nullptr);
    p->collision.type = CollisionType::Sphere;
    p->collision.scales = Vec3(1, 2, 3);
    p->visible = false;

    const Transform originalT = p->transform;
    const Mesh originalMesh = p->mesh;
    const size_t piecesBefore = model.pieces.size();

    auto res = splitPieceByLooseParts(model, piece);
    ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
    const std::vector<PieceId> newIds = *res;
    ASSERT_EQ(newIds.size(), 2u); // 3 components -> original + 2 new
    EXPECT_EQ(model.pieces.size(), piecesBefore + 2);
    EXPECT_EQ(model.findPiece(piece)->mesh.triangleCount(), 1u);
    EXPECT_TRUE(containsId(model.findPiece(kRootPieceId)->children, piece));
    // New pieces appear in parent children right after the original, in order.
    const auto& rootChildren = model.findPiece(kRootPieceId)->children;
    auto it = std::find(rootChildren.begin(), rootChildren.end(), piece);
    ASSERT_NE(it, rootChildren.end());
    ASSERT_GE(static_cast<size_t>(rootChildren.end() - it), 3);
    EXPECT_EQ(*(it + 1), newIds[0]);
    EXPECT_EQ(*(it + 2), newIds[1]);

    std::vector<size_t> componentTris = {1, 1, 1};
    size_t totalTris = 0;
    std::vector<PieceId> allPieces = {piece, newIds[0], newIds[1]};
    for (size_t i = 0; i < allPieces.size(); ++i) {
        const Piece* np = model.findPiece(allPieces[i]);
        ASSERT_NE(np, nullptr);
        EXPECT_EQ(np->parent, kRootPieceId);
        EXPECT_EQ(np->material, 0);
        EXPECT_EQ(np->visible, false);
        EXPECT_EQ(np->collision.type, CollisionType::Sphere);
        EXPECT_VEC3_NEAR(np->collision.scales, Vec3(1, 2, 3), 1e-6f);
        expectTransformsNear(np->transform, originalT, 1e-5f);
        EXPECT_FALSE(np->locked);
        EXPECT_FALSE(np->marker);
        EXPECT_FALSE(np->name.empty());
        if (i == 0) {
            EXPECT_EQ(np->name, "parts");
        } else {
            EXPECT_NE(np->name, "parts");
        }
        EXPECT_EQ(np->mesh.triangleCount(), componentTris[i]);
        totalTris += np->mesh.triangleCount();

        // Every mesh index valid, UVs/positions preserved from source vertices
        // (transforms copied, so local vertices are preserved).
        for (uint32_t idx : np->mesh.indices) {
            ASSERT_LT(idx, np->mesh.vertices.size());
        }
        for (const Vertex& v : np->mesh.vertices) {
            const bool found = std::any_of(originalMesh.vertices.begin(), originalMesh.vertices.end(),
                                           [&](const Vertex& ov) {
                                               return nearVec3(ov.position, v.position, 1e-6f) &&
                                                      nearVec2(ov.uv, v.uv, 1e-6f);
                                           });
            EXPECT_TRUE(found) << "vertex not found in original mesh";
        }
    }
    EXPECT_EQ(totalTris, originalMesh.triangleCount());
    EXPECT_EQ(model.findPiece(piece)->name, "parts");
}

TEST(SceneOpsTest, SplitPieceRejectsErrors) {
    Model model = Model::makeDefault("unit");
    model.root().name = "root";
    model.root().mesh = makeDisconnectedMesh(2);
    EXPECT_FALSE(splitPieceByLooseParts(model, kRootPieceId).ok()); // root refused

    PieceId connected = addTestPiece(model, kRootPieceId, "connected", makeTriangleMesh());
    auto r = splitPieceByLooseParts(model, connected);
    EXPECT_FALSE(r.ok());
    EXPECT_TRUE(hasError(r.diagnostics));

    PieceId empty = addTestPiece(model, kRootPieceId, "empty_marker", {}, {}, -1, true);
    EXPECT_FALSE(splitPieceByLooseParts(model, empty).ok());
    EXPECT_FALSE(splitPieceByLooseParts(model, 999).ok());

    PieceId locked = addTestPiece(model, kRootPieceId, "locked", makeDisconnectedMesh(2));
    model.findPiece(locked)->locked = true;
    Model snapshot = model;
    EXPECT_FALSE(splitPieceByLooseParts(model, locked).ok());
    expectModelsEquivalent(snapshot, model);

    PieceId child = addTestPiece(model, locked, "child", makeDisconnectedMesh(2));
    model.findPiece(locked)->locked = false;
    model.findPiece(locked)->children.push_back(child);
    model.findPiece(child)->parent = locked;
    model.findPiece(locked)->locked = true; // locked parent
    snapshot = model;
    EXPECT_FALSE(splitPieceByLooseParts(model, child).ok());
    expectModelsEquivalent(snapshot, model);
    model.findPiece(locked)->locked = false;

    // Invalid mesh.
    PieceId badMesh = addTestPiece(model, kRootPieceId, "bad", makeDisconnectedMesh(2));
    model.findPiece(badMesh)->mesh.indices[0] = 999;
    snapshot = model;
    EXPECT_FALSE(splitPieceByLooseParts(model, badMesh).ok());
    expectModelsEquivalent(snapshot, model);
}

// ---------------------------------------------------------------------------
// Document
// ---------------------------------------------------------------------------

TEST(DocumentTest, UndoRedoModifyRollbackDirtyListeners) {
    Document doc(Model::makeDefault("initial"));
    EXPECT_EQ(doc.model().name, "initial");
    EXPECT_FALSE(doc.canUndo());
    EXPECT_FALSE(doc.canRedo());
    EXPECT_FALSE(doc.dirty());
    const uint64_t rev0 = doc.revision();

    int listenerCalls = 0;
    const int id1 = doc.addListener([&] { ++listenerCalls; });
    const int id2 = doc.addListener([&] { ++listenerCalls; });
    (void)id2;

    // Successful modify.
    EXPECT_TRUE(doc.modify("rename", [](Model& m) {
        m.name = "renamed";
        return true;
    }));
    EXPECT_EQ(doc.model().name, "renamed");
    EXPECT_EQ(doc.revision(), rev0 + 1);
    EXPECT_TRUE(doc.dirty());
    EXPECT_EQ(listenerCalls, 2);
    EXPECT_TRUE(doc.canUndo());
    EXPECT_EQ(doc.undoDepth(), 1u);
    EXPECT_EQ(doc.undoLabel(), "rename");

    // Returning false rolls back mutations, records nothing, notifies nobody.
    EXPECT_FALSE(doc.modify("noop", [](Model& m) {
        m.name = "should_rollback";
        return false;
    }));
    EXPECT_EQ(doc.model().name, "renamed");
    EXPECT_EQ(doc.revision(), rev0 + 1);
    EXPECT_EQ(listenerCalls, 2);
    EXPECT_EQ(doc.undoDepth(), 1u);
    EXPECT_EQ(doc.undoLabel(), "rename");

    // Throwing modify restores state and rethrows without recording.
    EXPECT_THROW(doc.modify("throw", [](Model& m) -> bool {
        m.name = "throw_stick";
        throw std::runtime_error("boom");
    }), std::runtime_error);
    EXPECT_EQ(doc.model().name, "renamed");
    EXPECT_EQ(doc.revision(), rev0 + 1);
    EXPECT_EQ(listenerCalls, 2);
    EXPECT_EQ(doc.undoDepth(), 1u);

    // Add a piece as a second edit.
    EXPECT_TRUE(doc.modify("add_piece", [](Model& m) {
        auto r = addPiece(m, kRootPieceId, "child", makeTriangleMesh());
        return r.ok();
    }));
    EXPECT_EQ(doc.model().pieces.size(), 2u);
    EXPECT_EQ(doc.revision(), rev0 + 2);
    EXPECT_EQ(doc.undoDepth(), 2u);
    EXPECT_EQ(doc.undoLabel(), "add_piece");
    EXPECT_EQ(listenerCalls, 4);

    // Undo / redo labels and state.
    EXPECT_TRUE(doc.undo());
    EXPECT_EQ(doc.model().pieces.size(), 1u);
    EXPECT_EQ(doc.model().name, "renamed");
    EXPECT_EQ(doc.revision(), rev0 + 3);
    EXPECT_EQ(doc.undoDepth(), 1u);
    EXPECT_EQ(doc.redoDepth(), 1u);
    EXPECT_EQ(doc.undoLabel(), "rename");
    EXPECT_EQ(doc.redoLabel(), "add_piece");
    EXPECT_TRUE(doc.canRedo());
    EXPECT_TRUE(doc.canUndo());
    EXPECT_EQ(listenerCalls, 6);
    EXPECT_TRUE(doc.dirty());

    EXPECT_TRUE(doc.redo());
    EXPECT_EQ(doc.model().pieces.size(), 2u);
    EXPECT_EQ(doc.model().name, "renamed");
    EXPECT_EQ(doc.revision(), rev0 + 4);
    EXPECT_EQ(doc.undoDepth(), 2u);
    EXPECT_EQ(doc.redoDepth(), 0u);
    EXPECT_FALSE(doc.canRedo());
    EXPECT_EQ(listenerCalls, 8);

    // Undo back to the rename state, then a new edit clears the redo stack.
    EXPECT_TRUE(doc.undo());
    EXPECT_EQ(doc.model().pieces.size(), 1u);
    EXPECT_EQ(doc.undoDepth(), 1u);
    EXPECT_TRUE(doc.canRedo());
    EXPECT_TRUE(doc.modify("third", [](Model& m) {
        m.name = "third";
        return true;
    }));
    EXPECT_FALSE(doc.canRedo());
    EXPECT_EQ(doc.redoDepth(), 0u);
    EXPECT_EQ(doc.undoDepth(), 2u);
    EXPECT_EQ(doc.model().name, "third");
    EXPECT_EQ(doc.undoLabel(), "third");
    EXPECT_EQ(listenerCalls, 12); // 2 (rename) + 2 (add) + 2 (undo) + 2 (redo) + 2 (undo) + 2 (third)

    // Undo until empty and redo when empty.
    EXPECT_TRUE(doc.undo());
    EXPECT_TRUE(doc.undo());
    EXPECT_FALSE(doc.canUndo());
    EXPECT_FALSE(doc.undo());
    EXPECT_EQ(doc.model().name, "initial");
    EXPECT_TRUE(doc.redo());
    EXPECT_TRUE(doc.redo());
    EXPECT_FALSE(doc.canRedo());
    EXPECT_FALSE(doc.redo());
    EXPECT_EQ(doc.model().name, "third");

    // Listener removal: removing one listener leaves the other active.
    doc.removeListener(id1);
    const int before = listenerCalls;
    EXPECT_TRUE(doc.modify("listener_check", [](Model& m) {
        m.name = "listener_check";
        return true;
    }));
    EXPECT_EQ(listenerCalls, before + 1);
    doc.removeListener(id2);
    EXPECT_TRUE(doc.modify("listener_check2", [](Model& m) {
        m.name = "listener_check2";
        return true;
    }));
    EXPECT_EQ(listenerCalls, before + 1);
    doc.removeListener(9999); // safe no-op
}

TEST(DocumentTest, LoadReplaceClearHistoryAndMarkSaved) {
    Document doc(Model::makeDefault("first"));
    int calls = 0;
    const int listener = doc.addListener([&] { ++calls; });
    doc.modify("set", [](Model& m) {
        m.name = "modified";
        return true;
    });
    ASSERT_EQ(calls, 1);
    ASSERT_TRUE(doc.canUndo());

    // Load clears history, sets path, not dirty, notifies listener.
    doc.load(Model::makeDefault("loaded"), "/tmp/some/project.rmodel");
    EXPECT_EQ(doc.model().name, "loaded");
    EXPECT_EQ(doc.projectPath(), "/tmp/some/project.rmodel");
    EXPECT_FALSE(doc.canUndo());
    EXPECT_FALSE(doc.canRedo());
    EXPECT_FALSE(doc.dirty());
    EXPECT_EQ(calls, 2);

    // markSaved / markDirty / setProjectPath.
    doc.markDirty(true);
    EXPECT_TRUE(doc.dirty());
    doc.markSaved();
    EXPECT_FALSE(doc.dirty());
    doc.setProjectPath("/tmp/other.rmodel");
    EXPECT_EQ(doc.projectPath(), "/tmp/other.rmodel");

    // replaceModel is one undoable change.
    ASSERT_TRUE(doc.modify("add_before_replace", [](Model& m) {
        return addPiece(m, kRootPieceId, "x", makeTriangleMesh()).ok();
    }));
    Model replacement = doc.model();
    replacement.name = "replaced";
    EXPECT_TRUE(doc.replaceModel(replacement, "replace model"));
    EXPECT_EQ(doc.model().name, "replaced");
    EXPECT_TRUE(doc.canUndo());
    EXPECT_EQ(doc.undoLabel(), "replace model");
    EXPECT_TRUE(doc.undo());
    EXPECT_EQ(doc.model().name, "loaded");
    EXPECT_TRUE(doc.canRedo());
    EXPECT_EQ(doc.redoLabel(), "replace model");
    EXPECT_TRUE(doc.redo());
    EXPECT_EQ(doc.model().name, "replaced");

    // clearHistory.
    doc.clearHistory();
    EXPECT_FALSE(doc.canUndo());
    EXPECT_FALSE(doc.canRedo());
    EXPECT_FALSE(doc.undo());
    EXPECT_FALSE(doc.redo());

    // removeListener.
    doc.removeListener(listener);
    const int before = calls;
    doc.modify("after_remove", [](Model& m) {
        m.name = "after";
        return true;
    });
    EXPECT_EQ(calls, before);
    doc.removeListener(9999); // safe no-op
}

TEST(DocumentTest, LargeHistoryCapSanity) {
    Document doc(Model::makeDefault("history"));
    const int listener = doc.addListener([] {});
    (void)listener;
    constexpr int kEdits = 240;
    for (int i = 1; i <= kEdits; ++i) {
        ASSERT_TRUE(doc.modify("edit", [i](Model& m) {
            m.name = "name_" + std::to_string(i);
            return true;
        }));
    }
    EXPECT_LE(doc.undoDepth(), 220u); // history is capped (sanity bound, not exact)
    EXPECT_GT(doc.undoDepth(), 0u);
    const size_t depthBeforeUndo = doc.undoDepth();
    size_t undone = 0;
    while (doc.canUndo() && undone < kEdits + 10) {
        ASSERT_TRUE(doc.undo());
        ++undone;
    }
    EXPECT_FALSE(doc.canUndo());
    EXPECT_EQ(undone, depthBeforeUndo);
    EXPECT_LE(undone, static_cast<size_t>(kEdits));
    EXPECT_TRUE(doc.model().name.rfind("name_", 0) == 0);
    size_t redone = 0;
    while (doc.canRedo() && redone < kEdits + 10) {
        ASSERT_TRUE(doc.redo());
        ++redone;
    }
    EXPECT_EQ(redone, undone);
    EXPECT_EQ(doc.model().name, "name_" + std::to_string(kEdits));
}

// ---------------------------------------------------------------------------
// Validation, bounds and stats
// ---------------------------------------------------------------------------

TEST(ValidationTest, ValidModelHasNoErrors) {
    Model model = makeDefaultModelWithCube("valid");
    addTestPiece(model, kRootPieceId, "child", makeTriangleMesh());
    const auto issues = validateModel(model);
    EXPECT_FALSE(hasValidationErrors(issues)) << formatValidationIssues(issues);
    EXPECT_FALSE(hasIssueContaining(issues, Severity::Error, ""));
}

TEST(ValidationTest, DetectsStructuralErrors) {
    const auto checkError = [](Model model, const std::string& needle, const std::string& what) {
        SCOPED_TRACE(what);
        const auto issues = validateModel(model);
        EXPECT_TRUE(hasValidationErrors(issues)) << what << "\n" << formatValidationIssues(issues);
        if (!needle.empty()) {
            EXPECT_TRUE(hasIssueContaining(issues, Severity::Error, needle))
                << what << "\n" << formatValidationIssues(issues);
        }
    };

    // Cycle.
    {
        Model m = Model::makeDefault("m");
        PieceId a = addTestPiece(m, kRootPieceId, "a", makeTriangleMesh());
        PieceId b = addTestPiece(m, a, "b", makeTriangleMesh());
        m.findPiece(a)->parent = b;
        m.findPiece(b)->children.push_back(a);
        checkError(m, "cycle", "parent cycle");
    }
    // Self cycle in child list.
    {
        Model m = makeDefaultModelWithCube();
        m.root().children.push_back(kRootPieceId);
        checkError(m, "self", "self child");
    }
    // Orphan.
    {
        Model m = Model::makeDefault("m");
        PieceId c = addTestPiece(m, kRootPieceId, "c", makeTriangleMesh());
        m.findPiece(c)->parent = 999;
        checkError(m, "parent", "orphan child");
    }
    // Missing child reference.
    {
        Model m = makeDefaultModelWithCube();
        m.root().children.push_back(77);
        checkError(m, "child", "missing child ref");
    }
    // Duplicate ids.
    {
        Model m = makeDefaultModelWithCube();
        PieceId c = addTestPiece(m, kRootPieceId, "c", makeTriangleMesh());
        m.findPiece(c)->id = kRootPieceId;
        checkError(m, "duplicate", "duplicate ids");
    }
    // Missing root.
    {
        Model m = makeDefaultModelWithCube();
        m.pieces.erase(m.pieces.begin());
        checkError(m, "root", "missing root");
    }
    // Empty name.
    {
        Model m = makeDefaultModelWithCube();
        m.root().name.clear();
        checkError(m, "name", "empty name");
    }
    // Duplicate material names.
    {
        Model m = makeDefaultModelWithCube();
        m.materials.push_back(m.materials[0]);
        checkError(m, "material", "duplicate material names");
    }
    // Missing material index.
    {
        Model m = makeDefaultModelWithCube();
        m.root().material = 5;
        checkError(m, "material", "out-of-range material index");
    }
    // Empty model geometry is only Info, not error.
    {
        Model m = Model::makeDefault("empty");
        const auto issues = validateModel(m);
        EXPECT_FALSE(hasValidationErrors(issues)) << formatValidationIssues(issues);
        EXPECT_TRUE(hasIssueContaining(issues, Severity::Info, "geometry") ||
                    hasIssueContaining(issues, Severity::Info, "empty"));
    }
}

TEST(ValidationTest, DetectsNumericAndAnimationErrors) {
    const auto expectError = [](const Model& model, const std::string& needle, const std::string& what) {
        SCOPED_TRACE(what);
        const auto issues = validateModel(model);
        EXPECT_TRUE(hasValidationErrors(issues)) << formatValidationIssues(issues);
        if (!needle.empty()) {
            EXPECT_TRUE(hasIssueContaining(issues, Severity::Error, needle))
                << formatValidationIssues(issues);
        }
    };

    {
        Model m = makeDefaultModelWithCube();
        m.root().mesh.vertices[0].position.x = std::numeric_limits<float>::quiet_NaN();
        expectError(m, "nan", "NaN vertex");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().mesh.vertices[0].normal.y = std::numeric_limits<float>::infinity();
        expectError(m, "nan", "infinite normal");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().mesh.vertices[0].uv.y = std::numeric_limits<float>::quiet_NaN();
        expectError(m, "nan", "NaN uv");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().mesh.indices[0] = 99;
        expectError(m, "index", "out-of-range index");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().mesh.indices.push_back(0);
        expectError(m, "index", "index count not divisible by 3");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().transform.position.x = std::numeric_limits<float>::quiet_NaN();
        expectError(m, "nan", "NaN transform");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.root().transform.scale.y = 0.0f;
        expectError(m, "zero_scale", "zero scale");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.s3o.radius = std::numeric_limits<float>::quiet_NaN();
        expectError(m, "nan", "NaN s3o header");
    }
    {
        Model m = makeDefaultModelWithCube();
        m.unitCollision.scales.x = std::numeric_limits<float>::infinity();
        expectError(m, "collision", "infinite collision");
    }
    // Animations.
    {
        Model m = makeDefaultModelWithCube();
        Animation a;
        a.name = "bad_ref";
        a.duration = 2.0;
        AnimationTrack track;
        track.piece = 999;
        track.channel = AnimationChannel::Rotation;
        track.keyframes.push_back({0.0, Vec3(0)});
        a.tracks.push_back(track);
        m.animations.push_back(a);
        const auto issues = validateModel(m);
        EXPECT_FALSE(hasValidationErrors(issues)); // dangling piece ref is a warning
        EXPECT_TRUE(hasIssueContaining(issues, Severity::Warning, "animation"));
    }
    {
        Model m = makeDefaultModelWithCube();
        Animation a;
        a.name = "bad_duration";
        a.duration = 0.0;
        m.animations.push_back(a);
        expectError(m, "duration", "animation duration 0");
    }
    {
        Model m = makeDefaultModelWithCube();
        Animation a;
        a.name = "bad_key";
        a.duration = 2.0;
        AnimationTrack track;
        track.piece = kRootPieceId;
        track.channel = AnimationChannel::Position;
        track.keyframes.push_back({0.0, Vec3(0)});
        track.keyframes.push_back({1.0, Vec3(1)});
        a.tracks.push_back(track);
        m.animations.push_back(a);
        const auto issues = validateModel(m);
        EXPECT_FALSE(hasValidationErrors(issues)) << formatValidationIssues(issues);
        // Now make the keyframe invalid.
        m.animations[0].tracks[0].keyframes[1].value.x = std::numeric_limits<float>::quiet_NaN();
        expectError(m, "nan", "NaN keyframe");
        m.animations[0].tracks[0].keyframes[1].value = Vec3(1);
        m.animations[0].tracks[0].keyframes[1].time = 0.5;
        m.animations[0].tracks[0].keyframes[0].time = 1.5;
        expectError(m, "unsorted", "unsorted keyframes");
    }
    // Duplicate piece names warning, marker with mesh warning.
    {
        Model m = Model::makeDefault("m");
        addTestPiece(m, kRootPieceId, "dup", makeTriangleMesh());
        addTestPiece(m, kRootPieceId, "dup", makeTriangleMesh());
        const auto issues = validateModel(m);
        EXPECT_FALSE(hasValidationErrors(issues));
        EXPECT_TRUE(hasIssueContaining(issues, Severity::Warning, "duplicate"));
        m.pieces.back().marker = true; // marker with non-empty mesh
        const auto issues2 = validateModel(m);
        EXPECT_TRUE(hasIssueContaining(issues2, Severity::Warning, "marker"));
    }
    // formatValidationIssues formatting.
    {
        Model m = makeDefaultModelWithCube();
        m.root().mesh.indices[0] = 99;
        const std::string text = formatValidationIssues(validateModel(m));
        EXPECT_NE(text.find("ERROR"), std::string::npos);
    }
}

TEST(GeometryHelpersTest, BoundsStatsAndDistanceHelpers) {
    // BoundingBox helpers.
    BoundingBox box;
    EXPECT_FALSE(box.valid);
    EXPECT_FALSE(box.contains(Vec3(0)));
    box.expand(Vec3(-1, -2, -3));
    box.expand(Vec3(3, 2, 1));
    EXPECT_TRUE(box.valid);
    EXPECT_VEC3_NEAR(box.min, Vec3(-1, -2, -3), 1e-6f);
    EXPECT_VEC3_NEAR(box.max, Vec3(3, 2, 1), 1e-6f);
    EXPECT_VEC3_NEAR(box.center(), Vec3(1, 0, -1), 1e-6f);
    EXPECT_VEC3_NEAR(box.size(), Vec3(4, 4, 4), 1e-6f);
    EXPECT_TRUE(box.contains(Vec3(0, 0, 0)));
    EXPECT_FALSE(box.contains(Vec3(0, 0, 2)));
    EXPECT_NEAR(box.radiusFrom(Vec3(1, 0, -1)), std::sqrt(12.0f), 1e-4f);

    Model model = Model::makeDefault("stats");
    model.root().mesh = makeTriangleMesh();
    PieceId hidden = addTestPiece(model, kRootPieceId, "hidden", makeQuadMesh(), {}, 0);
    model.findPiece(hidden)->visible = false;
    addTestPiece(model, kRootPieceId, "marker", {}, {}, -1, true);
    Animation anim;
    anim.duration = 1.0;
    setKeyframe(anim, kRootPieceId, AnimationChannel::Rotation, 0.0, Vec3(0));
    setKeyframe(anim, kRootPieceId, AnimationChannel::Rotation, 1.0, Vec3(360, 0, 0));
    model.animations.push_back(anim);

    const ModelStats stats = computeStats(model);
    EXPECT_EQ(stats.pieces, 3u); // root, hidden, marker
    EXPECT_EQ(stats.meshPieces, 2u); // root and hidden have vertices
    EXPECT_EQ(stats.markerPieces, 1u);
    EXPECT_EQ(stats.hiddenPieces, 1u);
    EXPECT_EQ(stats.vertices, 3u + 4u);
    EXPECT_EQ(stats.triangles, 3u);
    EXPECT_EQ(stats.materials, 1u);
    EXPECT_EQ(stats.animations, 1u);
    EXPECT_EQ(stats.keyframes, 2u);
    EXPECT_GT(stats.estimatedS3OBytes, 0u);
    EXPECT_GT(stats.estimatedMemoryBytes, 0u);
    EXPECT_FALSE(formatByteSize(1536).empty());

    // effectiveBounds uses geometric bounds unless manual override is valid.
    const BoundingBox geometric = modelBounds(model, true);
    ASSERT_TRUE(geometric.valid);
    EXPECT_VEC3_NEAR(effectiveBounds(model).min, geometric.min, 1e-5f);
    EXPECT_VEC3_NEAR(effectiveBounds(model).max, geometric.max, 1e-5f);
    model.s3o.manualBounds = true;
    model.s3o.boundsOverride = BoundingBox{};
    EXPECT_VEC3_NEAR(effectiveBounds(model).min, geometric.min, 1e-5f); // invalid override ignored
    BoundingBox overrideBox;
    overrideBox.expand(Vec3(-5, -5, -5));
    overrideBox.expand(Vec3(5, 5, 5));
    model.s3o.manualBounds = true;
    model.s3o.boundsOverride = overrideBox;
    EXPECT_VEC3_NEAR(effectiveBounds(model).min, Vec3(-5), 1e-5f);
    EXPECT_VEC3_NEAR(effectiveBounds(model).max, Vec3(5), 1e-5f);

    // autoS3O consistency.
    applyAutoS3O(model);
    EXPECT_TRUE(model.s3o.autoFit);
    EXPECT_TRUE(computeAutoS3O(model).autoFit);
    const S3OProperties autoProps = computeAutoS3O(model);
    EXPECT_NEAR(model.s3o.radius, autoProps.radius, 1e-6f);
    EXPECT_NEAR(model.s3o.height, autoProps.height, 1e-6f);
    EXPECT_VEC3_NEAR(model.s3o.mid, autoProps.mid, 1e-6f);
}

} // namespace
} // namespace rme
