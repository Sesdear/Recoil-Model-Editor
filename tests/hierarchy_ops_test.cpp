#include <gtest/gtest.h>

#include "TestUtils.h"

#include "core/Geometry.h"
#include "core/Transform.h"
#include "scene/SceneOps.h"

#include <algorithm>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

bool containsId(const std::vector<PieceId>& ids, PieceId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

void expectTransformsNear(const Transform& a, const Transform& b, float eps = 1e-4f) {
    EXPECT_VEC3_NEAR(a.position, b.position, eps);
    EXPECT_TRUE(nearQuat(a.rotation, b.rotation, eps));
    EXPECT_VEC3_NEAR(a.scale, b.scale, eps);
}

void expectModelsEquivalent(const Model& expected, const Model& actual) {
    ASSERT_EQ(actual.pieces.size(), expected.pieces.size());
    EXPECT_EQ(actual.nextPieceId, expected.nextPieceId);
    for (size_t i = 0; i < expected.pieces.size(); ++i) {
        const Piece& e = expected.pieces[i];
        const Piece& a = actual.pieces[i];
        SCOPED_TRACE("piece index " + std::to_string(i) + " name " + e.name);
        EXPECT_EQ(a.id, e.id);
        EXPECT_EQ(a.name, e.name);
        EXPECT_EQ(a.parent, e.parent);
        EXPECT_EQ(a.children, e.children);
        EXPECT_EQ(a.material, e.material);
        EXPECT_EQ(a.visible, e.visible);
        EXPECT_EQ(a.locked, e.locked);
        EXPECT_EQ(a.marker, e.marker);
        expectTransformsNear(a.transform, e.transform, 1e-5f);
        EXPECT_VEC3_NEAR(a.restOriginLocal, e.restOriginLocal, 1e-5f);
        ASSERT_EQ(a.mesh.vertices.size(), e.mesh.vertices.size());
        ASSERT_EQ(a.mesh.indices, e.mesh.indices);
    }
}

struct TestTree {
    Model model;
    PieceId a = kInvalidPiece;
    PieceId b = kInvalidPiece;
    PieceId c = kInvalidPiece;
    PieceId d = kInvalidPiece;
    PieceId target = kInvalidPiece;
};

/// root -> a -> b -> c, root -> d, root -> target
TestTree makeTree() {
    TestTree t;
    t.model = Model::makeDefault("hier");
    t.model.root().name = "root";

    Transform ta;
    ta.position = Vec3(1.0f, 0.0f, 0.0f);
    ta.rotation = fromEulerDegrees(Vec3(0.0f, 0.0f, 45.0f));
    ta.scale = Vec3(2.0f, 2.0f, 2.0f);
    t.a = addTestPiece(t.model, kRootPieceId, "a", makeTriangleMesh(), ta, 0);

    Transform tb;
    tb.position = Vec3(0.5f, 1.0f, 0.0f);
    tb.rotation = fromEulerDegrees(Vec3(30.0f, 0.0f, 0.0f));
    tb.scale = Vec3(1.0f, 2.0f, 0.5f);
    t.b = addTestPiece(t.model, t.a, "b", makeQuadMesh(), tb, 0);

    Transform tc;
    tc.position = Vec3(0.0f, 0.25f, 1.0f);
    tc.rotation = fromEulerDegrees(Vec3(0.0f, 20.0f, 0.0f));
    t.c = addTestPiece(t.model, t.b, "c", makeTriangleMesh(), tc, 0);

    Transform td;
    td.position = Vec3(-2.0f, 1.0f, 0.0f);
    td.rotation = fromEulerDegrees(Vec3(0.0f, 0.0f, 90.0f));
    t.d = addTestPiece(t.model, kRootPieceId, "d", makeTriangleMesh(), td, 0);

    Transform tt;
    tt.position = Vec3(3.0f, -1.0f, 2.0f);
    tt.rotation = fromEulerDegrees(Vec3(0.0f, 25.0f, 0.0f));
    tt.scale = Vec3(1.5f, 1.5f, 1.5f);
    t.target = addTestPiece(t.model, kRootPieceId, "target", {}, tt, -1);
    return t;
}

TEST(HierarchyOpsTest, TopLevelSelectionFiltersNestedAndOrders) {
    TestTree t = makeTree();

    EXPECT_TRUE(topLevelSelectedPieces(t.model, {}).empty());
    EXPECT_TRUE(topLevelSelectedPieces(t.model, {kInvalidPiece}).empty());

    // Nested selection keeps only the ancestor; duplicates are ignored.
    const std::vector<PieceId> nested = topLevelSelectedPieces(t.model, {t.c, t.b, t.c, t.b});
    ASSERT_EQ(nested.size(), 1u);
    EXPECT_EQ(nested[0], t.b);

    // Siblings are returned in model preorder regardless of input order.
    const std::vector<PieceId> siblings =
        topLevelSelectedPieces(t.model, {t.target, t.d, t.a, t.d});
    ASSERT_EQ(siblings.size(), 3u);
    EXPECT_EQ(siblings[0], t.a);
    EXPECT_EQ(siblings[1], t.d);
    EXPECT_EQ(siblings[2], t.target);

    // Root can be selected; it suppresses all selected descendants.
    const std::vector<PieceId> withRoot =
        topLevelSelectedPieces(t.model, {t.a, kRootPieceId, t.c});
    ASSERT_EQ(withRoot.size(), 1u);
    EXPECT_EQ(withRoot[0], kRootPieceId);

    // Missing ids are ignored.
    const std::vector<PieceId> withMissing =
        topLevelSelectedPieces(t.model, {9999, kInvalidPiece, t.d});
    ASSERT_EQ(withMissing.size(), 1u);
    EXPECT_EQ(withMissing[0], t.d);

    // Pieces not reachable from the root via children lists are excluded.
    const PieceId orphan = addTestPiece(t.model, kRootPieceId, "orphan", {}, {});
    auto& rootChildren = t.model.findPiece(kRootPieceId)->children;
    rootChildren.erase(std::remove(rootChildren.begin(), rootChildren.end(), orphan),
                       rootChildren.end());
    const std::vector<PieceId> withOrphan = topLevelSelectedPieces(t.model, {orphan, t.a});
    ASSERT_EQ(withOrphan.size(), 1u);
    EXPECT_EQ(withOrphan[0], t.a);
}

TEST(HierarchyOpsTest, ReparentPiecesKeepsSelectedSubtreeNestedAndWorld) {
    TestTree t = makeTree();
    const Mat4 aWorld = worldMatrix(t.model, t.a);
    const Mat4 bWorld = worldMatrix(t.model, t.b);
    const Mat4 cWorld = worldMatrix(t.model, t.c);
    const Mat4 targetWorld = worldMatrix(t.model, t.target);

    // Both ancestor and descendant selected; reversed input order.
    ASSERT_TRUE(reparentPieces(t.model, {t.b, t.a}, t.target, true));
    ASSERT_NE(t.model.findPiece(t.a), nullptr);
    ASSERT_NE(t.model.findPiece(t.b), nullptr);
    EXPECT_EQ(t.model.findPiece(t.a)->parent, t.target);
    EXPECT_EQ(t.model.findPiece(t.b)->parent, t.a);
    EXPECT_TRUE(containsId(t.model.findPiece(t.target)->children, t.a));
    EXPECT_FALSE(containsId(t.model.findPiece(t.target)->children, t.b));
    EXPECT_FALSE(containsId(t.model.findPiece(kRootPieceId)->children, t.a));
    EXPECT_EQ(t.model.findPiece(t.d)->parent, kRootPieceId);

    EXPECT_TRUE(nearMat4(worldMatrix(t.model, t.a), aWorld, 1e-3f));
    EXPECT_TRUE(nearMat4(worldMatrix(t.model, t.b), bWorld, 1e-3f));
    EXPECT_TRUE(nearMat4(worldMatrix(t.model, t.c), cWorld, 1e-3f));
    EXPECT_TRUE(nearMat4(worldMatrix(t.model, t.target), targetWorld, 1e-5f));
}

TEST(HierarchyOpsTest, ReparentPiecesMovesSelectedSiblingsInPreorder) {
    TestTree t = makeTree();
    const Mat4 aWorld = worldMatrix(t.model, t.a);
    const Mat4 bWorld = worldMatrix(t.model, t.b);
    const Mat4 dWorld = worldMatrix(t.model, t.d);

    ASSERT_TRUE(reparentPieces(t.model, {t.d, t.a}, t.target, true));
    const Piece* target = t.model.findPiece(t.target);
    ASSERT_NE(target, nullptr);
    ASSERT_EQ(target->children.size(), 2u);
    EXPECT_EQ(target->children[0], t.a);
    EXPECT_EQ(target->children[1], t.d);
    EXPECT_EQ(t.model.findPiece(t.b)->parent, t.a);
    EXPECT_TRUE(containsId(target->children, t.a));
    EXPECT_TRUE(containsId(target->children, t.d));
    EXPECT_FALSE(containsId(t.model.findPiece(kRootPieceId)->children, t.a));
    EXPECT_FALSE(containsId(t.model.findPiece(kRootPieceId)->children, t.d));

    EXPECT_TRUE(nearMat4(worldMatrix(t.model, t.a), aWorld, 1e-3f));
    EXPECT_TRUE(nearMat4(worldMatrix(t.model, t.b), bWorld, 1e-3f));
    EXPECT_TRUE(nearMat4(worldMatrix(t.model, t.d), dWorld, 1e-3f));
}

TEST(HierarchyOpsTest, ReparentPiecesKeepWorldFalseKeepsLocalTransforms) {
    TestTree t = makeTree();
    const Transform aLocal = t.model.findPiece(t.a)->transform;
    const Transform bLocal = t.model.findPiece(t.b)->transform;
    const Transform cLocal = t.model.findPiece(t.c)->transform;

    ASSERT_TRUE(reparentPieces(t.model, {t.a, t.b}, t.target, false));
    EXPECT_EQ(t.model.findPiece(t.a)->parent, t.target);
    EXPECT_EQ(t.model.findPiece(t.b)->parent, t.a);
    EXPECT_EQ(t.model.findPiece(t.c)->parent, t.b);
    expectTransformsNear(t.model.findPiece(t.a)->transform, aLocal);
    expectTransformsNear(t.model.findPiece(t.b)->transform, bLocal);
    expectTransformsNear(t.model.findPiece(t.c)->transform, cLocal);
}

TEST(HierarchyOpsTest, ReparentPiecesRejectsInvalidTargetsAndRollsBack) {
    {
        TestTree t = makeTree();
        const Model snapshot = t.model;
        EXPECT_FALSE(reparentPieces(t.model, {}, t.target));
        expectModelsEquivalent(snapshot, t.model);
        EXPECT_FALSE(reparentPieces(t.model, {kRootPieceId}, t.target));
        expectModelsEquivalent(snapshot, t.model);
        EXPECT_FALSE(reparentPieces(t.model, {9999}, t.target));
        expectModelsEquivalent(snapshot, t.model);
        EXPECT_FALSE(reparentPieces(t.model, {t.a}, 9999));
        expectModelsEquivalent(snapshot, t.model);
        EXPECT_FALSE(reparentPieces(t.model, {t.a}, kInvalidPiece));
        expectModelsEquivalent(snapshot, t.model);
    }
    {
        TestTree t = makeTree();
        t.model.findPiece(t.target)->locked = true;
        const Model snapshot = t.model;
        EXPECT_FALSE(reparentPieces(t.model, {t.a}, t.target));
        expectModelsEquivalent(snapshot, t.model);
    }
    {
        TestTree t = makeTree();
        t.model.findPiece(t.a)->locked = true;
        const Model snapshot = t.model;
        EXPECT_FALSE(reparentPieces(t.model, {t.a, t.b}, t.target));
        expectModelsEquivalent(snapshot, t.model);
    }
    {
        // Selected child of a locked old parent is rejected by canReparentPiece.
        TestTree t = makeTree();
        t.model.findPiece(t.a)->locked = true;
        const Model snapshot = t.model;
        EXPECT_FALSE(reparentPieces(t.model, {t.b}, t.target));
        expectModelsEquivalent(snapshot, t.model);
    }
    {
        // Already under target => no candidates; no-op failure leaves model intact.
        TestTree t = makeTree();
        ASSERT_TRUE(reparentPieces(t.model, {t.d}, t.target));
        const Model snapshot = t.model;
        EXPECT_FALSE(reparentPieces(t.model, {t.d}, t.target));
        expectModelsEquivalent(snapshot, t.model);
        // Locked piece already under target is excluded from candidates as well.
        t.model.findPiece(t.d)->locked = true;
        const Model lockedSnapshot = t.model;
        EXPECT_FALSE(reparentPieces(t.model, {t.d}, t.target));
        expectModelsEquivalent(lockedSnapshot, t.model);
    }
    {
        // Target is a descendant of a selected piece; mixed selection is atomic.
        TestTree t = makeTree();
        const Model snapshot = t.model;
        EXPECT_FALSE(reparentPieces(t.model, {t.a}, t.b));
        expectModelsEquivalent(snapshot, t.model);
        EXPECT_FALSE(reparentPieces(t.model, {t.a, t.d}, t.b));
        expectModelsEquivalent(snapshot, t.model);
        // Target is itself one of the selected pieces.
        EXPECT_FALSE(reparentPieces(t.model, {t.a, t.d}, t.d));
        expectModelsEquivalent(snapshot, t.model);
    }
    {
        // Non-decomposable (shear) target transform fails before any commit.
        TestTree t = makeTree();
        t.model.findPiece(t.target)->transform.scale = Vec3(2.0f, 1.0f, 1.0f);
        const Model snapshot = t.model;
        EXPECT_FALSE(reparentPieces(t.model, {t.a, t.d}, t.target, true));
        expectModelsEquivalent(snapshot, t.model);
    }
}

TEST(HierarchyOpsTest, DuplicatePieceRejectsOwnSubtreeAndCopiesRestOrigin) {
    Model model = Model::makeDefault("dup");
    model.root().name = "root";
    Transform sourceTransform;
    sourceTransform.position = Vec3(1.0f, 0.0f, 0.0f);
    sourceTransform.rotation = fromEulerDegrees(Vec3(0.0f, 30.0f, 0.0f));
    sourceTransform.scale = Vec3(2.0f, 2.0f, 2.0f);
    const PieceId source =
        addTestPiece(model, kRootPieceId, "source", makeTriangleMesh(), sourceTransform, 0);
    model.findPiece(source)->restOriginLocal = Vec3(1.25f, -0.5f, 3.0f);
    const PieceId child = addTestPiece(model, source, "child", makeQuadMesh());
    model.findPiece(child)->restOriginLocal = Vec3(-2.0f, 0.75f, 0.5f);

    const Model snapshot = model;
    for (PieceId target : {source, child}) {
        auto rejected = duplicatePiece(model, source, true, target, true);
        EXPECT_FALSE(rejected.ok());
        EXPECT_TRUE(hasError(rejected.diagnostics));
        expectModelsEquivalent(snapshot, model);
    }
    // Non-recursive duplicate into the source's own subtree is rejected too.
    auto rejectedFlat = duplicatePiece(model, source, false, child, true);
    EXPECT_FALSE(rejectedFlat.ok());
    expectModelsEquivalent(snapshot, model);

    // Valid recursive duplicate copies restOriginLocal for every clone.
    auto duplicated = duplicatePiece(model, source, true, kInvalidPiece, true);
    ASSERT_TRUE(duplicated.ok()) << joinDiagnostics(duplicated.diagnostics);
    const PieceId cloneId = *duplicated;
    const Piece* clone = model.findPiece(cloneId);
    ASSERT_NE(clone, nullptr);
    EXPECT_EQ(clone->parent, kRootPieceId);
    EXPECT_VEC3_NEAR(clone->restOriginLocal, Vec3(1.25f, -0.5f, 3.0f), 1e-6f);
    ASSERT_EQ(clone->children.size(), 1u);
    const Piece* cloneChild = model.findPiece(clone->children[0]);
    ASSERT_NE(cloneChild, nullptr);
    EXPECT_EQ(cloneChild->name, "child_copy");
    EXPECT_VEC3_NEAR(cloneChild->restOriginLocal, Vec3(-2.0f, 0.75f, 0.5f), 1e-6f);

    // Duplicating under an unrelated piece still works and preserves the field.
    const PieceId other =
        addTestPiece(model, kRootPieceId, "other", {}, Transform{});
    auto movedCopy = duplicatePiece(model, source, true, other, true);
    ASSERT_TRUE(movedCopy.ok()) << joinDiagnostics(movedCopy.diagnostics);
    const Piece* clone2 = model.findPiece(*movedCopy);
    ASSERT_NE(clone2, nullptr);
    EXPECT_EQ(clone2->parent, other);
    EXPECT_VEC3_NEAR(clone2->restOriginLocal, Vec3(1.25f, -0.5f, 3.0f), 1e-6f);
}

} // namespace
} // namespace rme
