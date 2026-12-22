#include <gtest/gtest.h>

#include "TestUtils.h"

#include "animation/Animation.h"
#include "core/Geometry.h"
#include "materials/Texture.h"
#include "optimization/Optimizer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

Mesh makeMessyMesh() {
    Mesh m;
    // 0,1,2: valid triangle.
    m.vertices.push_back(makeVertex({0, 0, 0}, {0, 0, 1}, {0, 0}));
    m.vertices.push_back(makeVertex({1, 0, 0}, {0, 0, 1}, {1, 0}));
    m.vertices.push_back(makeVertex({0, 1, 0}, {0, 0, 1}, {0, 1}));
    // 3: near-duplicate of 0 (same normal/UV) -> welds into 0.
    m.vertices.push_back(makeVertex({5e-6f, -3e-6f, 0}, {0, 0, 1}, {0, 0}));
    // 4: same position as 1 but different UV -> must stay separate.
    m.vertices.push_back(makeVertex({1, 0, 0}, {0, 0, 1}, {1, 0.5f}));
    // 5: unused vertex.
    m.vertices.push_back(makeVertex({9, 9, 9}, {0, 0, 1}, {0.5f, 0.5f}));
    // 6,7,8: collinear triangle -> degenerate.
    m.vertices.push_back(makeVertex({2, 0, 0}, {0, 0, 1}, {2, 0}));
    m.vertices.push_back(makeVertex({3, 0, 0}, {0, 0, 1}, {3, 0}));
    m.vertices.push_back(makeVertex({4, 0, 0}, {0, 0, 1}, {4, 0}));
    // Triangles:
    m.indices = {
        0, 1, 2,   // valid
        3, 4, 2,   // valid after welding
        6, 7, 8,   // collinear -> removed
        0, 0, 1,   // repeated index -> removed
        0, 1, 999, // out-of-range -> removed
    };
    return m;
}

bool hasVertex(const Mesh& mesh, const Vec3& pos, const Vec3& normal, const Vec2& uv,
               float eps = 1e-4f) {
    for (const Vertex& v : mesh.vertices) {
        if (nearVec3(v.position, pos, eps) && nearVec3(v.normal, normal, eps) &&
            nearVec2(v.uv, uv, eps)) {
            return true;
        }
    }
    return false;
}

void expectMeshValid(const Mesh& mesh) {
    EXPECT_EQ(mesh.indices.size() % 3, 0u);
    for (uint32_t idx : mesh.indices) EXPECT_LT(idx, mesh.vertices.size());
    for (const Vertex& v : mesh.vertices) {
        EXPECT_TRUE(isFinite(v.position));
        EXPECT_TRUE(isFinite(v.normal));
        EXPECT_TRUE(std::isfinite(v.uv.x) && std::isfinite(v.uv.y));
    }
}

void expectMeshExact(const Mesh& expected, const Mesh& actual) {
    ASSERT_EQ(actual.vertices.size(), expected.vertices.size());
    ASSERT_EQ(actual.indices, expected.indices);
    for (size_t i = 0; i < expected.vertices.size(); ++i) {
        EXPECT_VEC3_NEAR(actual.vertices[i].position, expected.vertices[i].position, 1e-6f);
        EXPECT_VEC3_NEAR(actual.vertices[i].normal, expected.vertices[i].normal, 1e-6f);
        EXPECT_TRUE(nearVec2(actual.vertices[i].uv, expected.vertices[i].uv, 1e-6f));
    }
}

std::vector<Vec3> worldVerticesOfPieces(const Model& model, const std::vector<PieceId>& ids) {
    std::vector<Vec3> out;
    for (PieceId id : ids) {
        const Piece* p = model.findPiece(id);
        if (!p) continue;
        const Mat4 world = worldMatrix(model, id);
        for (const Vertex& v : p->mesh.vertices) {
            out.push_back(Vec3(world * Vec4(v.position, 1.0f)));
        }
    }
    return out;
}

bool containsMatchingPoint(const std::vector<Vec3>& points, const Vec3& p, float eps = 1e-3f) {
    return std::any_of(points.begin(), points.end(),
                       [&](const Vec3& q) { return nearVec3(q, p, eps); });
}

bool containsId(const std::vector<PieceId>& ids, PieceId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

TextureAsset makePngAsset(const std::string& name, int w, int h) {
    TextureImage img;
    img.width = w;
    img.height = h;
    img.rgba.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 4, 255);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t off = (static_cast<size_t>(y) * w + x) * 4;
            img.rgba[off + 0] = static_cast<uint8_t>(x * 17);
            img.rgba[off + 1] = static_cast<uint8_t>(y * 23);
            img.rgba[off + 2] = 128;
            img.rgba[off + 3] = 255;
        }
    }
    auto res = makeTextureAsset(name, img);
    EXPECT_TRUE(res.ok());
    return res.ok() ? *res : TextureAsset{};
}

// ---------------------------------------------------------------------------
// Welding / geometry cleanup
// ---------------------------------------------------------------------------

TEST(OptimizerTest, WeldVerticesDedupsKeepsAttributesAndDropsDegenerate) {
    Mesh mesh = makeMessyMesh();
    size_t removed = 0;
    weldMeshVertices(mesh, &removed);
    EXPECT_EQ(removed, 3u); // collinear, repeated index, out-of-range triangle
    EXPECT_EQ(mesh.triangleCount(), 2u);
    EXPECT_EQ(mesh.vertices.size(), 4u);
    expectMeshValid(mesh);
    // Kept attributes preserved.
    EXPECT_TRUE(hasVertex(mesh, {0, 0, 0}, {0, 0, 1}, {0, 0}));
    EXPECT_TRUE(hasVertex(mesh, {1, 0, 0}, {0, 0, 1}, {1, 0}));
    EXPECT_TRUE(hasVertex(mesh, {0, 1, 0}, {0, 0, 1}, {0, 1}));
    EXPECT_TRUE(hasVertex(mesh, {1, 0, 0}, {0, 0, 1}, {1, 0.5f}));
    // Unused and degenerate vertices removed.
    EXPECT_FALSE(hasVertex(mesh, {9, 9, 9}, {0, 0, 1}, {0.5f, 0.5f}));
    EXPECT_FALSE(hasVertex(mesh, {2, 0, 0}, {0, 0, 1}, {2, 0}));
    // Both triangles have expected area (non-degenerate).
    double area = 0.0;
    for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const Vec3& a = mesh.vertices[mesh.indices[t]].position;
        const Vec3& b = mesh.vertices[mesh.indices[t + 1]].position;
        const Vec3& c = mesh.vertices[mesh.indices[t + 2]].position;
        area += 0.5 * static_cast<double>(glm::length(glm::cross(b - a, c - a)));
    }
    EXPECT_NEAR(area, 1.0, 1e-4);

    // Normals differing at the same position prevent welding.
    Mesh normalDiff;
    normalDiff.vertices = {
        makeVertex({0, 0, 0}, {0, 0, 1}, {0, 0}),
        makeVertex({1, 0, 0}, {0, 0, 1}, {1, 0}),
        makeVertex({0, 1, 0}, {0, 0, 1}, {0, 1}),
        makeVertex({0, 0, 0}, {1, 0, 0}, {0, 0}), // different normal
    };
    normalDiff.indices = {0, 1, 2, 3, 1, 2};
    size_t removedNormals = 0;
    weldMeshVertices(normalDiff, &removedNormals);
    EXPECT_EQ(removedNormals, 0u);
    EXPECT_EQ(normalDiff.triangleCount(), 2u);
    EXPECT_EQ(normalDiff.vertices.size(), 4u);

    // Positions differing beyond weld tolerance do not merge.
    Mesh farApart;
    farApart.vertices = {
        makeVertex({0, 0, 0}, {0, 0, 1}, {0, 0}),
        makeVertex({1, 0, 0}, {0, 0, 1}, {1, 0}),
        makeVertex({0, 1, 0}, {0, 0, 1}, {0, 1}),
        makeVertex({0.001f, 0, 0}, {0, 0, 1}, {0, 0}),
    };
    farApart.indices = {0, 1, 2, 3, 1, 2};
    size_t removedFar = 0;
    weldMeshVertices(farApart, &removedFar);
    EXPECT_EQ(removedFar, 0u);
    EXPECT_EQ(farApart.vertices.size(), 4u);

    // All-degenerate mesh clears meshes cleanly.
    Mesh allBad;
    allBad.vertices = {
        makeVertex({0, 0, 0}), makeVertex({1, 0, 0}), makeVertex({2, 0, 0})};
    allBad.indices = {0, 1, 2};
    size_t removedAll = 0;
    weldMeshVertices(allBad, &removedAll);
    EXPECT_EQ(removedAll, 1u);
    EXPECT_TRUE(allBad.vertices.empty());
    EXPECT_TRUE(allBad.indices.empty());
}

TEST(OptimizerTest, OptimizeModelReportsCountsAndRespectsLocksAndFlags) {
    Model model = Model::makeDefault("opt");
    model.root().mesh = makeCubeMesh(1.0f); // 24 verts, 12 tris
    PieceId child = addTestPiece(model, kRootPieceId, "child", makeMessyMesh());
    PieceId locked = addTestPiece(model, kRootPieceId, "locked", makeMessyMesh());
    PieceId marker = addTestPiece(model, kRootPieceId, "marker", {}, {}, -1, true);
    model.findPiece(locked)->locked = true;
    const Mesh lockedBefore = model.findPiece(locked)->mesh;

    const ModelStats before = computeStats(model);
    OptimizeOptions options; // defaults: weld/degenerate/unused/rebuild on
    auto res = optimizeModel(model, options);
    ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
    const OptimizationReport& report = *res;
    EXPECT_EQ(report.piecesBefore, before.pieces);
    EXPECT_EQ(report.piecesAfter, before.pieces);
    EXPECT_EQ(report.verticesBefore, before.vertices);
    EXPECT_EQ(report.trianglesBefore, before.triangles);
    EXPECT_EQ(report.degenerateTrianglesRemoved, 3u); // only unlocked child has 3 bad tris
    EXPECT_EQ(report.trianglesAfter, before.triangles - 3u);
    EXPECT_LT(report.verticesAfter, report.verticesBefore);
    const ModelStats after = computeStats(model);
    EXPECT_EQ(report.verticesAfter, after.vertices);
    EXPECT_EQ(report.trianglesAfter, after.triangles);
    EXPECT_FALSE(report.diagnostics.empty());
    ASSERT_FALSE(res.diagnostics.empty());
    EXPECT_TRUE(hasDiagContaining(res.diagnostics, Severity::Info, "Optimization") ||
                hasDiagContaining(res.diagnostics, Severity::Info, "triangles"))
        << joinDiagnostics(res.diagnostics);

    // Optimized child: 4 vertices, 2 triangles, attributes preserved.
    const Piece* childPiece = model.findPiece(child);
    ASSERT_NE(childPiece, nullptr);
    EXPECT_EQ(childPiece->mesh.vertices.size(), 4u);
    EXPECT_EQ(childPiece->mesh.triangleCount(), 2u);
    expectMeshValid(childPiece->mesh);
    EXPECT_TRUE(hasVertex(childPiece->mesh, {0, 0, 0}, {0, 0, 1}, {0, 0}));
    EXPECT_TRUE(hasVertex(childPiece->mesh, {1, 0, 0}, {0, 0, 1}, {1, 0.5f}));

    // Locked piece and marker untouched.
    expectMeshExact(lockedBefore, model.findPiece(locked)->mesh);
    EXPECT_TRUE(model.findPiece(marker)->mesh.empty());
    EXPECT_TRUE(model.findPiece(marker)->marker);

    // Explicitly disabling all options leaves unlocked meshes untouched.
    Model noChange = Model::makeDefault("no_change");
    PieceId nc = addTestPiece(noChange, kRootPieceId, "mesh", makeMessyMesh());
    const Mesh ncBefore = noChange.findPiece(nc)->mesh;
    OptimizeOptions disabled;
    disabled.weldVertices = false;
    disabled.removeDegenerateTriangles = false;
    disabled.removeUnusedVertices = false;
    disabled.rebuildIndices = false;
    auto disabledRes = optimizeModel(noChange, disabled);
    ASSERT_TRUE(disabledRes.ok()) << joinDiagnostics(disabledRes.diagnostics);
    EXPECT_EQ(disabledRes->degenerateTrianglesRemoved, 0u);
    expectMeshExact(ncBefore, noChange.findPiece(nc)->mesh);
    EXPECT_EQ(disabledRes->verticesBefore, disabledRes->verticesAfter);
    EXPECT_EQ(disabledRes->trianglesBefore, disabledRes->trianglesAfter);

    // recomputeNormals replaces incorrect normals.
    Model normalModel = Model::makeDefault("normals");
    Mesh wrong = makeTriangleMesh();
    for (Vertex& v : wrong.vertices) v.normal = Vec3(0, 1, 0);
    normalModel.root().mesh = wrong;
    OptimizeOptions recompute;
    recompute.recomputeNormals = true;
    auto normalRes = optimizeModel(normalModel, recompute);
    ASSERT_TRUE(normalRes.ok()) << joinDiagnostics(normalRes.diagnostics);
    ASSERT_FALSE(normalModel.root().mesh.vertices.empty());
    for (const Vertex& v : normalModel.root().mesh.vertices) {
        EXPECT_VEC3_NEAR(v.normal, Vec3(0, 0, 1), 1e-4f);
    }

    // Invalid texture option rejects without modifying the model.
    Model invalid = Model::makeDefault("invalid");
    invalid.root().mesh = makeTriangleMesh();
    const Mesh invalidBefore = invalid.root().mesh;
    OptimizeOptions badOptions;
    badOptions.optimizeTextures = true;
    badOptions.maxTextureSize = 0;
    auto badRes = optimizeModel(invalid, badOptions);
    EXPECT_FALSE(badRes.ok());
    EXPECT_TRUE(hasError(badRes.diagnostics));
    expectMeshExact(invalidBefore, invalid.root().mesh);
}

// ---------------------------------------------------------------------------
// Compatible mesh merging
// ---------------------------------------------------------------------------

TEST(OptimizerTest, MergeCompatibleMeshesSkipsIneligiblePieces) {
    Model model = Model::makeDefault("merge");
    model.materials.push_back(Material{});
    model.materials[1].name = "second_mat";

    model.root().name = "root";
    PieceId eligibleA = addTestPiece(model, kRootPieceId, "eligible_a", makeTriangleMesh(), {}, 0);
    Transform bT;
    bT.position = Vec3(0, 2, 0);
    bT.rotation = fromEulerDegrees(Vec3(0, 0, 90));
    bT.scale = Vec3(2, 2, 2);
    PieceId eligibleB = addTestPiece(model, kRootPieceId, "eligible_b", makeTriangleMesh(), bT, 0);

    PieceId lockedLeaf =
        addTestPiece(model, kRootPieceId, "locked_leaf", makeTriangleMesh(), {}, 0);
    model.findPiece(lockedLeaf)->locked = true;
    PieceId markerLeaf = addTestPiece(model, kRootPieceId, "marker_leaf", {}, {}, -1, true);
    PieceId differentMat =
        addTestPiece(model, kRootPieceId, "different_mat", makeTriangleMesh(), {}, 1);
    PieceId parentWithChildren =
        addTestPiece(model, kRootPieceId, "parent_with_children", makeTriangleMesh(), {}, 0);
    PieceId grandchild =
        addTestPiece(model, parentWithChildren, "grandchild", makeTriangleMesh(), {}, 0);
    PieceId animatedLeaf =
        addTestPiece(model, kRootPieceId, "animated_leaf", makeTriangleMesh(), {}, 0);
    Animation anim;
    anim.name = "move";
    anim.duration = 1.0;
    setKeyframe(anim, animatedLeaf, AnimationChannel::Rotation, 0.0, Vec3(0));
    setKeyframe(anim, animatedLeaf, AnimationChannel::Rotation, 1.0, Vec3(90, 0, 0));
    model.animations.push_back(anim);
    PieceId collisionLeaf =
        addTestPiece(model, kRootPieceId, "collision_leaf", makeTriangleMesh(), {}, 0);
    model.findPiece(collisionLeaf)->collision.type = CollisionType::Box;
    model.findPiece(collisionLeaf)->collision.scales = Vec3(2, 2, 2);
    PieceId hiddenLeaf =
        addTestPiece(model, kRootPieceId, "hidden_leaf", makeTriangleMesh(), {}, 0);
    model.findPiece(hiddenLeaf)->visible = false;
    PieceId emptyLeaf = addTestPiece(model, kRootPieceId, "empty_leaf", {}, {}, 0);

    const std::vector<PieceId> eligibleIds = {eligibleA, eligibleB};
    const std::vector<Vec3> eligibleWorldBefore = worldVerticesOfPieces(model, eligibleIds);
    ASSERT_EQ(eligibleWorldBefore.size(), 6u);
    const ModelStats before = computeStats(model);

    OptimizeOptions options;
    options.weldVertices = false;
    options.removeDegenerateTriangles = false;
    options.removeUnusedVertices = false;
    options.rebuildIndices = false;
    options.mergeCompatibleMeshes = true;
    auto res = optimizeModel(model, options);
    ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
    EXPECT_EQ(res->piecesBefore, before.pieces);
    EXPECT_EQ(res->piecesAfter, before.pieces - 1u);
    EXPECT_EQ(res->trianglesBefore, before.triangles);
    EXPECT_EQ(res->trianglesAfter, before.triangles);
    EXPECT_EQ(res->verticesBefore, before.vertices);
    EXPECT_EQ(res->verticesAfter, before.vertices);
    EXPECT_TRUE(hasDiagContainingAny(res.diagnostics, Severity::Info,
                                     {"Merged", "merged"}))
        << joinDiagnostics(res.diagnostics);

    // Exactly one eligible piece survives and contains both triangles with
    // preserved world-space geometry.
    const bool hasA = model.findPiece(eligibleA) != nullptr;
    const bool hasB = model.findPiece(eligibleB) != nullptr;
    EXPECT_NE(hasA, hasB);
    const PieceId survivorId = hasA ? eligibleA : eligibleB;
    const PieceId removedId = hasA ? eligibleB : eligibleA;
    const Piece* survivor = model.findPiece(survivorId);
    ASSERT_NE(survivor, nullptr);
    EXPECT_EQ(survivor->mesh.triangleCount(), 2u);
    ASSERT_EQ(survivor->mesh.vertices.size(), 6u);
    expectMeshValid(survivor->mesh);
    EXPECT_FALSE(containsId(model.root().children, removedId));
    EXPECT_TRUE(containsId(model.root().children, survivorId));
    const auto worldAfter = worldVerticesOfPieces(model, {survivorId});
    ASSERT_EQ(worldAfter.size(), eligibleWorldBefore.size());
    for (const Vec3& expected : eligibleWorldBefore) {
        EXPECT_TRUE(containsMatchingPoint(worldAfter, expected, 1e-3f));
    }

    // All ineligible pieces remain untouched.
    EXPECT_NE(model.findPiece(lockedLeaf), nullptr);
    EXPECT_TRUE(model.findPiece(lockedLeaf)->locked);
    EXPECT_EQ(model.findPiece(lockedLeaf)->mesh.triangleCount(), 1u);
    EXPECT_NE(model.findPiece(markerLeaf), nullptr);
    EXPECT_TRUE(model.findPiece(markerLeaf)->marker);
    EXPECT_TRUE(model.findPiece(markerLeaf)->mesh.empty());
    EXPECT_NE(model.findPiece(differentMat), nullptr);
    EXPECT_EQ(model.findPiece(differentMat)->material, 1);
    ASSERT_NE(model.findPiece(parentWithChildren), nullptr);
    EXPECT_EQ(model.findPiece(parentWithChildren)->mesh.triangleCount(), 1u);
    ASSERT_TRUE(containsId(model.findPiece(parentWithChildren)->children, grandchild));
    EXPECT_NE(model.findPiece(grandchild), nullptr);
    EXPECT_NE(model.findPiece(animatedLeaf), nullptr);
    EXPECT_NE(model.findPiece(collisionLeaf), nullptr);
    EXPECT_EQ(model.findPiece(collisionLeaf)->collision.type, CollisionType::Box);
    EXPECT_NE(model.findPiece(hiddenLeaf), nullptr);
    EXPECT_FALSE(model.findPiece(hiddenLeaf)->visible);
    EXPECT_NE(model.findPiece(emptyLeaf), nullptr);
    // Animation still references an existing piece.
    ASSERT_EQ(model.animations.size(), 1u);
    EXPECT_NE(findTrack(model.animations[0], animatedLeaf, AnimationChannel::Rotation), nullptr);
}

// ---------------------------------------------------------------------------
// Simplification (LOD copy)
// ---------------------------------------------------------------------------

TEST(OptimizerTest, MakeSimplifiedCopyReducesTrianglesAndPreservesStructure) {
    Model source = Model::makeDefault("lod_source");
    source.materials.push_back(Material{});
    source.materials[1].name = "detail";
    source.root().name = "sphere";
    source.root().mesh = makeSphereMesh(16, 24, 1.0f);
    source.root().material = 0;
    Transform gridT;
    gridT.position = Vec3(2, 0, 0);
    gridT.rotation = fromEulerDegrees(Vec3(0, 30, 0));
    gridT.scale = Vec3(1.5f, 1.5f, 1.5f);
    PieceId gridPiece = addTestPiece(source, kRootPieceId, "detail_grid", makeGridMesh(20, 20, 0.1f),
                                     gridT, 1);
    PieceId marker = addTestPiece(source, kRootPieceId, "muzzle", {}, {}, -1, true);

    const ModelStats sourceBefore = computeStats(source);
    ASSERT_EQ(sourceBefore.pieces, 3u);
    ASSERT_EQ(sourceBefore.triangles, 720u + 800u);
    const size_t sourceVerticesBefore = sourceBefore.vertices;
    // Keep copies to verify source is completely unchanged.
    const Mesh rootMeshCopy = source.root().mesh;
    const Mesh gridMeshCopy = source.findPiece(gridPiece)->mesh;
    const std::string sourceName = source.name;

    // ratio 0.5
    std::vector<Diagnostic> diags05;
    auto res05 = makeSimplifiedCopy(source, 0.5f, &diags05);
    ASSERT_TRUE(res05.ok()) << joinDiagnostics(diags05);
    const Model& lod05 = *res05;
    EXPECT_FALSE(hasError(diags05)) << joinDiagnostics(diags05);
    EXPECT_FALSE(diags05.empty());
    const ModelStats stats05 = computeStats(lod05);
    EXPECT_EQ(stats05.pieces, sourceBefore.pieces);
    EXPECT_EQ(stats05.animations, sourceBefore.animations);
    EXPECT_EQ(lod05.name, source.name);
    ASSERT_EQ(lod05.pieces.size(), source.pieces.size());
    for (size_t i = 0; i < source.pieces.size(); ++i) {
        EXPECT_EQ(lod05.pieces[i].id, source.pieces[i].id);
        EXPECT_EQ(lod05.pieces[i].name, source.pieces[i].name);
        EXPECT_EQ(lod05.pieces[i].material, source.pieces[i].material);
        EXPECT_EQ(lod05.pieces[i].marker, source.pieces[i].marker);
        EXPECT_TRUE(nearVec3(lod05.pieces[i].transform.position,
                             source.pieces[i].transform.position, 1e-6f));
    }
    // Marker stays empty; geometry pieces keep valid, reduced geometry.
    EXPECT_TRUE(lod05.findPiece(marker)->mesh.empty());
    EXPECT_TRUE(lod05.findPiece(marker)->marker);
    EXPECT_LT(stats05.triangles, sourceBefore.triangles * 3 / 4)
        << "simplification did not reduce triangles meaningfully: " << stats05.triangles
        << " (source " << sourceBefore.triangles << ")\n"
        << joinDiagnostics(diags05);
    EXPECT_GT(stats05.triangles, sourceBefore.triangles / 8)
        << "simplification collapsed geometry unexpectedly: " << stats05.triangles;
    EXPECT_LE(stats05.triangles, sourceBefore.triangles);
    for (const Piece& p : lod05.pieces) {
        if (p.marker) continue;
        EXPECT_GT(p.mesh.triangleCount(), 0u);
        expectMeshValid(p.mesh);
        for (const Vertex& v : p.mesh.vertices) {
            EXPECT_NEAR(glm::length(v.normal), 1.0f, 1e-2f);
            EXPECT_GE(v.uv.x, -1e-4f);
            EXPECT_LE(v.uv.x, 1.0f + 1e-4f);
            EXPECT_GE(v.uv.y, -1e-4f);
            EXPECT_LE(v.uv.y, 1.0f + 1e-4f);
        }
        const size_t origIndex = source.indexOfPiece(p.id);
        ASSERT_GE(origIndex, 0);
        EXPECT_LE(p.mesh.triangleCount(), source.pieces[static_cast<size_t>(origIndex)].mesh.triangleCount());
    }
    // Roughly near the 0.5 target (within +/-20% of source, best effort allowed).
    EXPECT_GE(stats05.triangles, sourceBefore.triangles * 2 / 5);
    EXPECT_LE(stats05.triangles, sourceBefore.triangles * 3 / 5);

    // ratio 0.25
    std::vector<Diagnostic> diags025;
    auto res025 = makeSimplifiedCopy(source, 0.25f, &diags025);
    ASSERT_TRUE(res025.ok()) << joinDiagnostics(diags025);
    const Model& lod025 = *res025;
    EXPECT_FALSE(hasError(diags025)) << joinDiagnostics(diags025);
    const ModelStats stats025 = computeStats(lod025);
    EXPECT_EQ(stats025.pieces, sourceBefore.pieces);
    EXPECT_GE(stats025.triangles, sourceBefore.triangles / 5)
        << "ratio 0.25 over-reduced triangles: " << stats025.triangles;
    EXPECT_LE(stats025.triangles, sourceBefore.triangles * 3 / 10)
        << "ratio 0.25 did not reduce triangles enough: " << stats025.triangles;
    EXPECT_GT(stats025.triangles, 0u);
    EXPECT_LT(stats025.triangles, stats05.triangles);
    for (const Piece& p : lod025.pieces) {
        if (p.marker) continue;
        EXPECT_GT(p.mesh.triangleCount(), 0u);
        expectMeshValid(p.mesh);
    }

    // Source model is untouched by both simplification calls.
    EXPECT_EQ(source.name, sourceName);
    const ModelStats sourceAfter = computeStats(source);
    EXPECT_EQ(sourceAfter.triangles, sourceBefore.triangles);
    EXPECT_EQ(sourceAfter.vertices, sourceVerticesBefore);
    expectMeshExact(rootMeshCopy, source.root().mesh);
    expectMeshExact(gridMeshCopy, source.findPiece(gridPiece)->mesh);

    // Copies are independent: mutating the copy does not affect the source.
    Model modifiedCopy = *res05;
    modifiedCopy.name = "changed";
    modifiedCopy.root().mesh.vertices[0].position.x += 100.0f;
    EXPECT_EQ(source.name, sourceName);
    EXPECT_FALSE(near(source.root().mesh.vertices[0].position.x,
                      modifiedCopy.root().mesh.vertices[0].position.x, 1.0f));

    // ratio >= 1 returns an unchanged copy with an informational diagnostic.
    for (float ratio : {1.0f, 1.5f}) {
        std::vector<Diagnostic> diags;
        auto res = makeSimplifiedCopy(source, ratio, &diags);
        ASSERT_TRUE(res.ok()) << joinDiagnostics(diags);
        EXPECT_FALSE(hasError(diags));
        EXPECT_EQ(computeStats(*res).triangles, sourceBefore.triangles);
        EXPECT_EQ(computeStats(*res).vertices, sourceBefore.vertices);
        EXPECT_FALSE(diags.empty());
        for (size_t i = 0; i < source.pieces.size(); ++i) {
            EXPECT_EQ(res->pieces[i].name, source.pieces[i].name);
            expectMeshExact(source.pieces[i].mesh, res->pieces[i].mesh);
        }
    }

    // ratio <= 0 and NaN fail cleanly without modifying source.
    for (float ratio : {0.0f, -0.5f, -100.0f}) {
        std::vector<Diagnostic> diags;
        auto res = makeSimplifiedCopy(source, ratio, &diags);
        EXPECT_FALSE(res.ok()) << "ratio " << ratio;
        EXPECT_TRUE(hasError(res.diagnostics));
        EXPECT_TRUE(hasError(diags));
    }
    {
        std::vector<Diagnostic> diags;
        auto res = makeSimplifiedCopy(source, std::numeric_limits<float>::quiet_NaN(), &diags);
        EXPECT_FALSE(res.ok());
        EXPECT_TRUE(hasError(res.diagnostics));
    }
    EXPECT_EQ(computeStats(source).triangles, sourceBefore.triangles);
    expectMeshExact(rootMeshCopy, source.root().mesh);
}

// ---------------------------------------------------------------------------
// Texture integration
// ---------------------------------------------------------------------------

TEST(OptimizerTest, OptimizesTexturesAndRemovesUnusedAssets) {
    Model model = Model::makeDefault("tex_opt");
    model.root().mesh = makeTriangleMesh();
    model.textures.push_back(makePngAsset("unittextures/used.png", 8, 8));
    model.textures.push_back(makePngAsset("unittextures/unused.png", 8, 8));
    model.materials[0].colorTexture = "unittextures/used.png";
    const size_t usedBytesBefore = model.textures[0].data.size();

    OptimizeOptions options;
    options.optimizeTextures = true;
    options.maxTextureSize = 4;
    options.removeUnusedTextures = true;
    auto res = optimizeModel(model, options);
    ASSERT_TRUE(res.ok()) << joinDiagnostics(res.diagnostics);
    // Both input textures are processed; the unreferenced one is then removed.
    EXPECT_GE(res->texturesOptimized, 1u);
    EXPECT_LE(res->texturesOptimized, 2u);
    EXPECT_EQ(res->texturesRemoved, 1u);
    ASSERT_EQ(model.textures.size(), 1u);
    EXPECT_EQ(model.textures[0].name, "unittextures/used.png");
    EXPECT_EQ(model.textures[0].width, 4u);
    EXPECT_EQ(model.textures[0].height, 4u);
    EXPECT_EQ(model.textures[0].format, "png");
    EXPECT_NE(model.textures[0].data.size(), 0u);
    EXPECT_NE(model.textures[0].data.size(), usedBytesBefore);
    EXPECT_EQ(findTexture(model, "unittextures/unused.png"), nullptr);
    auto decoded = decodeTexture(model.textures[0].data, model.textures[0].name);
    ASSERT_TRUE(decoded.ok());
    EXPECT_EQ(decoded->width, 4);
    EXPECT_EQ(decoded->height, 4);
    EXPECT_NE(model.materials[0].colorTexture, "");
    EXPECT_NE(findTexture(model, model.materials[0].colorTexture), nullptr);
}

} // namespace
} // namespace rme
