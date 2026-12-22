#pragma once

#include "core/Model.h"
#include "core/Result.h"

#include <string>

namespace rme {

/// Built-in geometric primitives available from the Add menu.
enum class PrimitiveType {
    Cube,
    Sphere,
    Cylinder,
    Cone,
    Plane,
    Capsule,
    Torus,
    Empty,
};

/// Creation/edit parameters for a primitive. `segments` is the number of
/// divisions around the main axis (or major circle for a torus); `polygons`
/// is the number of rings/stacks/subdivisions along the secondary axis.
/// Values are clamped to safe ranges by sanitizePrimitiveParams().
struct PrimitiveParams {
    int segments = 32;
    int polygons = 16;
    float size = 1.0f; // characteristic outer size (edge length / diameter)
    bool helper = false; // auxiliary geometry: excluded from export
};

/// Stable lowercase identifier: "cube", "sphere", "cylinder", "cone", "plane",
/// "capsule", "torus", "empty".
const char* primitiveTypeName(PrimitiveType type);
/// Human-readable label: "Cube", "Sphere", ...
const char* primitiveDisplayName(PrimitiveType type);
bool primitiveTypeFromName(const std::string& name, PrimitiveType* out);
/// True for shapes whose mesh depends on segments/polygons.
bool primitiveIsRounded(PrimitiveType type);

/// Clamps segments/polygons/size into valid ranges (segments >= 3 for rounded
/// shapes, polygons >= 2 where applicable, finite positive size).
PrimitiveParams sanitizePrimitiveParams(PrimitiveType type, const PrimitiveParams& params);

/// Builds a centered, triangulated, CCW mesh with normals and UVs. Empty
/// primitive returns an empty mesh. `error` is set only for invalid input.
Mesh makePrimitiveMesh(PrimitiveType type, const PrimitiveParams& params, std::string* error = nullptr);

/// Adds a new independent piece for the primitive under `parent` (root when
/// parent is kInvalidPiece or missing), assigns a unique name (or uses the
/// supplied one), material 0 (creating a default material when needed),
/// primitive metadata, and helper/excludedFromExport when params.helper is set.
Result<PieceId> addPrimitive(Model& model, PrimitiveType type, const PrimitiveParams& params,
                             PieceId parent = kInvalidPiece, const std::string& name = {});

/// Regenerates the mesh of an existing primitive piece from its stored
/// primitive metadata, preserving its local bounds center and transform.
bool regeneratePrimitiveMesh(Model& model, PieceId id, const PrimitiveParams& params);

/// Reads the parameters stored in a piece's primitive metadata (defaults when
/// metadata is absent).
PrimitiveParams primitiveParamsForPiece(const Piece& piece);

/// Chooses the parent for a newly added primitive: the active piece when it is
/// valid and unlocked, otherwise the root piece.
PieceId defaultPrimitiveParent(const Model& model, PieceId activePiece);

} // namespace rme
