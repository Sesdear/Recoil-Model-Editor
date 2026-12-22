#include <gtest/gtest.h>

#include "core/Model.h"
#include "core/Transform.h"
#include "renderer/Camera.h"
#include "renderer/SceneEval.h"
#include "renderer/VisibleOnlySelection.h"
#include "scene/SceneOps.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace rme::renderer {
namespace {

constexpr int kWidth = 800;
constexpr int kHeight = 600;

Mesh quadMesh(float x0, float y0, float x1, float y1) {
    Mesh mesh;
    mesh.vertices.resize(4);
    mesh.vertices[0].position = Vec3(x0, y0, 0.0f);
    mesh.vertices[1].position = Vec3(x1, y0, 0.0f);
    mesh.vertices[2].position = Vec3(x1, y1, 0.0f);
    mesh.vertices[3].position = Vec3(x0, y1, 0.0f);
    for (Vertex& v : mesh.vertices) {
        v.normal = Vec3(0.0f, 0.0f, 1.0f);
        v.uv = Vec2(0.0f, 0.0f);
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

Mesh triangleMesh(float x0, float y0, float x1, float y1, float x2, float y2) {
    Mesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].position = Vec3(x0, y0, 0.0f);
    mesh.vertices[1].position = Vec3(x1, y1, 0.0f);
    mesh.vertices[2].position = Vec3(x2, y2, 0.0f);
    for (Vertex& v : mesh.vertices) {
        v.normal = Vec3(0.0f, 0.0f, 1.0f);
        v.uv = Vec2(0.0f, 0.0f);
    }
    mesh.indices = {0, 1, 2};
    return mesh;
}

Transform translated(float x, float y, float z) {
    Transform t;
    t.position = Vec3(x, y, z);
    return t;
}

Model makeModel() {
    Model model = Model::makeDefault("unit");
    // Root gets offscreen geometry so it is neither a marker nor visible in
    // the viewport, keeping marker expectations unambiguous.
    model.root().mesh = quadMesh(100.0f, 100.0f, 101.0f, 101.0f);
    return model;
}

PieceId addMeshPiece(Model& model, const std::string& name, const Mesh& mesh,
                     const Transform& transform = {}) {
    auto res = addPiece(model, kRootPieceId, name, mesh, transform);
    if (!res.ok()) {
        ADD_FAILURE() << "addPiece failed for " << name;
        return kInvalidPiece;
    }
    return *res;
}

PieceId addChildMeshPiece(Model& model, PieceId parent, const std::string& name, const Mesh& mesh,
                          const Transform& transform = {}) {
    auto res = addPiece(model, parent, name, mesh, transform);
    if (!res.ok()) {
        ADD_FAILURE() << "addPiece failed for " << name;
        return kInvalidPiece;
    }
    return *res;
}

Camera frontCamera(bool orthographic = false) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 12.0f, 0.0f, 0.0f);
    camera.setOrthographic(orthographic);
    return camera;
}

VisibleBoxRect fullViewportRect() {
    return VisibleBoxRect{0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight)};
}

VisibleBoxRect boxAround(const Camera& camera, const Vec3& world, float halfSize) {
    const ScreenPoint sp = camera.project(world, kWidth, kHeight);
    EXPECT_TRUE(sp.visible);
    return VisibleBoxRect{sp.x - halfSize, sp.y - halfSize, sp.x + halfSize, sp.y + halfSize};
}

bool containsId(const std::vector<PieceId>& ids, PieceId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

TEST(VisibleBoxSelectTest, OccluderHidesBackPiece) {
    Model model = makeModel();
    const PieceId front =
        addMeshPiece(model, "front", quadMesh(-3.0f, -3.0f, 3.0f, 3.0f), translated(0.0f, 0.0f, 1.0f));
    const PieceId back =
        addMeshPiece(model, "back", quadMesh(-1.0f, -1.0f, 1.0f, 1.0f), translated(0.0f, 0.0f, -1.0f));
    ASSERT_NE(front, kInvalidPiece);
    ASSERT_NE(back, kInvalidPiece);

    const SceneEval eval = evaluateScene(model);
    const Camera camera = frontCamera();
    const std::vector<PieceId> all =
        selectPiecesVisibleOnly(eval, camera, fullViewportRect(), kWidth, kHeight, false);
    EXPECT_EQ(all, std::vector<PieceId>{front});
    EXPECT_FALSE(containsId(all, back));

    // Even a box tightly around the hidden piece selects only the front piece
    // that owns those pixels.
    const VisibleBoxRect center = boxAround(camera, Vec3(0.0f, 0.0f, -1.0f), 8.0f);
    const std::vector<PieceId> tight =
        selectPiecesVisibleOnly(eval, camera, center, kWidth, kHeight, false);
    EXPECT_EQ(tight, std::vector<PieceId>{front});
}

TEST(VisibleBoxSelectTest, PartiallyProtrudingBackPieceSelected) {
    Model model = makeModel();
    const PieceId front =
        addMeshPiece(model, "front", quadMesh(-1.0f, -1.0f, 1.0f, 1.0f), translated(0.0f, 0.0f, 1.0f));
    const PieceId back =
        addMeshPiece(model, "back", quadMesh(0.0f, -1.0f, 2.0f, 1.0f), translated(0.0f, 0.0f, -1.0f));
    ASSERT_NE(front, kInvalidPiece);
    ASSERT_NE(back, kInvalidPiece);

    const SceneEval eval = evaluateScene(model);
    const Camera camera = frontCamera();

    const std::vector<PieceId> all =
        selectPiecesVisibleOnly(eval, camera, fullViewportRect(), kWidth, kHeight, false);
    EXPECT_EQ(all, (std::vector<PieceId>{front, back}));

    // Only the protruding portion of the back piece is visible here.
    const VisibleBoxRect protrusion = boxAround(camera, Vec3(1.8f, 0.0f, -1.0f), 4.0f);
    const std::vector<PieceId> onlyBack =
        selectPiecesVisibleOnly(eval, camera, protrusion, kWidth, kHeight, false);
    EXPECT_EQ(onlyBack, std::vector<PieceId>{back});
}

TEST(VisibleBoxSelectTest, HiddenPieceAndHiddenParentExcluded) {
    Model model = makeModel();
    const PieceId visible =
        addMeshPiece(model, "visible", quadMesh(-0.5f, -0.5f, 0.5f, 0.5f), translated(-3.0f, 0.0f, 0.0f));
    const PieceId hidden =
        addMeshPiece(model, "hidden", quadMesh(-0.5f, -0.5f, 0.5f, 0.5f), translated(0.0f, 0.0f, 0.0f));
    const PieceId hiddenParent =
        addMeshPiece(model, "hidden_parent", Mesh{}, translated(3.0f, 0.0f, 0.0f));
    const PieceId childOfHidden = addChildMeshPiece(
        model, hiddenParent, "child", quadMesh(-0.5f, -0.5f, 0.5f, 0.5f), Transform{});
    ASSERT_NE(visible, kInvalidPiece);
    ASSERT_NE(hidden, kInvalidPiece);
    ASSERT_NE(hiddenParent, kInvalidPiece);
    ASSERT_NE(childOfHidden, kInvalidPiece);

    model.findPiece(hidden)->visible = false;
    model.findPiece(hiddenParent)->visible = false;
    ASSERT_TRUE(model.findPiece(childOfHidden)->visible);

    const SceneEval eval = evaluateScene(model);
    const Camera camera = frontCamera();
    const std::vector<PieceId> ids =
        selectPiecesVisibleOnly(eval, camera, fullViewportRect(), kWidth, kHeight, false);
    EXPECT_EQ(ids, std::vector<PieceId>{visible});
    EXPECT_FALSE(containsId(ids, hidden));
    EXPECT_FALSE(containsId(ids, childOfHidden));
}

TEST(VisibleBoxSelectTest, InvalidGeometryAndSingularTransformsSkippedSafely) {
    Model model = makeModel();
    const PieceId valid =
        addMeshPiece(model, "valid", quadMesh(-0.5f, -0.5f, 0.5f, 0.5f), translated(-3.0f, 0.0f, 0.0f));

    const PieceId badIndices = addMeshPiece(model, "bad_indices",
                                            triangleMesh(-0.5f, -0.5f, 0.5f, -0.5f, 0.0f, 0.5f),
                                            translated(0.0f, 0.0f, 0.0f));
    const PieceId nanVertex = addMeshPiece(model, "nan_vertex",
                                           triangleMesh(-0.5f, -0.5f, 0.5f, -0.5f, 0.0f, 0.5f),
                                           translated(2.0f, 0.0f, 0.0f));
    const PieceId singular = addMeshPiece(model, "singular",
                                          quadMesh(-0.5f, -0.5f, 0.5f, 0.5f),
                                          translated(4.0f, 0.0f, 0.0f));
    ASSERT_NE(valid, kInvalidPiece);
    ASSERT_NE(badIndices, kInvalidPiece);
    ASSERT_NE(nanVertex, kInvalidPiece);
    ASSERT_NE(singular, kInvalidPiece);

    Piece* singularPiece = model.findPiece(singular);
    ASSERT_NE(singularPiece, nullptr);
    singularPiece->transform.scale = Vec3(0.0f, 0.0f, 0.0f);
    Piece* badMesh = model.findPiece(badIndices);
    ASSERT_NE(badMesh, nullptr);
    badMesh->mesh.indices[0] = 9999;
    Piece* nanMesh = model.findPiece(nanVertex);
    ASSERT_NE(nanMesh, nullptr);
    nanMesh->mesh.vertices[0].position.x = std::numeric_limits<float>::quiet_NaN();

    const SceneEval eval = evaluateScene(model);
    const Camera camera = frontCamera();
    const std::vector<PieceId> ids =
        selectPiecesVisibleOnly(eval, camera, fullViewportRect(), kWidth, kHeight, false);
    EXPECT_EQ(ids, std::vector<PieceId>{valid});
}

TEST(VisibleBoxSelectTest, MarkersAreOnTopOverlayAndRespectIncludeMarkers) {
    Model model = makeModel();
    const PieceId front =
        addMeshPiece(model, "front", quadMesh(-2.0f, -2.0f, 2.0f, 2.0f), translated(0.0f, 0.0f, 1.0f));
    auto markerRes = addMarker(model, kRootPieceId, "marker", Vec3(0.0f, 0.0f, -1.0f));
    ASSERT_TRUE(markerRes.ok());
    const PieceId marker = *markerRes;
    const PieceId emptyPiece =
        addMeshPiece(model, "empty_piece", Mesh{}, translated(1.5f, 0.0f, 0.0f));
    ASSERT_NE(front, kInvalidPiece);
    ASSERT_NE(emptyPiece, kInvalidPiece);

    const SceneEval eval = evaluateScene(model);
    const Camera camera = frontCamera();

    // Marker is geometrically behind the occluder, but as an on-top overlay
    // it is still selected when includeMarkers is true.
    const VisibleBoxRect center = boxAround(camera, Vec3(0.0f, 0.0f, -1.0f), 8.0f);
    const std::vector<PieceId> withMarkers =
        selectPiecesVisibleOnly(eval, camera, center, kWidth, kHeight, true);
    EXPECT_EQ(withMarkers, (std::vector<PieceId>{front, marker}));
    const std::vector<PieceId> withoutMarkers =
        selectPiecesVisibleOnly(eval, camera, center, kWidth, kHeight, false);
    EXPECT_EQ(withoutMarkers, std::vector<PieceId>{front});

    // Empty non-flagged piece behaves as a marker at its projected pivot.
    const VisibleBoxRect emptyPivot = boxAround(camera, Vec3(1.5f, 0.0f, 0.0f), 8.0f);
    const std::vector<PieceId> emptyIncluded =
        selectPiecesVisibleOnly(eval, camera, emptyPivot, kWidth, kHeight, true);
    EXPECT_EQ(emptyIncluded, (std::vector<PieceId>{front, emptyPiece}));
    const std::vector<PieceId> emptyExcluded =
        selectPiecesVisibleOnly(eval, camera, emptyPivot, kWidth, kHeight, false);
    EXPECT_EQ(emptyExcluded, std::vector<PieceId>{front});

    // Markers outside the rectangle are not selected.
    const VisibleBoxRect leftStrip{0.0f, 0.0f, 380.0f, static_cast<float>(kHeight)};
    const std::vector<PieceId> outside =
        selectPiecesVisibleOnly(eval, camera, leftStrip, kWidth, kHeight, true);
    EXPECT_EQ(outside, std::vector<PieceId>{front});
    EXPECT_FALSE(containsId(outside, marker));
    EXPECT_FALSE(containsId(outside, emptyPiece));

    // Hidden markers are never selected.
    model.findPiece(marker)->visible = false;
    const SceneEval hiddenMarkerEval = evaluateScene(model);
    const std::vector<PieceId> hiddenMarker =
        selectPiecesVisibleOnly(hiddenMarkerEval, camera, center, kWidth, kHeight, true);
    EXPECT_EQ(hiddenMarker, std::vector<PieceId>{front});
}

TEST(VisibleBoxSelectTest, EmptyRectNormalizationAndClamping) {
    const VisibleBoxRect reversed = normalizedVisibleBoxRect(Vec2(30.0f, 40.0f), Vec2(10.0f, 20.0f));
    EXPECT_FLOAT_EQ(reversed.x0, 10.0f);
    EXPECT_FLOAT_EQ(reversed.y0, 20.0f);
    EXPECT_FLOAT_EQ(reversed.x1, 30.0f);
    EXPECT_FLOAT_EQ(reversed.y1, 40.0f);
    const VisibleBoxRect forward = normalizedVisibleBoxRect(Vec2(10.0f, 20.0f), Vec2(30.0f, 40.0f));
    EXPECT_FLOAT_EQ(forward.x0, 10.0f);
    EXPECT_FLOAT_EQ(forward.y0, 20.0f);
    EXPECT_FLOAT_EQ(forward.x1, 30.0f);
    EXPECT_FLOAT_EQ(forward.y1, 40.0f);

    Model model = makeModel();
    const PieceId quad =
        addMeshPiece(model, "quad", quadMesh(-1.0f, -1.0f, 1.0f, 1.0f), Transform{});
    ASSERT_NE(quad, kInvalidPiece);
    const SceneEval eval = evaluateScene(model);
    const Camera camera = frontCamera();

    const std::vector<PieceId> full =
        selectPiecesVisibleOnly(eval, camera, fullViewportRect(), kWidth, kHeight, false);
    EXPECT_EQ(full, std::vector<PieceId>{quad});

    // Empty rectangles.
    EXPECT_TRUE(selectPiecesVisibleOnly(eval, camera, VisibleBoxRect{100.0f, 100.0f, 100.0f, 300.0f},
                                        kWidth, kHeight, false)
                    .empty());
    EXPECT_TRUE(selectPiecesVisibleOnly(eval, camera, VisibleBoxRect{100.0f, 100.0f, 300.0f, 100.0f},
                                        kWidth, kHeight, false)
                    .empty());
    EXPECT_TRUE(selectPiecesVisibleOnly(eval, camera, VisibleBoxRect{300.0f, 300.0f, 100.0f, 100.0f},
                                        kWidth, kHeight, false)
                    .empty());
    // Outside viewport or invalid viewport size.
    EXPECT_TRUE(selectPiecesVisibleOnly(eval, camera, VisibleBoxRect{-100.0f, -100.0f, -10.0f, -10.0f},
                                        kWidth, kHeight, false)
                    .empty());
    EXPECT_TRUE(selectPiecesVisibleOnly(eval, camera, VisibleBoxRect{900.0f, 700.0f, 1000.0f, 800.0f},
                                        kWidth, kHeight, false)
                    .empty());
    EXPECT_TRUE(selectPiecesVisibleOnly(eval, camera, fullViewportRect(), 0, kHeight, false).empty());

    // Oversized rectangles clamp to the viewport and match the viewport rect.
    const std::vector<PieceId> oversized = selectPiecesVisibleOnly(
        eval, camera, VisibleBoxRect{-100.0f, -100.0f, 1800.0f, 1600.0f}, kWidth, kHeight, false);
    EXPECT_EQ(oversized, full);
}

TEST(VisibleBoxSelectTest, PerspectiveAndOrthographicOcclusion) {
    for (const bool orthographic : {false, true}) {
        SCOPED_TRACE(orthographic ? "orthographic" : "perspective");
        Model model = makeModel();
        const PieceId front = addMeshPiece(model, "front", quadMesh(-3.0f, -3.0f, 3.0f, 3.0f),
                                           translated(0.0f, 0.0f, 1.0f));
        const PieceId back = addMeshPiece(model, "back", quadMesh(-1.0f, -1.0f, 1.0f, 1.0f),
                                          translated(0.0f, 0.0f, -1.0f));
        ASSERT_NE(front, kInvalidPiece);
        ASSERT_NE(back, kInvalidPiece);
        const SceneEval eval = evaluateScene(model);
        const Camera camera = frontCamera(orthographic);
        const std::vector<PieceId> ids =
            selectPiecesVisibleOnly(eval, camera, fullViewportRect(), kWidth, kHeight, false);
        EXPECT_EQ(ids, std::vector<PieceId>{front});
    }
}

TEST(VisibleBoxSelectTest, PartialProtrusionPerspectiveAndOrthographic) {
    for (const bool orthographic : {false, true}) {
        SCOPED_TRACE(orthographic ? "orthographic" : "perspective");
        Model model = makeModel();
        const PieceId front = addMeshPiece(model, "front", quadMesh(-1.0f, -1.0f, 1.0f, 1.0f),
                                           translated(0.0f, 0.0f, 1.0f));
        const PieceId back = addMeshPiece(model, "back", quadMesh(0.0f, -1.0f, 2.0f, 1.0f),
                                          translated(0.0f, 0.0f, -1.0f));
        ASSERT_NE(front, kInvalidPiece);
        ASSERT_NE(back, kInvalidPiece);
        const SceneEval eval = evaluateScene(model);
        const Camera camera = frontCamera(orthographic);

        const std::vector<PieceId> all =
            selectPiecesVisibleOnly(eval, camera, fullViewportRect(), kWidth, kHeight, false);
        EXPECT_EQ(all, (std::vector<PieceId>{front, back}));

        const VisibleBoxRect protrusion = boxAround(camera, Vec3(1.8f, 0.0f, -1.0f), 4.0f);
        const std::vector<PieceId> onlyBack =
            selectPiecesVisibleOnly(eval, camera, protrusion, kWidth, kHeight, false);
        EXPECT_EQ(onlyBack, std::vector<PieceId>{back});
    }
}

TEST(VisibleBoxSelectTest, RotatedAndScaledTransforms) {
    const Camera camera = frontCamera();

    {
        Model model = makeModel();
        Transform rotated;
        rotated.rotation = Quat(std::cos(kPi * 0.25f), 0.0f, 0.0f, std::sin(kPi * 0.25f));
        const PieceId piece = addMeshPiece(model, "rotated",
                                           quadMesh(-2.0f, -0.3f, 2.0f, 0.3f), rotated);
        ASSERT_NE(piece, kInvalidPiece);
        const SceneEval eval = evaluateScene(model);

        const VisibleBoxRect inside = boxAround(camera, Vec3(0.0f, 1.5f, 0.0f), 3.0f);
        EXPECT_EQ(selectPiecesVisibleOnly(eval, camera, inside, kWidth, kHeight, false),
                  std::vector<PieceId>{piece});
        const VisibleBoxRect outside = boxAround(camera, Vec3(1.5f, 0.0f, 0.0f), 3.0f);
        EXPECT_TRUE(
            selectPiecesVisibleOnly(eval, camera, outside, kWidth, kHeight, false).empty());
    }

    {
        Model model = makeModel();
        Transform scaled;
        scaled.scale = Vec3(0.5f, 0.5f, 1.0f);
        const PieceId piece = addMeshPiece(model, "scaled",
                                           quadMesh(-2.0f, -0.3f, 2.0f, 0.3f), scaled);
        ASSERT_NE(piece, kInvalidPiece);
        const SceneEval eval = evaluateScene(model);

        const VisibleBoxRect inside = boxAround(camera, Vec3(0.5f, 0.0f, 0.0f), 2.0f);
        EXPECT_EQ(selectPiecesVisibleOnly(eval, camera, inside, kWidth, kHeight, false),
                  std::vector<PieceId>{piece});
        const VisibleBoxRect outside = boxAround(camera, Vec3(0.0f, 0.5f, 0.0f), 2.0f);
        EXPECT_TRUE(
            selectPiecesVisibleOnly(eval, camera, outside, kWidth, kHeight, false).empty());
    }
}

TEST(VisibleBoxSelectTest, NearPlaneClippingAndGeometryBehindCamera) {
    Model model = makeModel();

    // Part of this triangle is in front of the near plane (world z=11.5,
    // camera at z=12) and part is behind the camera (z=12.5).
    Mesh crossing;
    crossing.vertices.resize(3);
    crossing.vertices[0].position = Vec3(-0.2f, 0.0f, 11.5f);
    crossing.vertices[1].position = Vec3(0.2f, 0.0f, 11.5f);
    crossing.vertices[2].position = Vec3(0.0f, 0.2f, 12.5f);
    for (Vertex& v : crossing.vertices) {
        v.normal = Vec3(0.0f, 0.0f, 1.0f);
        v.uv = Vec2(0.0f, 0.0f);
    }
    crossing.indices = {0, 1, 2};
    const PieceId crossingId = addMeshPiece(model, "crossing_near", crossing, Transform{});
    const PieceId behindId = addMeshPiece(model, "behind_camera",
                                          quadMesh(-1.0f, -1.0f, 1.0f, 1.0f),
                                          translated(0.0f, 0.0f, 20.0f));
    ASSERT_NE(crossingId, kInvalidPiece);
    ASSERT_NE(behindId, kInvalidPiece);

    const SceneEval eval = evaluateScene(model);
    const Camera camera = frontCamera();
    const std::vector<PieceId> ids =
        selectPiecesVisibleOnly(eval, camera, fullViewportRect(), kWidth, kHeight, false);
    EXPECT_EQ(ids, std::vector<PieceId>{crossingId});
    EXPECT_FALSE(containsId(ids, behindId));
}

} // namespace
} // namespace rme::renderer
