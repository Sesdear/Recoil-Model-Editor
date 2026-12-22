#include <gtest/gtest.h>

#include "TestUtils.h"

#include "core/Geometry.h"
#include "core/Transform.h"
#include "core/Validation.h"
#include "formats/s3o/S3OFormat.h"
#include "project/ProjectIO.h"
#include "project/ZipArchive.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

Model makeAppearanceModel() {
    Model model = Model::makeDefault("appearance_unit");
    model.root().mesh = makeCubeMesh();
    model.root().material = 0;
    model.root().editorColor = Vec3(0.22f, 0.44f, 0.66f);
    model.root().editorOpacity = 0.35f;
    model.root().editorWireframe = true;
    model.root().excludedFromExport = false;
    model.root().primitiveType = "cube";
    model.root().primitiveSegments = 8;
    model.root().primitivePolygons = 4;

    const PieceId sphere = addTestPiece(model, kRootPieceId, "sphere_part",
                                        makeSphereMesh(4, 8, 1.0f), Transform{}, 0);
    Piece* spherePiece = model.findPiece(sphere);
    spherePiece->editorColor = Vec3(0.85f, 0.25f, 0.15f);
    spherePiece->editorOpacity = 0.6f;
    spherePiece->editorWireframe = true;
    spherePiece->excludedFromExport = true;
    spherePiece->primitiveType = "sphere";
    spherePiece->primitiveSegments = 24;
    spherePiece->primitivePolygons = 12;

    addTestPiece(model, kRootPieceId, "default_part", makeTriangleMesh(), Transform{}, 0);
    return model;
}

const s3o::S3OPiece* findS3OPiece(const s3o::S3OPiece& root, const std::string& name) {
    if (root.name == name) return &root;
    for (const s3o::S3OPiece& child : root.children) {
        if (const s3o::S3OPiece* found = findS3OPiece(child, name)) return found;
    }
    return nullptr;
}

void collectS3ONames(const s3o::S3OPiece& root, std::vector<std::string>& names) {
    names.push_back(root.name);
    for (const s3o::S3OPiece& child : root.children) collectS3ONames(child, names);
}

Model makeExportModel() {
    Model model = Model::makeDefault("export_unit");
    model.root().mesh = makeCubeMesh();
    model.root().material = 0;

    Transform normalTransform;
    normalTransform.position = Vec3(2.0f, 0.0f, 0.0f);
    const PieceId normalId = addTestPiece(model, kRootPieceId, "normal_cube", makeCubeMesh(),
                                          normalTransform, 0);
    Piece* normal = model.findPiece(normalId);
    normal->editorColor = Vec3(0.9f, 0.2f, 0.1f);
    normal->editorOpacity = 0.35f;
    normal->editorWireframe = true;

    Transform helperTransform;
    helperTransform.position = Vec3(-2.0f, 0.0f, 0.0f);
    const PieceId helperId = addTestPiece(model, kRootPieceId, "helper_cube", makeCubeMesh(),
                                          helperTransform, 0);
    model.findPiece(helperId)->excludedFromExport = true;
    return model;
}

// ---------------------------------------------------------------------------
// Project format
// ---------------------------------------------------------------------------

TEST(AppearanceTest, ProjectRoundtripPreservesEditorAppearanceAndPrimitiveMetadata) {
    const Model model = makeAppearanceModel();
    const auto issues = validateModel(model);
    EXPECT_FALSE(hasValidationErrors(issues)) << formatValidationIssues(issues);

    auto bytes = project::serializeProject(model);
    ASSERT_TRUE(bytes.ok()) << joinDiagnostics(bytes.diagnostics);

    auto entries = project::readZip(*bytes);
    ASSERT_TRUE(entries.ok()) << joinDiagnostics(entries.diagnostics);
    std::string manifest;
    for (const auto& entry : *entries) {
        if (entry.name == "manifest.json") {
            manifest.assign(entry.data.begin(), entry.data.end());
        }
    }
    ASSERT_FALSE(manifest.empty());
    const char* keys[] = {
        "editorColor", "editorOpacity", "editorWireframe", "excludedFromExport",
        "primitiveType", "primitiveSegments", "primitivePolygons",
    };
    for (const char* key : keys) {
        EXPECT_NE(manifest.find(std::string("\"") + key + "\""), std::string::npos)
            << "manifest missing key " << key;
    }

    auto loaded = project::deserializeProject(*bytes);
    ASSERT_TRUE(loaded.ok()) << joinDiagnostics(loaded.diagnostics);
    auto loadedPtr = project::deserializeProject(bytes->data(), bytes->size());
    ASSERT_TRUE(loadedPtr.ok()) << joinDiagnostics(loadedPtr.diagnostics);

    auto expectPieceFields = [](const Piece& expected, const Piece& actual) {
        EXPECT_VEC3_NEAR(actual.editorColor, expected.editorColor, 1e-5f);
        EXPECT_NEAR(actual.editorOpacity, expected.editorOpacity, 1e-5f);
        EXPECT_EQ(actual.editorWireframe, expected.editorWireframe);
        EXPECT_EQ(actual.excludedFromExport, expected.excludedFromExport);
        EXPECT_EQ(actual.primitiveType, expected.primitiveType);
        EXPECT_EQ(actual.primitiveSegments, expected.primitiveSegments);
        EXPECT_EQ(actual.primitivePolygons, expected.primitivePolygons);
    };

    ASSERT_EQ(loaded->pieces.size(), model.pieces.size());
    ASSERT_EQ(loadedPtr->pieces.size(), model.pieces.size());
    for (size_t i = 0; i < model.pieces.size(); ++i) {
        SCOPED_TRACE(model.pieces[i].name);
        expectPieceFields(model.pieces[i], loaded->pieces[i]);
        expectPieceFields(model.pieces[i], loadedPtr->pieces[i]);
    }

    const Piece* defaultPiece = nullptr;
    for (const Piece& piece : loaded->pieces) {
        if (piece.name == "default_part") defaultPiece = &piece;
    }
    ASSERT_NE(defaultPiece, nullptr);
    EXPECT_VEC3_NEAR(defaultPiece->editorColor, Vec3(0.72f, 0.74f, 0.78f), 1e-5f);
    EXPECT_NEAR(defaultPiece->editorOpacity, 1.0f, 1e-5f);
    EXPECT_FALSE(defaultPiece->editorWireframe);
    EXPECT_FALSE(defaultPiece->excludedFromExport);
    EXPECT_TRUE(defaultPiece->primitiveType.empty());
    EXPECT_EQ(defaultPiece->primitiveSegments, 0);
    EXPECT_EQ(defaultPiece->primitivePolygons, 0);
}

// ---------------------------------------------------------------------------
// S3O export
// ---------------------------------------------------------------------------

TEST(AppearanceTest, S3OExportOmitsExcludedPiecesAndAcceptsEditorOpacity) {
    const Model model = makeExportModel();
    std::vector<Diagnostic> diagnostics;
    auto bytes = s3o::exportModel(model, &diagnostics);
    ASSERT_TRUE(bytes.ok()) << joinDiagnostics(diagnostics);
    EXPECT_FALSE(hasError(diagnostics));

    auto parsed = s3o::parse(*bytes);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
    EXPECT_EQ(parsed->root.name, "root");
    EXPECT_NE(findS3OPiece(parsed->root, "normal_cube"), nullptr);
    EXPECT_EQ(findS3OPiece(parsed->root, "helper_cube"), nullptr);

    std::vector<std::string> names;
    collectS3ONames(parsed->root, names);
    EXPECT_NE(std::find(names.begin(), names.end(), "normal_cube"), names.end());
    EXPECT_EQ(std::find(names.begin(), names.end(), "helper_cube"), names.end());

    ASSERT_EQ(parsed->root.children.size(), 1u);
    EXPECT_EQ(parsed->root.children[0].name, "normal_cube");

    auto imported = s3o::importModel(*bytes, "export_unit");
    ASSERT_TRUE(imported.ok()) << joinDiagnostics(imported.diagnostics);
    bool sawNormal = false;
    bool sawHelper = false;
    for (const Piece& piece : imported->model.pieces) {
        if (piece.name == "normal_cube") sawNormal = true;
        if (piece.name == "helper_cube") sawHelper = true;
    }
    EXPECT_TRUE(sawNormal);
    EXPECT_FALSE(sawHelper);
}

TEST(AppearanceTest, S3OExportKeepsRootEvenWhenExcluded) {
    Model model = Model::makeDefault("root_excluded");
    model.root().mesh = makeCubeMesh();
    model.root().material = 0;
    model.root().excludedFromExport = true;
    Transform childTransform;
    childTransform.position = Vec3(1.0f, 2.0f, 3.0f);
    addTestPiece(model, kRootPieceId, "child_cube", makeCubeMesh(), childTransform, 0);

    auto bytes = s3o::exportModel(model);
    ASSERT_TRUE(bytes.ok());
    auto parsed = s3o::parse(*bytes);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);
    EXPECT_EQ(parsed->root.name, "root");
    EXPECT_NE(findS3OPiece(parsed->root, "child_cube"), nullptr);
}

TEST(AppearanceTest, S3OExportPromotesIncludedChildOfExcludedParentWithWorldTransform) {
    Model model = Model::makeDefault("promote_unit");
    model.root().mesh = makeCubeMesh();
    model.root().material = 0;

    Transform parentTransform;
    parentTransform.position = Vec3(1.0f, 2.0f, -0.5f);
    parentTransform.rotation = fromEulerDegrees(Vec3(0.0f, 90.0f, 0.0f));
    parentTransform.scale = Vec3(2.0f, 1.0f, 2.0f);
    const PieceId hiddenId = addTestPiece(model, kRootPieceId, "hidden_parent", makeCubeMesh(),
                                          parentTransform, 0);
    model.findPiece(hiddenId)->excludedFromExport = true;

    Transform childTransform;
    childTransform.position = Vec3(0.5f, 0.25f, 0.0f);
    childTransform.rotation = fromEulerDegrees(Vec3(0.0f, 0.0f, 45.0f));
    childTransform.scale = Vec3(1.0f, 1.5f, 1.0f);
    const PieceId childId = addTestPiece(model, hiddenId, "included_child", makeTriangleMesh(),
                                         childTransform, 0);
    const Piece* childPiece = model.findPiece(childId);
    ASSERT_NE(childPiece, nullptr);
    const Vec3 expectedPivot = worldPivot(model, childId);
    const Mat4 expectedWorld = worldMatrix(model, childId);
    const std::vector<Vertex> childVertices = childPiece->mesh.vertices;

    auto bytes = s3o::exportModel(model);
    ASSERT_TRUE(bytes.ok());
    auto parsed = s3o::parse(*bytes);
    ASSERT_TRUE(parsed.ok()) << joinDiagnostics(parsed.diagnostics);

    EXPECT_EQ(findS3OPiece(parsed->root, "hidden_parent"), nullptr);
    const s3o::S3OPiece* promoted = findS3OPiece(parsed->root, "included_child");
    ASSERT_NE(promoted, nullptr);

    // Nearest included ancestor is root, so the child is a direct root child.
    ASSERT_EQ(parsed->root.children.size(), 1u);
    EXPECT_EQ(parsed->root.children[0].name, "included_child");

    // World pivot is preserved through the offsets.
    EXPECT_VEC3_NEAR(parsed->root.offset + promoted->offset, expectedPivot, 1e-4f);

    // Baked geometry matches the original world transform.
    ASSERT_EQ(promoted->vertices.size(), childVertices.size());
    const Mat3 linear(expectedWorld);
    const Mat3 normalMatrix = glm::transpose(glm::inverse(linear));
    for (size_t i = 0; i < childVertices.size(); ++i) {
        const Vec3 expectedPosition =
            Vec3(expectedWorld * Vec4(childVertices[i].position, 1.0f)) - expectedPivot;
        const Vec3 expectedNormal = glm::normalize(normalMatrix * childVertices[i].normal);
        EXPECT_VEC3_NEAR(promoted->vertices[i].position, expectedPosition, 1e-3f) << i;
        EXPECT_VEC3_NEAR(promoted->vertices[i].normal, expectedNormal, 1e-3f) << i;
    }
}

// ---------------------------------------------------------------------------
// Validation
// ---------------------------------------------------------------------------

TEST(AppearanceTest, ValidationRejectsInvalidEditorOpacity) {
    Model base = makeDefaultModelWithCube("valid_unit");
    const auto validIssues = validateModel(base);
    EXPECT_FALSE(hasValidationErrors(validIssues)) << formatValidationIssues(validIssues);

    const Piece& defaultRoot = base.root();
    EXPECT_VEC3_NEAR(defaultRoot.editorColor, Vec3(0.72f, 0.74f, 0.78f), 1e-5f);
    EXPECT_NEAR(defaultRoot.editorOpacity, 1.0f, 1e-5f);
    EXPECT_FALSE(defaultRoot.editorWireframe);
    EXPECT_FALSE(defaultRoot.excludedFromExport);
    EXPECT_TRUE(defaultRoot.primitiveType.empty());
    EXPECT_EQ(defaultRoot.primitiveSegments, 0);
    EXPECT_EQ(defaultRoot.primitivePolygons, 0);

    base.root().editorOpacity = 0.0f;
    EXPECT_FALSE(hasValidationErrors(validateModel(base)));
    base.root().editorOpacity = 1.0f;
    EXPECT_FALSE(hasValidationErrors(validateModel(base)));
    base.root().editorOpacity = 0.5f;
    EXPECT_FALSE(hasValidationErrors(validateModel(base)));

    auto expectInvalid = [](float opacity, const char* label) {
        SCOPED_TRACE(label);
        Model model = makeDefaultModelWithCube("invalid_unit");
        model.root().editorOpacity = opacity;
        const auto issues = validateModel(model);
        EXPECT_TRUE(hasValidationErrors(issues)) << formatValidationIssues(issues);
    };
    expectInvalid(1.5f, "above 1");
    expectInvalid(-0.1f, "below 0");
    expectInvalid(std::numeric_limits<float>::quiet_NaN(), "nan");
    expectInvalid(std::numeric_limits<float>::infinity(), "inf");
    expectInvalid(-std::numeric_limits<float>::infinity(), "-inf");

    Model childModel = makeDefaultModelWithCube("child_invalid");
    const PieceId child = addTestPiece(childModel, kRootPieceId, "child", makeTriangleMesh(),
                                       Transform{}, 0);
    childModel.findPiece(child)->editorOpacity = 2.0f;
    EXPECT_TRUE(hasValidationErrors(validateModel(childModel)));
}

} // namespace
} // namespace rme
