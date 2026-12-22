#include <gtest/gtest.h>

#include "renderer/Camera.h"
#include "renderer/SceneEval.h"
#include "renderer/XRaySelection.h"

#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace rme::renderer {
namespace {

Vertex makeTestVertex(float x, float y, float z = 0.0f) {
    Vertex v;
    v.position = Vec3(x, y, z);
    return v;
}

Mesh makeQuadMesh(float x0, float y0, float x1, float y1, float z = 0.0f) {
    Mesh m;
    m.vertices = {
        makeTestVertex(x0, y0, z),
        makeTestVertex(x1, y0, z),
        makeTestVertex(x1, y1, z),
        makeTestVertex(x0, y1, z),
    };
    m.indices = {0, 1, 2, 0, 2, 3};
    return m;
}

Mesh makeTriangleMesh(const Vec3& a, const Vec3& b, const Vec3& c) {
    Mesh m;
    m.vertices = {makeTestVertex(a.x, a.y, a.z), makeTestVertex(b.x, b.y, b.z),
                  makeTestVertex(c.x, c.y, c.z)};
    m.indices = {0, 1, 2};
    return m;
}

Mesh makeOffscreenRootMesh() {
    return makeTriangleMesh(Vec3(10000.0f, 10000.0f, 0.0f), Vec3(10001.0f, 10000.0f, 0.0f),
                            Vec3(10000.0f, 10001.0f, 0.0f));
}

Model makeTestModel() {
    Model model = Model::makeDefault("xray_test");
    model.root().mesh = makeOffscreenRootMesh();
    model.root().visible = true;
    return model;
}

PieceId addTestPiece(Model& model, PieceId parent, const std::string& name, const Mesh& mesh,
                     const Vec3& position = Vec3(0.0f), bool visible = true, bool marker = false) {
    Piece piece;
    piece.id = model.allocatePieceId();
    piece.name = name;
    piece.parent = parent;
    piece.transform.position = position;
    piece.mesh = mesh;
    piece.visible = visible;
    piece.marker = marker;
    const PieceId id = piece.id;
    if (Piece* parentPiece = model.findPiece(parent)) parentPiece->children.push_back(id);
    model.pieces.push_back(std::move(piece));
    return id;
}

Camera makeFrontCamera(bool orthographic) {
    Camera camera;
    camera.setOrbit(Vec3(0.0f), 6.0f, 0.0f, 0.0f);
    camera.setOrthographic(orthographic);
    return camera;
}

ScreenRect centerRect() {
    return normalizedScreenRect(Vec2(190.0f, 140.0f), Vec2(210.0f, 160.0f));
}

} // namespace

TEST(XRaySelectionTest, NormalizesRectangle) {
    const ScreenRect rect = normalizedScreenRect(Vec2(300.0f, 250.0f), Vec2(100.0f, 50.0f));
    EXPECT_FLOAT_EQ(rect.x0, 100.0f);
    EXPECT_FLOAT_EQ(rect.y0, 50.0f);
    EXPECT_FLOAT_EQ(rect.x1, 300.0f);
    EXPECT_FLOAT_EQ(rect.y1, 250.0f);

    const ScreenRect degenerate = normalizedScreenRect(Vec2(10.0f, 20.0f), Vec2(10.0f, 20.0f));
    EXPECT_FLOAT_EQ(degenerate.x0, 10.0f);
    EXPECT_FLOAT_EQ(degenerate.y0, 20.0f);
    EXPECT_FLOAT_EQ(degenerate.x1, 10.0f);
    EXPECT_FLOAT_EQ(degenerate.y1, 20.0f);
}

TEST(XRaySelectionTest, OverlappingFrontAndBackPiecesAreBothSelected) {
    Model model = makeTestModel();
    const PieceId front = addTestPiece(model, kRootPieceId, "front", makeQuadMesh(-0.5f, -0.5f, 0.5f, 0.5f),
                                       Vec3(0.0f, 0.0f, 1.0f));
    const PieceId back = addTestPiece(model, kRootPieceId, "back", makeQuadMesh(-0.5f, -0.5f, 0.5f, 0.5f),
                                      Vec3(0.0f, 0.0f, -1.0f));
    const SceneEval eval = evaluateScene(model);
    const std::vector<PieceId> selected =
        selectPiecesXRay(eval, makeFrontCamera(false), centerRect(), 400, 300, false);
    EXPECT_EQ(selected, (std::vector<PieceId>{front, back}));
}

TEST(XRaySelectionTest, PartiallyOverlappingPieceIsSelectedAndOutsidePieceIsNot) {
    Model model = makeTestModel();
    const PieceId partial = addTestPiece(model, kRootPieceId, "partial", makeQuadMesh(0.0f, -0.2f, 1.0f, 0.2f),
                                         Vec3(0.0f));
    addTestPiece(model, kRootPieceId, "far_right", makeQuadMesh(2.0f, -0.2f, 3.0f, 0.2f), Vec3(0.0f));
    const SceneEval eval = evaluateScene(model);
    const std::vector<PieceId> selected =
        selectPiecesXRay(eval, makeFrontCamera(false), centerRect(), 400, 300, false);
    EXPECT_EQ(selected, (std::vector<PieceId>{partial}));
}

TEST(XRaySelectionTest, LargeTriangleCoveringRectSelectsWithVerticesOutside) {
    Model model = makeTestModel();
    const Mesh large = makeTriangleMesh(Vec3(-2.0f, -2.0f, 0.0f), Vec3(2.0f, -2.0f, 0.0f),
                                        Vec3(0.0f, 2.0f, 0.0f));
    const PieceId covering = addTestPiece(model, kRootPieceId, "covering", large);
    const SceneEval eval = evaluateScene(model);
    const ScreenRect rect = centerRect();
    const Camera camera = makeFrontCamera(false);

    for (int i = 0; i < 3; ++i) {
        const ScreenPoint sp = camera.project(large.vertices[static_cast<size_t>(i)].position, 400, 300);
        ASSERT_TRUE(sp.visible);
        EXPECT_FALSE(sp.x >= rect.x0 && sp.x <= rect.x1 && sp.y >= rect.y0 && sp.y <= rect.y1);
    }

    const std::vector<PieceId> selected =
        selectPiecesXRay(eval, camera, rect, 400, 300, false);
    EXPECT_EQ(selected, (std::vector<PieceId>{covering}));
}

TEST(XRaySelectionTest, PerspectiveAndOrthographicBothSelectCoveringTriangle) {
    Model model = makeTestModel();
    const PieceId covering =
        addTestPiece(model, kRootPieceId, "covering",
                     makeTriangleMesh(Vec3(-1.5f, -1.5f, 0.0f), Vec3(1.5f, -1.5f, 0.0f),
                                      Vec3(0.0f, 1.5f, 0.0f)));
    const SceneEval eval = evaluateScene(model);
    const ScreenRect rect = centerRect();

    for (const bool orthographic : {false, true}) {
        SCOPED_TRACE(orthographic ? "orthographic" : "perspective");
        const std::vector<PieceId> selected =
            selectPiecesXRay(eval, makeFrontCamera(orthographic), rect, 400, 300, false);
        EXPECT_EQ(selected, (std::vector<PieceId>{covering}));
    }
}

TEST(XRaySelectionTest, HiddenPiecesAndHiddenAncestorsAreExcluded) {
    Model model = makeTestModel();
    const PieceId visible = addTestPiece(model, kRootPieceId, "visible", makeQuadMesh(-0.3f, -0.3f, 0.3f, 0.3f));
    addTestPiece(model, kRootPieceId, "hidden", makeQuadMesh(-0.3f, -0.3f, 0.3f, 0.3f), Vec3(0.0f), false);
    const PieceId hiddenParent =
        addTestPiece(model, kRootPieceId, "hidden_parent", Mesh{}, Vec3(0.0f), false);
    addTestPiece(model, hiddenParent, "visible_child", makeQuadMesh(-0.3f, -0.3f, 0.3f, 0.3f));
    const SceneEval eval = evaluateScene(model);
    const std::vector<PieceId> selected =
        selectPiecesXRay(eval, makeFrontCamera(false), ScreenRect{0.0f, 0.0f, 400.0f, 300.0f}, 400, 300, true);
    EXPECT_EQ(selected, (std::vector<PieceId>{visible}));
}

TEST(XRaySelectionTest, MarkersIncludedOnlyWhenRequestedAndPivotInside) {
    Model model = makeTestModel();
    const PieceId emptyMarker = addTestPiece(model, kRootPieceId, "empty", Mesh{});
    Mesh twoIndexMesh;
    twoIndexMesh.vertices = {makeTestVertex(0.0f, 0.0f), makeTestVertex(1.0f, 0.0f)};
    twoIndexMesh.indices = {0, 1};
    const PieceId degenerateMarker =
        addTestPiece(model, kRootPieceId, "degenerate_indices", twoIndexMesh, Vec3(0.0f));
    const PieceId flaggedMarker =
        addTestPiece(model, kRootPieceId, "flagged", makeQuadMesh(-0.1f, -0.1f, 0.1f, 0.1f),
                     Vec3(0.0f), true, true);
    addTestPiece(model, kRootPieceId, "outside_marker", Mesh{}, Vec3(1.0f, 0.0f, 0.0f));
    addTestPiece(model, kRootPieceId, "hidden_marker", Mesh{}, Vec3(0.0f), false, true);
    const SceneEval eval = evaluateScene(model);
    const Camera camera = makeFrontCamera(false);

    const std::vector<PieceId> withoutMarkers =
        selectPiecesXRay(eval, camera, centerRect(), 400, 300, false);
    EXPECT_TRUE(withoutMarkers.empty());

    const std::vector<PieceId> withMarkers =
        selectPiecesXRay(eval, camera, centerRect(), 400, 300, true);
    EXPECT_EQ(withMarkers, (std::vector<PieceId>{emptyMarker, degenerateMarker, flaggedMarker}));
}

TEST(XRaySelectionTest, OffscreenMarkersAreNotSelectedByRectBeyondViewport) {
    Model model = makeTestModel();
    // At distance 6 with 45 deg vertical FOV and 4:3 aspect, the visible half
    // width at the target plane is ~3.31 world units; this marker projects to
    // a negative screen X just outside the left viewport edge.
    addTestPiece(model, kRootPieceId, "left_offscreen_marker", Mesh{}, Vec3(-3.8f, 0.0f, 0.0f), true, true);
    const SceneEval eval = evaluateScene(model);
    const Camera camera = makeFrontCamera(false);
    const ScreenPoint projected =
        camera.project(Vec3(-3.8f, 0.0f, 0.0f), 400, 300);
    ASSERT_TRUE(projected.visible);
    ASSERT_LT(projected.x, 0.0f);

    const ScreenRect pastLeftEdge{-100.0f, -100.0f, 100.0f, 100.0f};
    EXPECT_TRUE(
        selectPiecesXRay(eval, camera, pastLeftEdge, 400, 300, true).empty());
    // A rectangle inside the viewport still selects markers whose projected
    // point actually lies inside it.
    addTestPiece(model, kRootPieceId, "inside_marker", Mesh{}, Vec3(0.0f, 0.0f, 0.0f), true, true);
    const SceneEval evalWithInside = evaluateScene(model);
    const std::vector<PieceId> inside = selectPiecesXRay(
        evalWithInside, camera, ScreenRect{150.0f, 100.0f, 250.0f, 200.0f}, 400, 300, true);
    EXPECT_EQ(inside.size(), 1u);
}

TEST(XRaySelectionTest, SingularDegenerateInvalidAndNonFiniteGeometryAreSkipped) {
    Model model = makeTestModel();
    const PieceId valid = addTestPiece(model, kRootPieceId, "valid", makeQuadMesh(-0.2f, -0.2f, 0.2f, 0.2f));

    Piece singularPiece = Piece{};
    singularPiece.id = model.allocatePieceId();
    singularPiece.name = "singular";
    singularPiece.parent = kRootPieceId;
    singularPiece.mesh = makeQuadMesh(-0.2f, -0.2f, 0.2f, 0.2f);
    singularPiece.transform.scale.x = 0.0f;
    model.root().children.push_back(singularPiece.id);
    model.pieces.push_back(singularPiece);

    addTestPiece(model, kRootPieceId, "collinear",
                 makeTriangleMesh(Vec3(-1.0f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 0.0f),
                                  Vec3(1.0f, 0.0f, 0.0f)));

    Mesh invalidIndices;
    invalidIndices.vertices = {makeTestVertex(0.0f, 0.0f), makeTestVertex(1.0f, 0.0f),
                               makeTestVertex(0.0f, 1.0f)};
    invalidIndices.indices = {0, 1, 99};
    addTestPiece(model, kRootPieceId, "invalid_indices", invalidIndices);

    Mesh nanMesh;
    nanMesh.vertices = {makeTestVertex(std::numeric_limits<float>::quiet_NaN(), 0.0f),
                        makeTestVertex(1.0f, 0.0f), makeTestVertex(0.0f, 1.0f)};
    nanMesh.indices = {0, 1, 2};
    addTestPiece(model, kRootPieceId, "nan_vertex", nanMesh);

    Mesh mixedIndices = invalidIndices;
    mixedIndices.indices = {0, 1, 99, 0, 1, 2};
    const PieceId mixed = addTestPiece(model, kRootPieceId, "mixed_indices", mixedIndices);

    const SceneEval eval = evaluateScene(model);
    const std::vector<PieceId> selected =
        selectPiecesXRay(eval, makeFrontCamera(false), ScreenRect{0.0f, 0.0f, 400.0f, 300.0f}, 400, 300, false);
    EXPECT_EQ(selected, (std::vector<PieceId>{valid, mixed}));
}

TEST(XRaySelectionTest, EmptyRectangleSelectsNothing) {
    Model model = makeTestModel();
    addTestPiece(model, kRootPieceId, "piece", makeQuadMesh(-0.5f, -0.5f, 0.5f, 0.5f));
    const SceneEval eval = evaluateScene(model);
    const Camera camera = makeFrontCamera(false);
    EXPECT_TRUE(selectPiecesXRay(eval, camera, ScreenRect{200.0f, 150.0f, 200.0f, 200.0f}, 400, 300, false).empty());
    EXPECT_TRUE(selectPiecesXRay(eval, camera, ScreenRect{500.0f, 500.0f, 600.0f, 600.0f}, 400, 300, false).empty());
}

TEST(XRaySelectionTest, PerspectiveRejectsGeometryBehindCamera) {
    Model model = makeTestModel();
    addTestPiece(model, kRootPieceId, "behind_camera", makeQuadMesh(-0.5f, -0.5f, 0.5f, 0.5f),
                 Vec3(0.0f, 0.0f, 10.0f));
    const SceneEval eval = evaluateScene(model);
    const std::vector<PieceId> selected =
        selectPiecesXRay(eval, makeFrontCamera(false), centerRect(), 400, 300, false);
    EXPECT_TRUE(selected.empty());
}

TEST(XRaySelectionTest, PerspectiveClipsTriangleCrossingNearPlane) {
    Model model = makeTestModel();
    const Mesh crossing = makeTriangleMesh(Vec3(0.0f, 0.0f, 5.9f), Vec3(-100.0f, -100.0f, 7.0f),
                                           Vec3(100.0f, 100.0f, 7.0f));
    const PieceId piece = addTestPiece(model, kRootPieceId, "crossing_near", crossing);
    const SceneEval eval = evaluateScene(model);
    const ScreenRect reversed = ScreenRect{211.0f, 161.0f, 189.0f, 139.0f};
    const std::vector<PieceId> selected =
        selectPiecesXRay(eval, makeFrontCamera(false), reversed, 400, 300, false);
    EXPECT_EQ(selected, (std::vector<PieceId>{piece}));
}

TEST(SceneEvalOverrideTest, MultiPieceTransformOverridesAndPoseDeltas) {
    Model model = makeTestModel();
    const PieceId a = addTestPiece(model, kRootPieceId, "a", makeQuadMesh(-0.2f, -0.2f, 0.2f, 0.2f),
                                   Vec3(1.0f, 2.0f, 0.0f));
    const PieceId b = addTestPiece(model, kRootPieceId, "b", makeQuadMesh(-0.2f, -0.2f, 0.2f, 0.2f));
    const PieceId c = addTestPiece(model, kRootPieceId, "c", makeQuadMesh(-0.2f, -0.2f, 0.2f, 0.2f));

    PoseOverrides overrides;
    overrides.hasTransform = true;
    overrides.transformPiece = a;
    overrides.transform.position = Vec3(9.0f, 9.0f, 9.0f);
    Transform overrideA;
    overrideA.position = Vec3(2.0f, 0.0f, 0.0f);
    overrides.transformOverrides[a] = overrideA;
    Transform overrideB;
    overrideB.position = Vec3(0.0f, 3.0f, 0.0f);
    overrides.transformOverrides[b] = overrideB;

    AnimationPose pose;
    pose.pieces[a].hasPosition = true;
    pose.pieces[a].positionDelta = Vec3(0.0f, 1.0f, 0.0f);

    const SceneEval eval = evaluateScene(model, &pose, overrides);
    const EvaluatedPiece* epA = eval.find(a);
    const EvaluatedPiece* epB = eval.find(b);
    const EvaluatedPiece* epC = eval.find(c);
    ASSERT_NE(epA, nullptr);
    ASSERT_NE(epB, nullptr);
    ASSERT_NE(epC, nullptr);
    EXPECT_EQ(epA->transform.position, Vec3(2.0f, 1.0f, 0.0f));
    EXPECT_EQ(epB->transform.position, Vec3(0.0f, 3.0f, 0.0f));
    EXPECT_EQ(epC->transform.position, Vec3(0.0f, 0.0f, 0.0f));
    EXPECT_EQ(Vec3(epA->worldMatrix[3]), Vec3(2.0f, 1.0f, 0.0f));
    EXPECT_EQ(Vec3(epB->worldMatrix[3]), Vec3(0.0f, 3.0f, 0.0f));

    PoseOverrides legacyOnly;
    legacyOnly.hasTransform = true;
    legacyOnly.transformPiece = b;
    legacyOnly.transform.position = Vec3(0.0f, 5.0f, 0.0f);
    const SceneEval legacyEval = evaluateScene(model, nullptr, legacyOnly);
    ASSERT_NE(legacyEval.find(b), nullptr);
    EXPECT_EQ(legacyEval.find(b)->transform.position, Vec3(0.0f, 5.0f, 0.0f));
}

TEST(SceneEvalOverrideTest, PivotOverridePrecedence) {
    Model model = makeTestModel();
    const PieceId a = addTestPiece(model, kRootPieceId, "a", makeQuadMesh(-0.2f, -0.2f, 0.2f, 0.2f),
                                   Vec3(1.0f, 2.0f, 3.0f));
    const PieceId b = addTestPiece(model, kRootPieceId, "b", makeQuadMesh(-0.2f, -0.2f, 0.2f, 0.2f),
                                   Vec3(4.0f, 5.0f, 6.0f));
    const PieceId c = addTestPiece(model, kRootPieceId, "c", makeQuadMesh(-0.2f, -0.2f, 0.2f, 0.2f),
                                   Vec3(7.0f, 8.0f, 9.0f));
    const SceneEval eval = evaluateScene(model);

    PoseOverrides overrides;
    overrides.hasPivot = true;
    overrides.pivotPiece = b;
    overrides.pivotWorld = Vec3(10.0f, 11.0f, 12.0f);
    overrides.pivotOverrides[a] = Vec3(20.0f, 21.0f, 22.0f);
    overrides.pivotOverrides[b] = Vec3(30.0f, 31.0f, 32.0f);

    EXPECT_EQ(evaluatedPiecePivotWorld(eval, overrides, a), Vec3(20.0f, 21.0f, 22.0f));
    EXPECT_EQ(evaluatedPiecePivotWorld(eval, overrides, b), Vec3(30.0f, 31.0f, 32.0f));
    EXPECT_EQ(evaluatedPiecePivotWorld(eval, overrides, c), Vec3(7.0f, 8.0f, 9.0f));

    PoseOverrides legacyPivot;
    legacyPivot.hasPivot = true;
    legacyPivot.pivotPiece = b;
    legacyPivot.pivotWorld = Vec3(10.0f, 11.0f, 12.0f);
    EXPECT_EQ(evaluatedPiecePivotWorld(eval, legacyPivot, b), Vec3(10.0f, 11.0f, 12.0f));
    EXPECT_EQ(evaluatedPiecePivotWorld(eval, legacyPivot, c), Vec3(7.0f, 8.0f, 9.0f));
    EXPECT_EQ(evaluatedPiecePivotWorld(eval, PoseOverrides{}, 999), Vec3(0.0f));
}

} // namespace rme::renderer
