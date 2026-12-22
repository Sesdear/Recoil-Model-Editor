#pragma once

#include "core/Model.h"
#include "core/Result.h"

#include <cstddef>
#include <vector>

namespace rme {

struct OptimizeOptions {
    bool weldVertices = true;
    bool removeDegenerateTriangles = true;
    bool removeUnusedVertices = true;
    bool rebuildIndices = true;
    bool recomputeNormals = false;
    /// Merges leaf sibling pieces that share a material and are not referenced
    /// by any animation / marker / lock / visibility difference. Keeps
    /// animation hierarchy intact.
    bool mergeCompatibleMeshes = false;
    bool optimizeTextures = false;
    int maxTextureSize = 1024; // used when optimizeTextures is true
    bool removeUnusedTextures = false;
};

struct OptimizationReport {
    size_t piecesBefore = 0;
    size_t piecesAfter = 0;
    size_t verticesBefore = 0;
    size_t verticesAfter = 0;
    size_t trianglesBefore = 0;
    size_t trianglesAfter = 0;
    size_t degenerateTrianglesRemoved = 0;
    size_t texturesOptimized = 0;
    size_t texturesRemoved = 0;
    std::vector<Diagnostic> diagnostics;
};

/// In-place optimization of the model. Runs synchronously; callers on the UI
/// thread should invoke it in a worker thread (CLI calls it directly).
Result<OptimizationReport> optimizeModel(Model& model, const OptimizeOptions& options = {});

/// Returns a simplified copy of the model (targetRatio in (0, 1)) while
/// preserving piece hierarchy, UVs and materials. The source model is not
/// modified. The copy is intended to be saved as a separate LOD file.
Result<Model> makeSimplifiedCopy(const Model& source, float targetRatio,
                                 std::vector<Diagnostic>* diagnostics = nullptr);

/// Welds identical vertices in one mesh (position + normal + UV) and rebuilds
/// indices, dropping degenerate triangles. Exposed for tests/importers.
void weldMeshVertices(Mesh& mesh, size_t* removedDegenerate = nullptr);

} // namespace rme
