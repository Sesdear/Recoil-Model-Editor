#pragma once

#include "animation/Animation.h"
#include "core/CollisionVolume.h"
#include "core/Mesh.h"
#include "core/Transform.h"
#include "materials/Texture.h"
#include "scripting/ScriptTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace rme {

struct Material {
    std::string name = "default";
    std::string colorTexture; // references texture1 / texture asset name
    std::string otherTexture;
    Vec3 diffuse{0.8f, 0.8f, 0.8f};
    Vec3 specular{0.1f, 0.1f, 0.1f};
    float shininess = 16.0f;
    float opacity = 1.0f;
};

/// S3O header parameters. When autoFit is true, radius/height/mid are
/// recalculated from geometry before export or via the "Auto fit" action.
struct S3OProperties {
    float radius = 1.0f;
    float height = 1.0f;
    Vec3 mid{0.0f, 0.0f, 0.0f};
    bool autoFit = true;

    /// Bounding box guide (editor-side only; S3O has no bounding-box field).
    /// When manualBounds is enabled, auto-generated collision volumes use this
    /// box instead of the geometric bounds.
    bool manualBounds = false;
    BoundingBox boundsOverride;
};

struct ExportSettings {
    bool fullPackage = false;
    std::string outputDirectory;
    std::string unitName = "unit";
    std::string side = "ARM";
    std::string objectName; // empty -> unitName + ".s3o"
    std::string scriptName; // empty -> unitName
    std::string modelRelativePath;    // empty -> objects3d/<objectName>
    std::string textureDir = "unittextures";
    std::string unitDefRelativePath;  // empty -> units/<unitName>.lua
    std::string scriptRelativePath;   // empty -> scripts/<unitName>.lua
    std::string collisionLuaRelativePath; // empty -> scripts/generated/<unitName>_collision.lua
    bool exportCollisionLua = true;
    bool exportAnimationLua = true;
    bool exportTextures = true;
    bool useExistingScripts = false; // if true, package exporter refuses to overwrite existing Lua files
    TextureExportFormat textureFormat = TextureExportFormat::Tga;
    TgaColorDepth textureColorDepth = TgaColorDepth::Auto;
    bool texturePreserveAlpha = true;
    bool textureRleCompression = false;
    bool textureConvertOnExport = true;
};

struct Piece {
    PieceId id = kInvalidPiece;
    std::string name;
    PieceId parent = kInvalidPiece; // kInvalidPiece for root
    std::vector<PieceId> children;
    Transform transform;
    Mesh mesh; // local to piece origin/pivot, triangles
    /// Default/original origin of the piece expressed in the current mesh's
    /// local coordinates. Updated together with the mesh when the pivot moves
    /// so Reset Pivot can restore the piece's initial rotation point.
    Vec3 restOriginLocal{0.0f, 0.0f, 0.0f};
    int material = -1; // index into Model::materials
    CollisionVolume collision; // per-piece collision volume (type Disabled = none)
    bool visible = true;
    bool locked = false;
    bool marker = false; // true for empty marker objects created by the user (mesh must stay empty)

    // --- Editor-only appearance (never baked into S3O material opacity) ---
    Vec3 editorColor{0.72f, 0.74f, 0.78f};
    float editorOpacity = 1.0f; // 0..1 (Inspector shows 0..100%)
    bool editorWireframe = false; // per-object wireframe display in viewport
    bool excludedFromExport = false; // helper geometry omitted from S3O / package export

    // --- Primitive metadata (empty for imported/custom pieces) ---
    std::string primitiveType; // "cube", "sphere", "cylinder", "cone", "plane", "capsule", "torus", "empty"
    int primitiveSegments = 0;
    int primitivePolygons = 0;

    bool isRoot() const noexcept { return parent == kInvalidPiece; }
};

struct Model {
    std::string name = "unit";
    std::string sourceFormat = "new";
    std::vector<Piece> pieces; // always contains the root piece (id kRootPieceId)
    PieceId nextPieceId = kRootPieceId + 1;

    std::vector<Material> materials;
    std::vector<TextureAsset> textures;
    std::string texture1; // S3O texture reference strings (e.g. unittextures/foo.png)
    std::string texture2;

    S3OProperties s3o;
    CollisionVolume unitCollision;
    CollisionVolume selectionCollision;
    bool usePieceCollisionVolumes = false;
    bool usePieceSelectionVolumes = false;

    std::vector<Animation> animations;
    ExportSettings exportSettings;
    ScriptingState scripting;

    static Model makeDefault(std::string name = "unit");

    Piece* findPiece(PieceId id);
    const Piece* findPiece(PieceId id) const;
    int indexOfPiece(PieceId id) const;
    Piece& root();
    const Piece& root() const;
    int findMaterial(const std::string& materialName) const;
    int ensureMaterial(const std::string& materialName);
    PieceId allocatePieceId() { return nextPieceId++; }
};

/// Returns override bounds when manualBounds is enabled and valid, else the
/// geometric world-space bounds of the model.
BoundingBox effectiveBounds(const Model& model);

} // namespace rme
