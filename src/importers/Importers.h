#pragma once

#include "core/Model.h"
#include "core/Result.h"

#include <optional>
#include <string>
#include <vector>

namespace rme {

struct ImportOptions {
    /// Additional uniform scale applied on top of unit conversion.
    float scale = 1.0f;
    enum class LengthUnit { ModelUnits, Meters, Centimeters, Millimeters, Inches, Feet };
    LengthUnit unit = LengthUnit::ModelUnits;
    enum class AxisConversion { None, ZUpToYUp, YUpToZUp };
    AxisConversion axisConversion = AxisConversion::None;
    bool invertX = false;
    bool invertY = false;
    bool invertZ = false;
    /// When true polygons are triangulated (required by the editor/S3O).
    /// When false, files containing non-triangular polygons are rejected.
    bool triangulate = true;
    bool recomputeNormals = false;
    /// Merge vertices with identical position+normal+UV within each mesh.
    bool weldVertices = false;
    /// Preserve the imported hierarchy (default) or flatten/merge geometry
    /// per material under the root.
    bool mergePieces = false;
    /// Try to embed textures referenced by materials (OBJ/MTL, FBX, glTF, DAE).
    bool loadTextures = true;
    /// Post-import placement of the model geometry and pivots.
    enum class ImportCentering { CenterToOrigin, BottomCenterToOrigin, KeepOriginalCoordinates };
    /// Explicit import centering. nullopt selects the format default: S3O keeps
    /// original coordinates, all third-party formats center at the origin.
    std::optional<ImportCentering> centering;
};

using ImportCentering = ImportOptions::ImportCentering;

/// Supported extensions (lower-case, with leading dot): .obj .fbx .stl .s3o .gltf .glb .dae
std::vector<std::string> supportedImportExtensions();
bool isImportExtensionSupported(const std::string& extensionOrPath);
float unitScaleFactor(ImportOptions::LengthUnit unit);
ImportCentering effectiveImportCentering(const ImportOptions& options, const std::string& format);

/// Imports any supported model format. Diagnostics contain warnings for data
/// the source format cannot provide (missing normals/UVs/materials, etc.).
Result<Model> importModelFile(const std::string& path, const ImportOptions& options = {});

/// Imports from memory. S3O is fully supported in memory; Assimp formats (OBJ,
/// STL ASCII/binary, DAE, glTF/GLB text/binary, FBX where compiled into
/// Assimp) get a synthetic file hint extension and, for OBJ/DAE external
/// references, no filesystem base path (textures cannot be resolved).
Result<Model> importModelBytes(const std::vector<uint8_t>& bytes, const std::string& formatHint,
                               const ImportOptions& options = {}, const std::string& modelName = "unit");

/// Makes sure model.texture1/texture2 reflect the imported material set.
/// Adds a warning if multiple materials cannot be represented by S3O's two
/// texture slots. Called by importers.
void finalizeImportedMaterials(Model& model, std::vector<Diagnostic>& diagnostics);

} // namespace rme
