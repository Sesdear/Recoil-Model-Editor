#include "collision/CollisionVolumes.h"

#include "core/Geometry.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace rme {
namespace {

constexpr float kMinScale = 0.01f;
constexpr float kMaxScale = 1.0e6f;
constexpr float kTwoPi = 2.0f * kPi;

/// Fallback volume for missing geometry or invalid bounds: requested type with
/// neutral scales/offsets so the value stays finite and editable.
CollisionVolume fallbackVolume(CollisionType type) {
    CollisionVolume result;
    result.type = type;
    return result;
}

bool finiteBounds(const BoundingBox& bounds) {
    return bounds.valid && isFinite(bounds.size()) && isFinite(bounds.center());
}

Vec3 clampedSize(const Vec3& size) {
    return Vec3(std::max(size.x, kMinScale),
                std::max(size.y, kMinScale),
                std::max(size.z, kMinScale));
}

bool hasGeometry(const Piece& piece) {
    return !piece.mesh.vertices.empty();
}

char axisSuffix(Axis axis) {
    switch (axis) {
        case Axis::X: return 'X';
        case Axis::Y: return 'Y';
        case Axis::Z: return 'Z';
    }
    return 'Y';
}

void appendLine(std::vector<Vec3>& out, const Vec3& a, const Vec3& b) {
    out.push_back(a);
    out.push_back(b);
}

template <typename PointFn>
void appendCircle(std::vector<Vec3>& out, int segments, PointFn&& pointAt) {
    Vec3 first = pointAt(0.0f);
    Vec3 prev = first;
    for (int i = 1; i <= segments; ++i) {
        const Vec3 cur = (i == segments)
            ? first
            : pointAt(kTwoPi * static_cast<float>(i) / static_cast<float>(segments));
        appendLine(out, prev, cur);
        prev = cur;
    }
}

} // namespace

CollisionVolume collisionFromBounds(const BoundingBox& bounds, CollisionType type) {
    if (type == CollisionType::Disabled || !finiteBounds(bounds)) {
        return fallbackVolume(type);
    }
    CollisionVolume result;
    result.type = type;
    result.scales = clampedSize(bounds.size());
    result.offsets = bounds.center();
    return result;
}

CollisionVolume autoPieceCollision(const Model& model, PieceId id, CollisionType type) {
    const Piece* piece = model.findPiece(id);
    if (!piece || type == CollisionType::Disabled || !hasGeometry(*piece)) {
        return fallbackVolume(type);
    }
    return collisionFromBounds(localBounds(piece->mesh), type);
}

CollisionVolume autoUnitCollision(const Model& model, CollisionType type) {
    return collisionFromBounds(effectiveBounds(model), type);
}

CollisionVolume autoSelectionVolume(const Model& model, CollisionType type) {
    return autoUnitCollision(model, type);
}

CollisionVolume fitCollisionToBounds(const CollisionVolume& volume, const BoundingBox& bounds) {
    CollisionVolume result = volume;
    if (!result.enabled() || !finiteBounds(bounds)) return result;
    result.offsets = bounds.center();
    result.scales = clampedSize(bounds.size());
    return result;
}

bool generateAllCollisions(Model& model, CollisionType pieceType,
                           bool unit, bool selection) {
    if (!model.findPiece(kRootPieceId)) return false;

    for (Piece& piece : model.pieces) {
        if (piece.locked || piece.marker || !hasGeometry(piece)) continue;
        piece.collision = autoPieceCollision(model, piece.id, pieceType);
    }
    if (unit) model.unitCollision = autoUnitCollision(model);
    if (selection) model.selectionCollision = autoSelectionVolume(model);
    return true;
}

size_t resetPieceCollisions(Model& model, CollisionType type) {
    size_t count = 0;
    for (Piece& piece : model.pieces) {
        if (piece.locked || piece.marker) continue;
        if (!hasGeometry(piece)) {
            piece.collision = fallbackVolume(CollisionType::Disabled);
            continue;
        }
        piece.collision = autoPieceCollision(model, piece.id, type);
        ++count;
    }
    return count;
}

void resetAllCollisions(Model& model) {
    for (Piece& piece : model.pieces) {
        piece.collision = fallbackVolume(CollisionType::Disabled);
    }
    resetUnitCollision(model);
    resetSelectionVolume(model);
}

bool copyCollisionToPiece(Model& model, PieceId target, const CollisionVolume& volume) {
    Piece* piece = model.findPiece(target);
    if (!piece || piece->locked) return false;
    piece->collision = volume;
    return true;
}

bool copyCollisionBetweenPieces(Model& model, PieceId source, PieceId target) {
    const Piece* sourcePiece = model.findPiece(source);
    Piece* targetPiece = model.findPiece(target);
    if (!sourcePiece || !targetPiece || targetPiece->locked) return false;
    targetPiece->collision = sourcePiece->collision;
    return true;
}

bool sanitizeCollisionVolume(CollisionVolume& volume, std::string* error) {
    auto fail = [&](const char* message) {
        if (error) *error = message;
        return false;
    };
    if (error) error->clear();

    if (!volume.isFinite()) {
        return fail("Collision volume contains non-finite scales or offsets.");
    }
    const int type = static_cast<int>(volume.type);
    if (type < static_cast<int>(CollisionType::Disabled) ||
        type > static_cast<int>(CollisionType::Sphere)) {
        return fail("Collision volume has an invalid type.");
    }
    const int axis = static_cast<int>(volume.axis);
    if (axis < static_cast<int>(Axis::X) || axis > static_cast<int>(Axis::Z)) {
        return fail("Collision volume has an invalid primary axis.");
    }
    if (volume.type == CollisionType::Disabled) return true;

    auto clampScale = [](float& value) {
        value = std::clamp(value, kMinScale, kMaxScale);
    };
    clampScale(volume.scales.x);
    clampScale(volume.scales.y);
    clampScale(volume.scales.z);
    return true;
}

std::vector<Vec3> collisionWireframeLines(const CollisionVolume& volume, int segments) {
    std::vector<Vec3> lines;
    if (!volume.enabled() || !volume.isFinite()) return lines;

    const int seg = std::clamp(segments, 6, 128);
    const Vec3 c = volume.offsets;
    const Vec3 h = Vec3(std::clamp(volume.scales.x, kMinScale, kMaxScale),
                        std::clamp(volume.scales.y, kMinScale, kMaxScale),
                        std::clamp(volume.scales.z, kMinScale, kMaxScale)) * 0.5f;

    switch (volume.type) {
        case CollisionType::Box: {
            const float xs[2] = {c.x - h.x, c.x + h.x};
            const float ys[2] = {c.y - h.y, c.y + h.y};
            const float zs[2] = {c.z - h.z, c.z + h.z};
            for (int j = 0; j < 2; ++j) {
                for (int k = 0; k < 2; ++k) {
                    appendLine(lines, Vec3(xs[0], ys[j], zs[k]), Vec3(xs[1], ys[j], zs[k]));
                    appendLine(lines, Vec3(xs[j], ys[0], zs[k]), Vec3(xs[j], ys[1], zs[k]));
                    appendLine(lines, Vec3(xs[j], ys[k], zs[0]), Vec3(xs[j], ys[k], zs[1]));
                }
            }
            return lines;
        }
        case CollisionType::Sphere: {
            const float r = h.x;
            appendCircle(lines, seg, [&](float t) {
                return Vec3(c.x + r * std::cos(t), c.y + r * std::sin(t), c.z);
            });
            appendCircle(lines, seg, [&](float t) {
                return Vec3(c.x + r * std::cos(t), c.y, c.z + r * std::sin(t));
            });
            appendCircle(lines, seg, [&](float t) {
                return Vec3(c.x, c.y + r * std::cos(t), c.z + r * std::sin(t));
            });
            return lines;
        }
        case CollisionType::Ellipsoid: {
            appendCircle(lines, seg, [&](float t) {
                return Vec3(c.x + h.x * std::cos(t), c.y + h.y * std::sin(t), c.z);
            });
            appendCircle(lines, seg, [&](float t) {
                return Vec3(c.x + h.x * std::cos(t), c.y, c.z + h.z * std::sin(t));
            });
            appendCircle(lines, seg, [&](float t) {
                return Vec3(c.x, c.y + h.y * std::cos(t), c.z + h.z * std::sin(t));
            });
            return lines;
        }
        case CollisionType::Cylinder: {
            constexpr float dirs[4][2] = {
                {1.0f, 0.0f}, {0.0f, 1.0f}, {-1.0f, 0.0f}, {0.0f, -1.0f},
            };
            switch (volume.axis) {
                case Axis::X: {
                    const float ex[2] = {c.x - h.x, c.x + h.x};
                    for (int e = 0; e < 2; ++e) {
                        appendCircle(lines, seg, [&, ex, e](float t) {
                            return Vec3(ex[e],
                                        c.y + h.y * std::cos(t),
                                        c.z + h.z * std::sin(t));
                        });
                    }
                    for (const auto& d : dirs) {
                        appendLine(lines,
                                   Vec3(ex[0], c.y + h.y * d[0], c.z + h.z * d[1]),
                                   Vec3(ex[1], c.y + h.y * d[0], c.z + h.z * d[1]));
                    }
                    return lines;
                }
                case Axis::Z: {
                    const float ez[2] = {c.z - h.z, c.z + h.z};
                    for (int e = 0; e < 2; ++e) {
                        appendCircle(lines, seg, [&, ez, e](float t) {
                            return Vec3(c.x + h.x * std::cos(t),
                                        c.y + h.y * std::sin(t),
                                        ez[e]);
                        });
                    }
                    for (const auto& d : dirs) {
                        appendLine(lines,
                                   Vec3(c.x + h.x * d[0], c.y + h.y * d[1], ez[0]),
                                   Vec3(c.x + h.x * d[0], c.y + h.y * d[1], ez[1]));
                    }
                    return lines;
                }
                case Axis::Y:
                default: {
                    const float ey[2] = {c.y - h.y, c.y + h.y};
                    for (int e = 0; e < 2; ++e) {
                        appendCircle(lines, seg, [&, ey, e](float t) {
                            return Vec3(c.x + h.x * std::cos(t),
                                        ey[e],
                                        c.z + h.z * std::sin(t));
                        });
                    }
                    for (const auto& d : dirs) {
                        appendLine(lines,
                                   Vec3(c.x + h.x * d[0], ey[0], c.z + h.z * d[1]),
                                   Vec3(c.x + h.x * d[0], ey[1], c.z + h.z * d[1]));
                    }
                    return lines;
                }
            }
        }
        case CollisionType::Disabled:
        default:
            return lines;
    }
}

std::string collisionTypeDisplayName(const CollisionVolume& volume) {
    switch (volume.type) {
        case CollisionType::Disabled: return "Disabled";
        case CollisionType::Ellipsoid: return "Ellipsoid";
        case CollisionType::Box: return "Box";
        case CollisionType::Sphere: return "Sphere";
        case CollisionType::Cylinder:
            return std::string("Cylinder") + axisSuffix(volume.axis);
    }
    return "Disabled";
}

std::string collisionTypeBaseName(const CollisionVolume& volume) {
    switch (volume.type) {
        case CollisionType::Disabled: return "Disabled";
        case CollisionType::Ellipsoid: return "Ellipsoid";
        case CollisionType::Box: return "Box";
        case CollisionType::Sphere: return "Sphere";
        case CollisionType::Cylinder: return "Cylinder";
    }
    return "Disabled";
}

int collisionTypeCode(const CollisionVolume& volume) {
    switch (volume.type) {
        case CollisionType::Disabled: return -1;
        case CollisionType::Ellipsoid: return 0;
        case CollisionType::Cylinder: return 1;
        case CollisionType::Box: return 2;
        case CollisionType::Sphere: return 3;
    }
    return -1;
}

int collisionAxisCode(const CollisionVolume& volume) {
    switch (volume.axis) {
        case Axis::X: return 0;
        case Axis::Y: return 1;
        case Axis::Z: return 2;
    }
    return 1;
}

bool parseCollisionTypeName(const std::string& name, CollisionVolume& out) {
    size_t begin = 0;
    size_t end = name.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(name[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(name[end - 1]))) --end;

    std::string key;
    key.reserve(end - begin);
    for (size_t i = begin; i < end; ++i) {
        key.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(name[i]))));
    }

    CollisionType type = CollisionType::Box;
    Axis axis = Axis::Y;
    if (key == "box") {
        type = CollisionType::Box;
    } else if (key == "sphere") {
        type = CollisionType::Sphere;
    } else if (key == "ellipsoid") {
        type = CollisionType::Ellipsoid;
    } else if (key == "cylinder") {
        type = CollisionType::Cylinder;
        axis = Axis::Y;
    } else if (key == "cylinderx") {
        type = CollisionType::Cylinder;
        axis = Axis::X;
    } else if (key == "cylindery") {
        type = CollisionType::Cylinder;
        axis = Axis::Y;
    } else if (key == "cylinderz") {
        type = CollisionType::Cylinder;
        axis = Axis::Z;
    } else if (key == "disabled" || key == "none" || key == "off") {
        type = CollisionType::Disabled;
    } else {
        return false;
    }

    CollisionVolume parsed = out;
    if (!isFinite(parsed.scales)) parsed.scales = Vec3(1.0f, 1.0f, 1.0f);
    if (!isFinite(parsed.offsets)) parsed.offsets = Vec3(0.0f, 0.0f, 0.0f);
    parsed.type = type;
    parsed.axis = axis;
    out = parsed;
    return true;
}

} // namespace rme
