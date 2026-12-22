#include "renderer/ViewportWidget.h"

#include "collision/CollisionVolumes.h"
#include "materials/Texture.h"
#include "renderer/Camera.h"
#include "renderer/FpsCameraController.h"
#include "renderer/FpsInputHandler.h"
#include "renderer/GizmoInteraction.h"
#include "renderer/MoveSnap.h"
#include "renderer/OrientationGizmo.h"
#include "renderer/RotateSnap.h"
#include "renderer/SceneEval.h"
#include "renderer/SelectionInteraction.h"
#include "renderer/SnapTargets.h"
#include "renderer/VisibleOnlySelection.h"
#include "renderer/XRaySelection.h"

#include <QColor>
#include <QElapsedTimer>
#include <QEvent>
#include <QFocusEvent>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QPainter>
#include <QPen>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStringList>
#include <QSurfaceFormat>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

/*
 * ViewportWidget implementation overview
 * ======================================
 *
 * Interaction scheme (Y is up):
 *   LMB (Select mode)       pick piece -> pieceClicked(id, modifiers); double click ->
 *                           pieceDoubleClicked(id). Empty space yields kInvalidPiece.
 *   LMB on gizmo handle     Move / Rotate / Scale / Pivot drag (active piece, or the
 *                           selected collision volume while collisionEditTarget != None
 *                           and the gizmo mode is Move/Scale). ESC cancels a drag.
 *   MMB drag                orbit around the camera target.
 *   Shift+MMB / Alt+LMB     pan.
 *   RMB drag                free-look (rotates the view in place, eye stays fixed).
 *   W A S D + Q E           free-fly while the viewport has focus (W/S forward/back,
 *                           A/D strafe, Q/E world down/up; speed scales with distance).
 *   Wheel / trackpad scroll zoom.
 *
 * Gizmo details:
 *   - Move: axis handles + center screen-plane handle. World axes, or piece local axes
 *     when setGizmoLocal(true). Deltas are accumulated from the drag-start transform
 *     (no incremental drift) and converted into parent space before being added to
 *     Transform::position. With options.gridSnap the world delta is quantised to
 *     options.gridStep.
 *   - Rotate: X/Y/Z rings + center view-axis ring. Local/world axes follow
 *     setGizmoLocal. The angle is measured from the press direction around the chosen
 *     axis, converted to parent space and applied as a quaternion. Without modifiers
 *     rotation is free; Ctrl snaps to options.rotationSnapStep (default 1 degree) and
 *     Shift snaps to options.fineRotationSnapStep (default 0.1 degree, wins over Ctrl).
 *   - Scale: always along the piece's local axes (scale.x/y/z are local), plus a center
 *     uniform handle. Magnitudes are clamped to >= 0.01 and never cross zero through the
 *     gizmo (negative scale can still arrive from the model / inspector). With gridSnap
 *     the scale delta is quantised to options.gridStep.
 *   - Pivot: world-space X/Y/Z handles + center handle; moves the preview pivot marker
 *     only (geometry stays put). Snapped delta with gridSnap.
 *   - Collisions: Move edits offsets, Scale edits scales (>= 0.01), always along the
 *     volume's local axes (unit/selection volumes live in model space = world, piece
 *     volumes follow the owning piece's effective world matrix). Rotate is a no-op with
 *     no gizmo while a collision target is set; Disabled volumes show no gizmo; locked
 *     owners show a dimmed, non-interactive gizmo.
 *
 * Texture conventions:
 *   - The primary texture is material.colorTexture when it resolves to an embedded
 *     texture, otherwise model.texture1. Images are decoded with rme::decodeTexture from
 *     TextureAsset::data; TextureImage rows are top-left origin, uploaded in that order so
 *     UV (0,0) addresses the top-left corner. A neutral procedural checkerboard is used
 *     when a texture is missing/unreadable and a HUD hint is shown.
 *   - TeamColor follows Recoil's S3O texture semantics: texture1.rgb is the
 *     diffuse colour and texture1.a is the team-colour mask; texture2.r is
 *     self-illumination (glow), texture2.g is reflectivity and texture2.a is
 *     the 1-bit opacity cutout. Without texture2 the team mask still applies
 *     and no glow/reflection is added.
 *
 * GL resources are only created/destroyed while the widget's context is current
 * (initializeGL / paintGL / destructor). Model/texture edits merely flag CPU-side
 * signatures, so setModel() is safe before the widget is shown or without a context.
 */

namespace rme::renderer {

namespace {

// ---------------------------------------------------------------------------
// Constants & small helpers
// ---------------------------------------------------------------------------

constexpr int kAxisPixels = 90;                 // gizmo axis handle length in logical px
constexpr float kRingRadiusPx = 84.0f;          // rotation ring radius in logical px
constexpr float kCenterRotateRingPx = 22.0f;    // screen-rotation center handle radius
constexpr float kRingHitRadiusPx = 7.0f;
constexpr float kAxisHitRadiusPx = 8.0f;
constexpr float kCenterHitRadiusPx = 12.0f;
constexpr float kAxisHitMinPx = 8.0f;
constexpr float kMarkerHitRadiusPx = 10.0f;
constexpr int kRotateRingSegments = 64;
constexpr float kMinScaleMagnitude = 0.01f;
constexpr float kMaxScaleMagnitude = 1.0e6f;
constexpr float kOutlinePixelsSelected = 2.2f;
constexpr float kOutlinePixelsActive = 3.0f;

enum class DragKind { None, Orbit, Pan, FreeLook, Gizmo, BoxSelect, ClickPending };
enum class GizmoTargetKind { None, Piece, Collision };

struct LineVertex {
    float x, y, z;
    float r, g, b, a;
};

struct OverlayVertex {
    float x, y;
    float r, g, b, a;
};

struct Theme {
    bool dark = true;
    Vec4 gridMinor;
    Vec4 gridMajor;
    Vec4 axisX, axisY, axisZ;
    Vec4 wire;         // pure wireframe mode colour
    Vec4 wireOverlay;  // wire overlay on top of filled surfaces
    Vec4 ghostFill;    // Collision-mode translucent solid
    Vec4 ghostWire;    // Collision-mode ghost wireframe
    Vec4 tintSelected;
    Vec4 tintActive;
    Vec4 outlineSelected;
    Vec4 outlineActive;
    Vec4 collisionUnit;
    Vec4 collisionSelection;
    Vec4 collisionPiece;
    Vec4 collisionHighlight;
    Vec4 boundsSphere;
    Vec4 boundsBox;
    Vec4 boundsManual;
    Vec4 normalsLine;
    Vec4 pivotAll;
    Vec4 pivotSelected;
    Vec4 pivotActive;
    Vec4 pivotOverride;
    Vec4 marker;
    Vec4 markerSelected;
    Vec4 markerActive;
    Vec4 gizmoX, gizmoY, gizmoZ, gizmoCenter, gizmoLocked;
    Vec3 labelX, labelY, labelZ;
};

Theme makeTheme(bool dark) {
    Theme t{};
    t.dark = dark;
    if (dark) {
        t.gridMinor = Vec4(0.32f, 0.35f, 0.41f, 0.42f);
        t.gridMajor = Vec4(0.46f, 0.50f, 0.58f, 0.66f);
        t.axisX = Vec4(0.95f, 0.34f, 0.34f, 0.95f);
        t.axisY = Vec4(0.36f, 0.86f, 0.44f, 0.95f);
        t.axisZ = Vec4(0.36f, 0.60f, 1.00f, 0.95f);
        t.wire = Vec4(0.78f, 0.84f, 0.92f, 1.0f);
        t.wireOverlay = Vec4(0.95f, 0.97f, 1.00f, 0.55f);
        t.ghostFill = Vec4(0.48f, 0.60f, 0.78f, 0.15f);
        t.ghostWire = Vec4(0.62f, 0.74f, 0.90f, 0.24f);
        t.tintSelected = Vec4(1.00f, 0.55f, 0.12f, 1.0f);
        t.tintActive = Vec4(1.00f, 0.84f, 0.22f, 1.0f);
        t.outlineSelected = Vec4(1.00f, 0.60f, 0.14f, 0.95f);
        t.outlineActive = Vec4(1.00f, 0.90f, 0.30f, 1.0f);
        t.collisionUnit = Vec4(1.00f, 0.62f, 0.16f, 0.95f);
        t.collisionSelection = Vec4(0.95f, 0.40f, 0.95f, 0.95f);
        t.collisionPiece = Vec4(0.26f, 0.86f, 0.78f, 0.88f);
        t.collisionHighlight = Vec4(1.00f, 0.96f, 0.40f, 1.0f);
        t.boundsSphere = Vec4(0.36f, 0.70f, 1.00f, 0.90f);
        t.boundsBox = Vec4(0.62f, 0.82f, 1.00f, 0.85f);
        t.boundsManual = Vec4(0.82f, 0.52f, 1.00f, 0.95f);
        t.normalsLine = Vec4(1.00f, 0.85f, 0.25f, 0.85f);
        t.pivotAll = Vec4(0.95f, 0.80f, 0.48f, 0.80f);
        t.pivotSelected = Vec4(1.00f, 0.55f, 0.12f, 0.98f);
        t.pivotActive = Vec4(1.00f, 0.90f, 0.30f, 1.0f);
        t.pivotOverride = Vec4(0.30f, 0.95f, 1.00f, 1.0f);
        t.marker = Vec4(0.25f, 0.85f, 1.00f, 0.95f);
        t.markerSelected = Vec4(1.00f, 0.55f, 0.12f, 0.98f);
        t.markerActive = Vec4(1.00f, 0.90f, 0.30f, 1.0f);
        t.gizmoX = Vec4(0.95f, 0.30f, 0.34f, 1.0f);
        t.gizmoY = Vec4(0.36f, 0.84f, 0.44f, 1.0f);
        t.gizmoZ = Vec4(0.32f, 0.58f, 1.00f, 1.0f);
        t.gizmoCenter = Vec4(0.95f, 0.95f, 0.98f, 0.96f);
        t.gizmoLocked = Vec4(0.62f, 0.64f, 0.68f, 0.0f);
        t.labelX = Vec3(1.00f, 0.48f, 0.48f);
        t.labelY = Vec3(0.52f, 0.94f, 0.58f);
        t.labelZ = Vec3(0.52f, 0.72f, 1.00f);
    } else {
        t.gridMinor = Vec4(0.55f, 0.58f, 0.64f, 0.55f);
        t.gridMajor = Vec4(0.40f, 0.44f, 0.52f, 0.72f);
        t.axisX = Vec4(0.80f, 0.16f, 0.16f, 0.95f);
        t.axisY = Vec4(0.12f, 0.56f, 0.22f, 0.95f);
        t.axisZ = Vec4(0.14f, 0.36f, 0.82f, 0.95f);
        t.wire = Vec4(0.14f, 0.18f, 0.24f, 1.0f);
        t.wireOverlay = Vec4(0.05f, 0.07f, 0.10f, 0.55f);
        t.ghostFill = Vec4(0.24f, 0.32f, 0.46f, 0.14f);
        t.ghostWire = Vec4(0.18f, 0.26f, 0.40f, 0.26f);
        t.tintSelected = Vec4(0.98f, 0.48f, 0.05f, 1.0f);
        t.tintActive = Vec4(0.98f, 0.76f, 0.05f, 1.0f);
        t.outlineSelected = Vec4(0.95f, 0.46f, 0.04f, 0.95f);
        t.outlineActive = Vec4(0.98f, 0.78f, 0.08f, 1.0f);
        t.collisionUnit = Vec4(0.92f, 0.48f, 0.02f, 0.95f);
        t.collisionSelection = Vec4(0.78f, 0.18f, 0.78f, 0.95f);
        t.collisionPiece = Vec4(0.03f, 0.58f, 0.56f, 0.90f);
        t.collisionHighlight = Vec4(0.92f, 0.62f, 0.00f, 1.0f);
        t.boundsSphere = Vec4(0.10f, 0.42f, 0.86f, 0.92f);
        t.boundsBox = Vec4(0.22f, 0.50f, 0.82f, 0.88f);
        t.boundsManual = Vec4(0.56f, 0.20f, 0.82f, 0.95f);
        t.normalsLine = Vec4(0.82f, 0.50f, 0.02f, 0.90f);
        t.pivotAll = Vec4(0.78f, 0.45f, 0.06f, 0.85f);
        t.pivotSelected = Vec4(0.92f, 0.42f, 0.02f, 0.98f);
        t.pivotActive = Vec4(0.88f, 0.58f, 0.00f, 1.0f);
        t.pivotOverride = Vec4(0.00f, 0.48f, 0.72f, 1.0f);
        t.marker = Vec4(0.00f, 0.44f, 0.78f, 0.95f);
        t.markerSelected = Vec4(0.92f, 0.42f, 0.02f, 0.98f);
        t.markerActive = Vec4(0.88f, 0.58f, 0.00f, 1.0f);
        t.gizmoX = Vec4(0.82f, 0.16f, 0.20f, 1.0f);
        t.gizmoY = Vec4(0.12f, 0.58f, 0.22f, 1.0f);
        t.gizmoZ = Vec4(0.14f, 0.36f, 0.86f, 1.0f);
        t.gizmoCenter = Vec4(0.16f, 0.18f, 0.22f, 0.96f);
        t.gizmoLocked = Vec4(0.48f, 0.50f, 0.54f, 0.0f);
        t.labelX = Vec3(0.72f, 0.12f, 0.12f);
        t.labelY = Vec3(0.08f, 0.48f, 0.16f);
        t.labelZ = Vec3(0.08f, 0.30f, 0.72f);
    }
    return t;
}

Vec4 mixColor(const Vec4& a, const Vec4& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return Vec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                a.w + (b.w - a.w) * t);
}

Vec3 sanitizeVec3(const Vec3& v, const Vec3& fallback) {
    return (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) ? v : fallback;
}

Mat3 safeInverse3(const Mat3& m) {
    const float det = glm::determinant(m);
    if (!std::isfinite(det) || std::fabs(det) < 1e-18f) return Mat3(1.0f);
    const Mat3 inv = glm::inverse(m);
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) {
            if (!std::isfinite(inv[c][r])) return Mat3(1.0f);
        }
    }
    return inv;
}

float snapStep(const ViewportOptions& options) {
    return (std::isfinite(options.gridStep) && options.gridStep > 1e-4f) ? options.gridStep : 1.0f;
}

float snappedFromStart(float value, float start, float step) {
    if (!std::isfinite(value)) return start;
    return start + std::round((value - start) / step) * step;
}

float clampScaleMagnitude(float value, float startComponent, bool allowNegative) {
    if (!std::isfinite(value)) value = startComponent;
    if (!std::isfinite(value)) value = 1.0f;
    const float sign = (allowNegative && startComponent < 0.0f) ? -1.0f : 1.0f;
    if (startComponent == 0.0f) {
        return sign * std::clamp(std::fabs(value), kMinScaleMagnitude, kMaxScaleMagnitude);
    }
    // Crossing zero through the gizmo clamps at the minimum magnitude instead of
    // flipping sign or bouncing back up on the far side; negative scaling comes
    // from the model/inspector and its magnitude is preserved here.
    const float sameSign = value * sign;
    if (!(sameSign > 0.0f)) return sign * kMinScaleMagnitude;
    return sign * std::clamp(sameSign, kMinScaleMagnitude, kMaxScaleMagnitude);
}

float clampCollisionScale(float value, float startComponent) {
    if (!std::isfinite(value)) value = startComponent;
    if (!std::isfinite(value)) value = 1.0f;
    return std::clamp(value, kMinScaleMagnitude, kMaxScaleMagnitude);
}

uint64_t hashCombine(uint64_t seed, uint64_t value) {
    seed ^= value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
    return seed * 1099511628211ull;
}

uint64_t hashBytes(uint64_t h, const void* data, size_t size) {
    if (!data || size == 0) return h;
    const auto* p = static_cast<const uint8_t*>(data);
    size_t remaining = size;
    while (remaining >= 8) {
        uint64_t v = 0;
        std::memcpy(&v, p, 8);
        h = hashCombine(h, v);
        p += 8;
        remaining -= 8;
    }
    while (remaining-- > 0) {
        h ^= static_cast<uint64_t>(*p++);
        h *= 1099511628211ull;
    }
    return h;
}

uint64_t hashString(uint64_t h, const std::string& s) {
    h = hashCombine(h, static_cast<uint64_t>(s.size()));
    return hashBytes(h, s.data(), s.size());
}

uint64_t pieceSignature(const Piece& p) {
    uint64_t h = 1469598103934665603ull;
    h = hashCombine(h, (static_cast<uint64_t>(p.mesh.vertices.size()) << 32) ^
                           static_cast<uint64_t>(p.mesh.indices.size()));
    h = hashCombine(h, static_cast<uint64_t>(static_cast<int64_t>(p.material) + 1));
    h = hashCombine(h, p.marker ? 1u : 0u);
    h = hashBytes(h, p.mesh.vertices.data(), p.mesh.vertices.size() * sizeof(Vertex));
    h = hashBytes(h, p.mesh.indices.data(), p.mesh.indices.size() * sizeof(uint32_t));
    return h;
}

bool modelHasRenderableGeometry(const Model* model) {
    if (!model) return false;
    for (const Piece& p : model->pieces) {
        if (!p.marker && !p.mesh.vertices.empty() && p.mesh.indices.size() >= 3) return true;
    }
    return false;
}

uint64_t computeTextureSignature(const Model* model) {
    uint64_t h = 1469598103934665603ull;
    if (!model) return hashCombine(h, 0x9e3779b97f4a7c15ull);
    h = hashString(h, model->texture1);
    h = hashString(h, model->texture2);
    h = hashCombine(h, static_cast<uint64_t>(model->materials.size()));
    for (const Material& m : model->materials) h = hashString(h, m.colorTexture);
    h = hashCombine(h, static_cast<uint64_t>(model->textures.size()));
    for (const TextureAsset& a : model->textures) {
        h = hashString(h, a.name);
        h = hashString(h, a.originalPath);
        h = hashString(h, a.format);
        h = hashCombine(h, (static_cast<uint64_t>(a.width) << 32) ^ static_cast<uint64_t>(a.height));
        h = hashCombine(h, static_cast<uint64_t>(a.data.size()));
        h = hashBytes(h, a.data.data(), a.data.size());
    }
    return h;
}

// --- 2D pixel-space helpers (gizmo, markers, orientation indicator) ---

float dot2(const Vec2& a, const Vec2& b) {
    return a.x * b.x + a.y * b.y;
}

float length2(const Vec2& v) {
    return std::sqrt(v.x * v.x + v.y * v.y);
}

Vec2 normalize2(const Vec2& v, const Vec2& fallback = Vec2(1.0f, 0.0f)) {
    const float len = length2(v);
    if (len < 1e-5f) return fallback;
    return v / len;
}

float distPointSegment(const Vec2& p, const Vec2& a, const Vec2& b) {
    const Vec2 ab = b - a;
    const float len2 = dot2(ab, ab);
    if (len2 < 1e-8f) return length2(p - a);
    const float t = std::clamp(dot2(p - a, ab) / len2, 0.0f, 1.0f);
    return length2(p - (a + ab * t));
}

void addTri(std::vector<OverlayVertex>& out, const Vec2& a, const Vec2& b, const Vec2& c, const Vec4& col) {
    out.push_back({a.x, a.y, col.x, col.y, col.z, col.w});
    out.push_back({b.x, b.y, col.x, col.y, col.z, col.w});
    out.push_back({c.x, c.y, col.x, col.y, col.z, col.w});
}

void addThickSegment(std::vector<OverlayVertex>& out, const Vec2& a, const Vec2& b, float thickness,
                     const Vec4& col) {
    const Vec2 d = b - a;
    const float len = length2(d);
    if (len < 1e-4f) return;
    const Vec2 n(-d.y / len * (thickness * 0.5f), d.x / len * (thickness * 0.5f));
    const Vec2 p0 = a + n;
    const Vec2 p1 = a - n;
    const Vec2 p2 = b + n;
    const Vec2 p3 = b - n;
    addTri(out, p0, p1, p2, col);
    addTri(out, p2, p1, p3, col);
}

void addFilledCircle(std::vector<OverlayVertex>& out, const Vec2& center, float radius, const Vec4& col,
                     int segments = 20) {
    if (radius <= 0.0f) return;
    for (int i = 0; i < segments; ++i) {
        const float a0 = (2.0f * kPi * float(i)) / float(segments);
        const float a1 = (2.0f * kPi * float(i + 1)) / float(segments);
        const Vec2 p0(center.x + std::cos(a0) * radius, center.y + std::sin(a0) * radius);
        const Vec2 p1(center.x + std::cos(a1) * radius, center.y + std::sin(a1) * radius);
        addTri(out, center, p0, p1, col);
    }
}

void addCircleOutline(std::vector<OverlayVertex>& out, const Vec2& center, float radius, float thickness,
                      const Vec4& col, int segments = 40) {
    if (radius <= 0.0f) return;
    Vec2 prev(center.x + radius, center.y);
    for (int i = 1; i <= segments; ++i) {
        const float a = (2.0f * kPi * float(i)) / float(segments);
        const Vec2 cur(center.x + std::cos(a) * radius, center.y + std::sin(a) * radius);
        addThickSegment(out, prev, cur, thickness, col);
        prev = cur;
    }
}

void addRectFilled(std::vector<OverlayVertex>& out, const Vec2& center, float halfW, float halfH, const Vec4& col) {
    const Vec2 a(center.x - halfW, center.y - halfH);
    const Vec2 b(center.x + halfW, center.y - halfH);
    const Vec2 c(center.x + halfW, center.y + halfH);
    const Vec2 d(center.x - halfW, center.y + halfH);
    addTri(out, a, b, c, col);
    addTri(out, a, c, d, col);
}

void addRectOutline(std::vector<OverlayVertex>& out, const Vec2& center, float halfW, float halfH, float thickness,
                    const Vec4& col) {
    const Vec2 a(center.x - halfW, center.y - halfH);
    const Vec2 b(center.x + halfW, center.y - halfH);
    const Vec2 c(center.x + halfW, center.y + halfH);
    const Vec2 d(center.x - halfW, center.y + halfH);
    addThickSegment(out, a, b, thickness, col);
    addThickSegment(out, b, c, thickness, col);
    addThickSegment(out, c, d, thickness, col);
    addThickSegment(out, d, a, thickness, col);
}

void addDiamond(std::vector<OverlayVertex>& out, const Vec2& center, float radius, bool filled, float thickness,
                const Vec4& col) {
    const Vec2 a(center.x, center.y - radius);
    const Vec2 b(center.x + radius, center.y);
    const Vec2 c(center.x, center.y + radius);
    const Vec2 d(center.x - radius, center.y);
    if (filled) {
        addTri(out, a, b, c, col);
        addTri(out, a, c, d, col);
    } else {
        addThickSegment(out, a, b, thickness, col);
        addThickSegment(out, b, c, thickness, col);
        addThickSegment(out, c, d, thickness, col);
        addThickSegment(out, d, a, thickness, col);
    }
}

void addCross(std::vector<OverlayVertex>& out, const Vec2& center, float radius, float thickness, const Vec4& col) {
    addThickSegment(out, Vec2(center.x - radius, center.y), Vec2(center.x + radius, center.y), thickness, col);
    addThickSegment(out, Vec2(center.x, center.y - radius), Vec2(center.x, center.y + radius), thickness, col);
}

// Arrowhead pointing along `dir` (normalized) with its tip at `tip`.
void addArrowHead(std::vector<OverlayVertex>& out, const Vec2& tip, const Vec2& dir, float length, float halfWidth,
                  const Vec4& col) {
    const Vec2 base = tip - dir * length;
    const Vec2 n(-dir.y, dir.x);
    addTri(out, tip, base + n * halfWidth, base - n * halfWidth, col);
}

// --- Renderer diagnostic test geometry (clip-space triangle and 3D cube) ---

void appendDiagnosticTriangle(std::vector<LineVertex>& out) {
    // Bottom-left screen corner in clip space, independent of camera matrices.
    out.push_back({-0.92f, -0.88f, 0.0f, 1.00f, 0.25f, 0.25f, 1.0f});
    out.push_back({-0.42f, -0.88f, 0.0f, 0.25f, 1.00f, 0.35f, 1.0f});
    out.push_back({-0.67f, -0.46f, 0.0f, 0.30f, 0.45f, 1.00f, 1.0f});
}

void appendDiagnosticCube(std::vector<LineVertex>& out) {
    const float h = 0.65f;
    const Vec3 p[8] = {
        {-h, -h, -h}, {h, -h, -h}, {h, h, -h}, {-h, h, -h},
        {-h, -h, h},  {h, -h, h},  {h, h, h},  {-h, h, h},
    };
    const int faces[6][4] = {
        {0, 1, 2, 3}, {4, 7, 6, 5}, {0, 4, 5, 1},
        {3, 2, 6, 7}, {0, 3, 7, 4}, {1, 5, 6, 2},
    };
    const Vec4 colors[6] = {
        Vec4(1.0f, 0.35f, 0.30f, 1.0f), Vec4(0.30f, 0.85f, 0.45f, 1.0f),
        Vec4(0.35f, 0.55f, 1.00f, 1.0f), Vec4(0.95f, 0.80f, 0.25f, 1.0f),
        Vec4(0.80f, 0.40f, 0.95f, 1.0f), Vec4(0.25f, 0.85f, 0.90f, 1.0f),
    };
    auto push = [&out](const Vec3& v, const Vec4& c) {
        out.push_back({v.x, v.y, v.z, c.x, c.y, c.z, c.w});
    };
    for (int f = 0; f < 6; ++f) {
        const Vec3& a = p[faces[f][0]];
        const Vec3& b = p[faces[f][1]];
        const Vec3& c = p[faces[f][2]];
        const Vec3& d = p[faces[f][3]];
        push(a, colors[f]);
        push(b, colors[f]);
        push(c, colors[f]);
        push(a, colors[f]);
        push(c, colors[f]);
        push(d, colors[f]);
    }
}

// ---------------------------------------------------------------------------
// GLSL 330 core shaders
// ---------------------------------------------------------------------------

const char* kMeshVertexSrc = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aTexCoord;
uniform mat4 uModel;
uniform mat4 uViewProj;
uniform mat3 uNormalMatrix;
out vec3 vWorldPos;
out vec3 vWorldNormal;
out vec2 vTexCoord;
void main() {
    vec4 world = uModel * vec4(aPosition, 1.0);
    vWorldPos = world.xyz;
    vWorldNormal = uNormalMatrix * aNormal;
    vTexCoord = aTexCoord;
    gl_Position = uViewProj * world;
}
)GLSL";

const char* kMeshFragmentSrc = R"GLSL(#version 330 core
in vec3 vWorldPos;
in vec3 vWorldNormal;
in vec2 vTexCoord;
uniform sampler2D uTex1;
uniform sampler2D uTex2;
uniform int uHasTex1;
uniform int uHasTex2;
uniform int uShading; // 0 = lit, 1 = unlit, 2 = normal colour, 3 = TeamColor lit
uniform vec4 uBaseColor;
uniform vec3 uTintColor;
uniform float uTintStrength;
uniform vec3 uTeamColor;
uniform vec3 uLightDir; // normalized direction towards the light
uniform float uAmbient;
uniform float uDiffuse;
out vec4 FragColor;
void main() {
    vec3 n = vWorldNormal;
    float nlen = length(n);
    n = nlen > 1e-8 ? n / nlen : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing) n = -n; // two-sided lighting

    vec3 baseRgb = uBaseColor.rgb;
    vec4 t1 = vec4(1.0);
    if (uHasTex1 == 1) {
        t1 = texture(uTex1, vTexCoord);
        // Solid/unlit passes pass a white base; tinted bases modulate the texture.
        baseRgb *= t1.rgb;
    }
    // Recoil S3O opacity comes from texture2.a (1-bit cutout); texture1.a is
    // the team-colour mask and must not be used as opacity.
    if (uHasTex2 == 1) {
        if (texture(uTex2, vTexCoord).a < 0.5) discard;
    }

    vec3 color;
    if (uShading == 2) {
        color = n * 0.5 + 0.5;
    } else if (uShading == 1) {
        color = baseRgb;
    } else {
        vec3 litBase = baseRgb;
        vec3 emissive = vec3(0.0);
        if (uShading == 3) {
            // Recoil S3O material: texture1.a = team mask, texture2.r = glow,
            // texture2.g = reflectivity.
            float teamMask = clamp(t1.a, 0.0, 1.0);
            float lum = dot(baseRgb, vec3(0.299, 0.587, 0.114));
            vec3 teamTone = uTeamColor * (0.35 + 0.95 * lum);
            litBase = mix(baseRgb, teamTone, teamMask);
            if (uHasTex2 == 1) {
                vec4 t2 = texture(uTex2, vTexCoord);
                emissive += baseRgb * clamp(t2.r, 0.0, 1.0) * 0.65;
                emissive += vec3(1.0) * clamp(t2.g, 0.0, 1.0) * 0.18;
            }
        }
        float ndl = max(dot(n, uLightDir), 0.0);
        float light = uAmbient + uDiffuse * ndl;
        color = litBase * light + emissive;
    }

    color = mix(color, uTintColor, clamp(uTintStrength, 0.0, 1.0));
    FragColor = vec4(max(color, vec3(0.0)), uBaseColor.a);
}
)GLSL";

const char* kOutlineVertexSrc = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
uniform mat4 uModel;
uniform mat4 uViewProj;
uniform mat3 uNormalMatrix;
uniform float uOutlineWidth; // world units
void main() {
    vec4 world = uModel * vec4(aPosition, 1.0);
    vec3 n = uNormalMatrix * aNormal;
    float len = length(n);
    n = len > 1e-6 ? n / len : vec3(0.0, 1.0, 0.0);
    world.xyz += n * uOutlineWidth;
    gl_Position = uViewProj * world;
}
)GLSL";

const char* kSolidColorFragmentSrc = R"GLSL(#version 330 core
uniform vec4 uColor;
out vec4 FragColor;
void main() {
    FragColor = uColor;
}
)GLSL";

const char* kLineVertexSrc = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec4 aColor;
uniform mat4 uViewProj;
out vec4 vColor;
void main() {
    vColor = aColor;
    gl_Position = uViewProj * vec4(aPosition, 1.0);
}
)GLSL";

const char* kVertexColorFragmentSrc = R"GLSL(#version 330 core
in vec4 vColor;
out vec4 FragColor;
void main() {
    FragColor = vColor;
}
)GLSL";

const char* kOverlayVertexSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec4 aColor;
uniform vec2 uViewportSize;
out vec4 vColor;
void main() {
    vec2 ndc = vec2((aPosition.x / uViewportSize.x) * 2.0 - 1.0,
                    1.0 - (aPosition.y / uViewportSize.y) * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    vColor = aColor;
}
)GLSL";

const char* kOverlayFragmentSrc = R"GLSL(#version 330 core
in vec4 vColor;
out vec4 FragColor;
void main() {
    FragColor = vColor;
}
)GLSL";

// ---------------------------------------------------------------------------
// Program / GPU data holders
// ---------------------------------------------------------------------------

struct MeshProgram {
    GLuint id = 0;
    GLint uModel = -1, uViewProj = -1, uNormalMatrix = -1, uShading = -1, uBaseColor = -1;
    GLint uTex1 = -1, uTex2 = -1, uHasTex1 = -1, uHasTex2 = -1;
    GLint uTintColor = -1, uTintStrength = -1, uTeamColor = -1, uLightDir = -1, uAmbient = -1, uDiffuse = -1;
};

struct OutlineProgram {
    GLuint id = 0;
    GLint uModel = -1, uViewProj = -1, uNormalMatrix = -1, uOutlineWidth = -1, uColor = -1;
};

struct LineProgram {
    GLuint id = 0;
    GLint uViewProj = -1;
};

struct OverlayProgram {
    GLuint id = 0;
    GLint uViewportSize = -1;
};

struct TextureEntry {
    bool found = false;
    bool decoded = false;
    std::string assetName;
    std::string error;
    TextureImage image;
    GLuint glId = 0;
};

struct GpuPiece {
    uint64_t signature = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ebo = 0;
    GLsizei indexCount = 0;
};

struct RingPoint {
    Vec2 p{0.0f, 0.0f};
    bool ok = false;
};

struct ResolvedGizmo {
    bool show = false;
    bool interactive = false;
    bool dimmed = false;
    EditorTool mode = EditorTool::Select;
    GizmoTargetKind kind = GizmoTargetKind::None;
    bool collision = false;
    CollisionEditTarget collisionTarget = CollisionEditTarget::None;
    PieceId piece = kInvalidPiece;
    std::vector<PieceId> pieces;
    CollisionVolume volume;
    Vec3 origin{0.0f};
    Mat3 basis{1.0f};
};

struct GizmoDraw {
    bool visible = false;
    bool interactive = false;
    bool dimmed = false;
    EditorTool mode = EditorTool::Select;
    bool collision = false;
    bool showPlaneHandles = false;
    Vec3 origin{0.0f};
    Mat3 basis{1.0f};
    Vec2 originPx{0.0f, 0.0f};
    float axisLenWorld = 1.0f;
    Vec2 axisEnd[3]{};
    bool axisOk[3]{false, false, false};
    std::array<PlaneHandleQuad, 3> planeQuads;
    std::array<std::vector<RingPoint>, 3> rings;
    bool ringAny[3]{false, false, false};
    float ringRadiusWorld = 1.0f;
};

struct GizmoDragState {
    bool active = false;
    GizmoTargetKind kind = GizmoTargetKind::None;
    EditorTool mode = EditorTool::Select;
    GizmoHandle handle = GizmoHandle::None;
    PieceId piece = kInvalidPiece;
    std::vector<PieceId> pieces;
    CollisionEditTarget collisionTarget = CollisionEditTarget::None;
    Vec2 pressMouse{0.0f, 0.0f};
    Vec2 lastMouse{0.0f, 0.0f};
    bool moved = false;

    Vec3 originStart{0.0f};
    Mat3 basis{1.0f};
    Vec3 planeNormal{0.0f, 0.0f, -1.0f}; // camera forward at press
    Vec3 pressPlaneHit{0.0f};
    bool pressPlaneHitValid = false;
    bool axisParamValid = false;
    float axisParam0 = 0.0f;
    float axisLenWorld = 1.0f;
    Vec2 originPx{0.0f, 0.0f};
    Vec2 axisEndPx[3]{};

    // Rotate
    Vec3 rotAxis{1.0f, 0.0f, 0.0f};
    Vec3 rotRefDir{1.0f, 0.0f, 0.0f};
    float rawRotationAngleRad = 0.0f;
    float appliedRotationAngleRad = 0.0f;
    float appliedRotationAngleDegrees = 0.0f;
    RotateSnapMode rotationSnapMode = RotateSnapMode::Free;
    float rotationSnapStepDegrees = 0.0f;

    // Piece transform
    Transform startTransform;
    Transform currentTransform;
    std::vector<PieceTransformChange> currentChanges;
    Mat3 invParentLinear{1.0f};
    Quat parentRot{1.0f, 0.0f, 0.0f, 0.0f};

    // Pivot
    Vec3 startPivot{0.0f};
    Vec3 currentPivot{0.0f};
    std::unordered_map<PieceId, Vec3> startPivots;
    std::vector<PiecePivotChange> currentPivotChanges;
    bool snapActive = false;
    Vec3 snapPoint{0.0f};
    PieceId snapPiece = kInvalidPiece;
    uint32_t snapVertex = 0;

    // Collision
    CollisionVolume startVolume;
    CollisionVolume currentVolume;
    Mat3 invOwnerLinear{1.0f};
};

struct InputState {
    DragKind drag = DragKind::None;
    Qt::MouseButton button = Qt::NoButton;
    Vec2 lastPos{0.0f, 0.0f};
    Vec2 pressPos{0.0f, 0.0f};
    Vec2 boxStart{0.0f, 0.0f};
    Vec2 boxCurrent{0.0f, 0.0f};
    Qt::KeyboardModifiers boxMods = Qt::NoModifier;
    bool boxMoved = false;
    GizmoDragState gizmo;
};

struct PrimaryTexResult {
    GLuint texId = 0;
    bool usable = false;
    bool missing = false;
    std::string missingRef;
};

struct AxisLabel {
    float x = 0.0f;
    float y = 0.0f;
    QString text;
    QColor color;
};

struct ObjectLabel {
    float x = 0.0f;
    float y = 0.0f;
    QString text;
    QColor color;
    QColor background;
};

} // namespace

// ===========================================================================
// ViewportWidget::Impl
// ===========================================================================

struct ViewportWidget::Impl {
    ViewportWidget* host_ = nullptr;
    QSurfaceFormat requestedFormat_;

    // --- data (non-owning) ---
    const Model* model_ = nullptr;
    const AnimationPose* pose_ = nullptr;
    std::vector<PieceId> selectedPieces_;
    std::unordered_set<PieceId> selectedSet_;
    PieceId activePiece_ = kInvalidPiece;

    // --- settings ---
    RenderMode renderMode_ = RenderMode::Solid;
    ToolManager* tools_ = nullptr;
    ToolManager fallbackTools_;
    int toolListenerId_ = 0;
    RotationMode rotationMode_ = RotationMode::IndividualOrigins;
    bool gizmoLocal_ = false;
    bool gizmoVisible_ = true;
    ViewportOptions options_;

    // --- selection helpers ---
    PieceId selectedVertexPiece_ = kInvalidPiece;
    int selectedVertexIndex_ = -1;
    PieceId hoveredPivot_ = kInvalidPiece;
    Vec2 hoverPivotScreen_{0.0f, 0.0f};
    QString hoverPivotLabel_;

    // --- camera ---
    Camera camera_;
    std::optional<FixedView> fixedView_;
    Camera freeCamera_; // snapshot restored when toggling an active fixed view off
    bool initialFrameDone_ = false;
    bool pendingInitialFrame_ = false;
    bool pendingInitialFrameNatural_ = false;
    bool lastModelHadGeometry_ = false;

    // --- snap status ---
    bool snapCtrl_ = false;
    bool snapShift_ = false;
    bool snapStateValid_ = false;
    MoveSnapMode lastSnapMode_ = MoveSnapMode::Free;
    float lastSnapStep_ = 0.0f;
    bool rotateSnapStateValid_ = false;
    RotateSnapMode lastRotateSnapMode_ = RotateSnapMode::Free;
    float lastRotateSnapStep_ = 0.0f;

    // --- orientation indicator hover ---
    std::optional<FixedView> hoveredOrientationView_;

    // --- collision editing ---
    CollisionEditTarget collisionTarget_ = CollisionEditTarget::None;
    PieceId collisionPiece_ = kInvalidPiece;

    // --- preview overrides ---
    PoseOverrides overrides_;
    bool collisionOverride_ = false;
    CollisionEditTarget collisionOverrideTarget_ = CollisionEditTarget::None;
    PieceId collisionOverridePiece_ = kInvalidPiece;
    CollisionVolume collisionOverrideVolume_;

    // --- input ---
    InputState input_;
    FpsCameraController fpsController_;
    FpsInputHandler fpsInput_;
    QElapsedTimer flyClock_;
    QTimer flyTimer_;
    GizmoHandle hoverHandle_ = GizmoHandle::None;
    Qt::CursorShape cursorShape_ = Qt::ArrowCursor;

    // --- GL resources (only touched with a current context) ---
    bool glFunctionsReady_ = false;
    bool glResourcesReady_ = false;
    MeshProgram meshProg_;
    OutlineProgram outlineProg_;
    LineProgram lineProg_;
    OverlayProgram overlayProg_;
    GLuint placeholderTex_ = 0;
    GLuint lineVao_ = 0;
    GLuint lineVbo_ = 0;
    GLuint overlayVao_ = 0;
    GLuint overlayVbo_ = 0;
    std::vector<GLuint> pendingDeleteTextures_;
    std::unordered_map<PieceId, GpuPiece> gpuPieces_;
    std::unordered_map<std::string, TextureEntry> textures_;
    bool texturesNeedRebuild_ = true;
    uint64_t textureSignature_ = 0;
    bool geometryDirty_ = true;
    const Model* lastGeometryModel_ = nullptr;

    // --- HUD ---
    QString hudHint_;
    std::vector<AxisLabel> axisLabels_;
    std::vector<ObjectLabel> objectLabels_;
    QElapsedTimer fpsClock_;
    QTimer fpsTimer_;
    double smoothedFps_ = 0.0;
    bool fpsHasSample_ = false;
    QString fpsText_;

    // --- diagnostics / fallback ---
    QLabel* errorOverlay_ = nullptr;
    bool contextFailureLogged_ = false;
    bool firstFrameLogged_ = false;
    int loggedGpuMeshCount_ = -1;
    int drawCalls_ = 0;
    QString lastGlError_;

    void logMessage(const char* level, const QString& message) {
        const QString lvl = QString::fromLatin1(level);
        if (lvl == QStringLiteral("error"))
            qCritical().noquote() << "Viewport:" << message;
        else if (lvl == QStringLiteral("warning"))
            qWarning().noquote() << "Viewport:" << message;
        else
            qInfo().noquote() << "Viewport:" << message;
        if (host_) emit host_->diagnosticMessage(lvl, message);
    }

    void showGraphicsError(ViewportWidget* q, const QString& message) {
        if (!errorOverlay_) {
            errorOverlay_ = new QLabel(q);
            errorOverlay_->setObjectName(QStringLiteral("rmeViewportError"));
            errorOverlay_->setAlignment(Qt::AlignCenter);
            errorOverlay_->setWordWrap(true);
            errorOverlay_->setMargin(24);
            errorOverlay_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            errorOverlay_->setStyleSheet(QStringLiteral(
                "QLabel { background-color: #16191f; color: #e6e8ec; font-size: 13px; }"));
        }
        errorOverlay_->setGeometry(q->rect());
        errorOverlay_->setText(message);
        errorOverlay_->show();
        errorOverlay_->raise();
    }

    void hideGraphicsError() {
        if (errorOverlay_ && errorOverlay_->isVisible()) errorOverlay_->hide();
    }

    static int gpuMeshCount(const std::unordered_map<PieceId, GpuPiece>& pieces) {
        int count = 0;
        for (const auto& kv : pieces) {
            if (kv.second.vao != 0 && kv.second.indexCount > 0) ++count;
        }
        return count;
    }

    static QString glVersionString(QOpenGLFunctions_3_3_Core& gl, GLenum name) {
        const auto* s = reinterpret_cast<const char*>(gl.glGetString(name));
        return s ? QString::fromUtf8(s) : QStringLiteral("(null)");
    }

    static QString profileName(QSurfaceFormat::OpenGLContextProfile profile) {
        switch (profile) {
            case QSurfaceFormat::CoreProfile: return QStringLiteral("Core");
            case QSurfaceFormat::CompatibilityProfile: return QStringLiteral("Compatibility");
            default: return QStringLiteral("NoProfile");
        }
    }

    static QString renderableTypeName(QSurfaceFormat::RenderableType type) {
        switch (type) {
            case QSurfaceFormat::OpenGL: return QStringLiteral("OpenGL");
            case QSurfaceFormat::OpenGLES: return QStringLiteral("OpenGLES");
            default: return QStringLiteral("Default");
        }
    }

    static QString glErrorName(GLenum error) {
        switch (error) {
            case GL_INVALID_ENUM: return QStringLiteral("GL_INVALID_ENUM");
            case GL_INVALID_VALUE: return QStringLiteral("GL_INVALID_VALUE");
            case GL_INVALID_OPERATION: return QStringLiteral("GL_INVALID_OPERATION");
            case GL_STACK_OVERFLOW: return QStringLiteral("GL_STACK_OVERFLOW");
            case GL_STACK_UNDERFLOW: return QStringLiteral("GL_STACK_UNDERFLOW");
            case GL_OUT_OF_MEMORY: return QStringLiteral("GL_OUT_OF_MEMORY");
            case GL_INVALID_FRAMEBUFFER_OPERATION: return QStringLiteral("GL_INVALID_FRAMEBUFFER_OPERATION");
            default: return QStringLiteral("GL_ERROR_0x%1").arg(static_cast<quint32>(error), 0, 16);
        }
    }

    void drainGlErrors(QOpenGLFunctions_3_3_Core& gl, const char* stage, bool forceLog, bool logClean = false) {
        QStringList errors;
        for (int i = 0; i < 32; ++i) {
            const GLenum error = gl.glGetError();
            if (error == GL_NO_ERROR) break;
            errors << glErrorName(error);
        }
        if (errors.isEmpty()) {
            lastGlError_.clear();
            if (logClean) {
                logMessage("info", QStringLiteral("OpenGL errors after %1: none").arg(QString::fromLatin1(stage)));
            }
            return;
        }
        const QString key = errors.join(QStringLiteral(", "));
        if (forceLog || key != lastGlError_) {
            lastGlError_ = key;
            logMessage("error", QStringLiteral("OpenGL error after %1: %2").arg(QString::fromLatin1(stage), key));
        }
    }

    // -----------------------------------------------------------------------
    // State helpers
    // -----------------------------------------------------------------------

    EditorTool activeTool() const {
        return tools_ ? tools_->activeTool() : fallbackTools_.activeTool();
    }

    MoveSnapSettings moveSnapSettings() const {
        MoveSnapSettings s;
        s.standardStep = options_.standardMoveStep;
        s.fineStep = options_.fineMoveStep;
        s.gridStep = options_.gridStep;
        s.gridSnapEnabled = options_.gridSnap;
        return s;
    }

    MoveSnapMode currentMoveSnapMode() const {
        return resolveMoveSnapMode(snapCtrl_, snapShift_, moveSnapSettings());
    }

    float currentMoveSnapStep() const {
        return rme::renderer::moveSnapStep(currentMoveSnapMode(), moveSnapSettings());
    }

    void notifyMoveSnapChanged(ViewportWidget* q) {
        const MoveSnapMode mode = currentMoveSnapMode();
        const float step = currentMoveSnapStep();
        if (snapStateValid_ && mode == lastSnapMode_ && std::fabs(step - lastSnapStep_) <= 1e-6f) return;
        snapStateValid_ = true;
        lastSnapMode_ = mode;
        lastSnapStep_ = step;
        if (q) emit q->moveSnapChanged(mode, step);
    }

    RotateSnapSettings rotateSnapSettings() const {
        RotateSnapSettings s;
        s.standardStepDegrees = options_.rotationSnapStep;
        s.fineStepDegrees = options_.fineRotationSnapStep;
        return s;
    }

    RotateSnapMode currentRotateSnapMode() const {
        return resolveRotateSnapMode(snapCtrl_, snapShift_);
    }

    float currentRotateSnapStep() const {
        const RotateSnapMode mode = currentRotateSnapMode();
        if (mode == RotateSnapMode::Free) return 0.0f;
        return rme::renderer::rotateSnapStepDegrees(mode, rotateSnapSettings());
    }

    void notifyRotateSnapChanged(ViewportWidget* q) {
        const RotateSnapMode mode = currentRotateSnapMode();
        const float step = currentRotateSnapStep();
        if (rotateSnapStateValid_ && mode == lastRotateSnapMode_ &&
            std::fabs(step - lastRotateSnapStep_) <= 1e-6f) {
            return;
        }
        rotateSnapStateValid_ = true;
        lastRotateSnapMode_ = mode;
        lastRotateSnapStep_ = step;
        if (q) emit q->rotateSnapChanged(mode, step);
    }

    QString rotationHudText() const {
        const GizmoDragState& g = input_.gizmo;
        if (input_.drag != DragKind::Gizmo || !g.active || g.kind != GizmoTargetKind::Piece ||
            g.mode != EditorTool::Rotate) {
            return QString();
        }
        const QString angle = QString::number(g.appliedRotationAngleDegrees, 'f', 2);
        switch (g.rotationSnapMode) {
            case RotateSnapMode::Free:
                return QStringLiteral("Угол: %1°  Шаг: свободно").arg(angle);
            case RotateSnapMode::Standard:
                return QStringLiteral("Угол: %1°  Шаг: %2° (Ctrl)")
                    .arg(angle, QString::number(g.rotationSnapStepDegrees, 'f', 1));
            case RotateSnapMode::Fine:
                return QStringLiteral("Угол: %1°  Шаг: %2° (Shift)")
                    .arg(angle, QString::number(g.rotationSnapStepDegrees, 'f', 1));
        }
        return QString();
    }

    void updateFpsSample() {
        if (!options_.showFpsCounter) return;
        if (!fpsClock_.isValid()) {
            fpsClock_.start();
        } else {
            const qint64 elapsedNs = fpsClock_.nsecsElapsed();
            fpsClock_.restart();
            if (elapsedNs > 0) {
                const double instantFps = 1.0 / (static_cast<double>(elapsedNs) * 1.0e-9);
                if (!fpsHasSample_) {
                    smoothedFps_ = instantFps;
                    fpsHasSample_ = true;
                } else {
                    smoothedFps_ = smoothedFps_ * 0.85 + instantFps * 0.15;
                }
            }
        }
        const double shown = std::isfinite(smoothedFps_) ? std::max(0.0, smoothedFps_) : 0.0;
        fpsText_ = QStringLiteral("FPS: %1").arg(shown, 0, 'f', 1);
    }

    void setSnapModifiers(ViewportWidget* q, bool ctrl, bool shift) {
        if (snapCtrl_ == ctrl && snapShift_ == shift) return;
        snapCtrl_ = ctrl;
        snapShift_ = shift;
        notifyMoveSnapChanged(q);
        notifyRotateSnapChanged(q);
    }

    void leaveFixedView() {
        if (!fixedView_) return;
        fixedView_.reset();
        freeCamera_ = camera_;
    }

    void enterFixedView(ViewportWidget* q, FixedView view) {
        pendingInitialFrameNatural_ = false;
        if (fixedView_ && *fixedView_ == view) {
            // Toggling the active fixed view off restores the free camera mode.
            fixedView_.reset();
            camera_ = freeCamera_;
        } else {
            if (!fixedView_) freeCamera_ = camera_;
            fixedView_ = view;
            camera_.setFixedView(view);
            camera_.setOrthographic(true);
        }
        hoverHandle_ = GizmoHandle::None;
        hoveredOrientationView_.reset();
        clearHoverPivot();
        applyCursor(q);
        if (q) {
            q->update();
            emit q->cameraChanged();
        }
    }

    void attachToolManager(ViewportWidget* q, ToolManager* manager) {
        if (tools_ && toolListenerId_ != 0) tools_->removeListener(toolListenerId_);
        toolListenerId_ = 0;
        tools_ = manager ? manager : &fallbackTools_;
        toolListenerId_ = tools_->addListener([this, q](EditorTool, EditorTool) {
            handleToolChanged(q);
        });
    }

    void detachToolManager() {
        if (tools_ && toolListenerId_ != 0) tools_->removeListener(toolListenerId_);
        toolListenerId_ = 0;
        tools_ = nullptr;
    }

    void clearHoverPivot() {
        hoveredPivot_ = kInvalidPiece;
        hoverPivotLabel_.clear();
    }

    bool isFpsNavigationActive() const {
        return input_.drag == DragKind::FreeLook;
    }

    void finishFpsNavigation(ViewportWidget* q) {
        fpsInput_.endCapture();
        flyTimer_.stop();
        fpsInput_.clearKeys();
        fpsController_.resetSpeed();
        if (input_.drag == DragKind::FreeLook) {
            input_.drag = DragKind::None;
            input_.button = Qt::NoButton;
        }
        if (q) {
            setSnapModifiers(q, false, false);
            if (QWidget::mouseGrabber() == q) q->releaseMouse();
        }
    }

    void cancelFpsOnFocusLoss(ViewportWidget* q) {
        if (!isFpsNavigationActive() && !fpsInput_.isCapturing()) return;
        setSnapModifiers(q, false, false);
        const bool canceled = cancelInteractionInternal(q, true);
        hoverHandle_ = GizmoHandle::None;
        clearHoverPivot();
        hoveredOrientationView_.reset();
        if (q) {
            applyCursor(q);
            q->update();
            if (canceled) emit q->interactionCanceled();
        }
    }

    void handleToolChanged(ViewportWidget* q) {
        const bool hadPreview = overrides_.hasTransform || overrides_.hasPivot ||
                                !overrides_.transformOverrides.empty() || !overrides_.pivotOverrides.empty() ||
                                input_.drag == DragKind::Gizmo || input_.drag == DragKind::BoxSelect ||
                                input_.drag == DragKind::ClickPending;
        cancelInteractionInternal(q, true);
        if (q && QWidget::mouseGrabber() == q) q->releaseMouse();
        hoverHandle_ = GizmoHandle::None;
        hoveredOrientationView_.reset();
        clearHoverPivot();
        applyCursor(q);
        q->update();
        if (hadPreview) emit q->interactionCanceled();
    }

    bool cancelInteractionInternal(ViewportWidget* q, bool cancelCameraDrag) {
        bool canceled = false;
        switch (input_.drag) {
            case DragKind::Gizmo:
                cancelGizmoDrag();
                canceled = true;
                break;
            case DragKind::BoxSelect:
            case DragKind::ClickPending:
                input_.drag = DragKind::None;
                input_.button = Qt::NoButton;
                input_.boxMoved = false;
                canceled = true;
                break;
            case DragKind::Orbit:
            case DragKind::Pan:
                if (cancelCameraDrag) {
                    input_.drag = DragKind::None;
                    input_.button = Qt::NoButton;
                    canceled = true;
                }
                break;
            case DragKind::FreeLook:
                if (cancelCameraDrag) {
                    finishFpsNavigation(q);
                    canceled = true;
                }
                break;
            case DragKind::None:
                break;
        }
        if (cancelCameraDrag && fpsInput_.isCapturing()) {
            finishFpsNavigation(q);
            canceled = true;
        }
        const bool hadOverrides = overrides_.hasTransform || overrides_.hasPivot ||
                                  !overrides_.transformOverrides.empty() || !overrides_.pivotOverrides.empty();
        if (input_.drag != DragKind::Gizmo) clearOverrides();
        if (canceled || hadOverrides) {
            hoverHandle_ = GizmoHandle::None;
            clearHoverPivot();
            if (q) {
                applyCursor(q);
                q->update();
            }
        }
        return canceled || hadOverrides;
    }

    void clearOverrides() {
        overrides_ = PoseOverrides{};
        collisionOverride_ = false;
        collisionOverrideTarget_ = CollisionEditTarget::None;
        collisionOverridePiece_ = kInvalidPiece;
        collisionOverrideVolume_ = CollisionVolume{};
    }

    void cancelGizmoDragState() {
        input_.gizmo = GizmoDragState{};
        if (input_.drag == DragKind::Gizmo) input_.drag = DragKind::None;
        input_.button = Qt::NoButton;
    }

    void setTransformOverrides(const std::vector<PieceTransformChange>& changes) {
        overrides_.transformOverrides.clear();
        overrides_.hasTransform = false;
        overrides_.transformPiece = kInvalidPiece;
        for (const PieceTransformChange& change : changes) {
            if (change.id == kInvalidPiece) continue;
            overrides_.transformOverrides[change.id] = change.transform;
        }
    }

    Vec3 selectionAveragePivot(const SceneEval& eval, const std::vector<PieceId>& ids) const {
        Vec3 sum(0.0f);
        int count = 0;
        for (PieceId id : ids) {
            if (!eval.find(id)) continue;
            sum += piecePivotWorld(eval, id);
            ++count;
        }
        if (count <= 0) return Vec3(0.0f);
        return sum / static_cast<float>(count);
    }

    bool pivotMarkerVisible(const EvaluatedPiece& ep, bool isSelected) const {
        if (!options_.showPivots) return false;
        if (!ep.visible && !isSelected) return false;
        if (options_.pivotDisplayMode == PivotDisplayMode::Hidden) return false;
        if (options_.pivotDisplayMode == PivotDisplayMode::SelectedOnly) return isSelected;
        return true;
    }

    PieceId hitTestPivotMarker(const SceneEval& eval, const Vec2& mouse, int vw, int vh) const {
        PieceId best = kInvalidPiece;
        float bestDist = kMarkerHitRadiusPx + 1.0f;
        float bestDepth = std::numeric_limits<float>::infinity();
        for (const EvaluatedPiece& ep : eval.pieces) {
            const bool isActive = ep.id == activePiece_;
            const bool isSelected = isActive || selectedSet_.count(ep.id) != 0;
            if (!pivotMarkerVisible(ep, isSelected)) continue;
            const ScreenPoint sp = camera_.project(piecePivotWorld(eval, ep.id), vw, vh);
            if (!sp.visible) continue;
            const float dx = sp.x - mouse.x;
            const float dy = sp.y - mouse.y;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist > kMarkerHitRadiusPx) continue;
            const bool betterScreen = dist < bestDist - 0.01f;
            const bool tieCloserToCamera = std::fabs(dist - bestDist) <= 0.01f && sp.ndcZ < bestDepth;
            if (best == kInvalidPiece || betterScreen || tieCloserToCamera) {
                bestDist = dist;
                bestDepth = sp.ndcZ;
                best = ep.id;
            }
        }
        return best;
    }

    CollisionVolume effectiveVolume(const Model& model, CollisionEditTarget target, PieceId piece, bool& valid) const {
        valid = true;
        if (collisionOverride_ && collisionOverrideTarget_ == target && collisionOverridePiece_ == piece) {
            return collisionOverrideVolume_;
        }
        switch (target) {
            case CollisionEditTarget::UnitCollision:
                return model.unitCollision;
            case CollisionEditTarget::SelectionVolume:
                return model.selectionCollision;
            case CollisionEditTarget::PieceCollision: {
                const Piece* p = model.findPiece(piece);
                if (!p) {
                    valid = false;
                    return CollisionVolume{};
                }
                return p->collision;
            }
            case CollisionEditTarget::None:
                break;
        }
        valid = false;
        return CollisionVolume{};
    }

    Vec3 piecePivotWorld(const SceneEval& eval, PieceId piece) const {
        return evaluatedPiecePivotWorld(eval, overrides_, piece);
    }

    // -----------------------------------------------------------------------
    // Gizmo placement & geometry
    // -----------------------------------------------------------------------

    ResolvedGizmo resolveGizmo(const SceneEval& eval, const Model* model) const {
        ResolvedGizmo rg;
        const EditorTool mode = activeTool();
        if (!model || !gizmoVisible_ || !options_.showTransformGizmo || mode == EditorTool::Select ||
            mode == EditorTool::BoxSelect) {
            return rg;
        }
        const CollisionEditTarget ct = collisionTarget_;

        if (ct != CollisionEditTarget::None && mode != EditorTool::EditPivot) {
            if (mode == EditorTool::Rotate) return rg; // collision volumes cannot rotate
            if (mode == EditorTool::Move || mode == EditorTool::Scale) {
                bool valid = false;
                const CollisionVolume vol = effectiveVolume(*model, ct, collisionPiece_, valid);
                if (!valid || !vol.enabled()) return rg; // Disabled volumes show no gizmo
                bool locked = false;
                PieceId owner = kInvalidPiece;
                if (ct == CollisionEditTarget::PieceCollision) {
                    owner = collisionPiece_;
                    const EvaluatedPiece* ep = eval.find(owner);
                    const Piece* p = model->findPiece(owner);
                    if (!ep || !p) return rg;
                    locked = p->locked;
                    rg.origin = Vec3(ep->worldMatrix * Vec4(vol.offsets, 1.0f));
                    rg.basis = basisFromMatrixColumns(ep->worldMatrix);
                } else {
                    rg.origin = vol.offsets; // model space == world
                    rg.basis = Mat3(1.0f);
                }
                rg.show = true;
                rg.mode = mode;
                rg.kind = GizmoTargetKind::Collision;
                rg.collision = true;
                rg.collisionTarget = ct;
                rg.piece = owner;
                rg.volume = vol;
                rg.interactive = !locked;
                rg.dimmed = locked;
                return rg;
            }
        }

        std::vector<PieceId> targets;
        for (PieceId id : selectedPieces_) {
            const Piece* piece = model->findPiece(id);
            if (!piece || !eval.find(id)) continue;
            if (std::find(targets.begin(), targets.end(), id) == targets.end()) targets.push_back(id);
        }
        PieceId primary = activePiece_;
        if (targets.empty() && primary != kInvalidPiece && model->findPiece(primary) && eval.find(primary)) {
            targets.push_back(primary);
        }
        if (targets.empty()) return rg;
        if (std::find(targets.begin(), targets.end(), primary) == targets.end()) primary = targets.front();
        const EvaluatedPiece* primaryEp = eval.find(primary);
        if (!primaryEp || !primaryEp->piece) return rg;

        bool anyLocked = false;
        for (PieceId id : targets) {
            const Piece* piece = model->findPiece(id);
            if (!piece || piece->locked) {
                anyLocked = true;
                break;
            }
        }
        rg.show = true;
        rg.kind = GizmoTargetKind::Piece;
        rg.piece = primary;
        rg.pieces = targets;
        rg.mode = mode;
        rg.interactive = !anyLocked;
        rg.dimmed = anyLocked;
        if (mode == EditorTool::EditPivot) {
            rg.origin = piecePivotWorld(eval, primary);
            rg.basis = gizmoBasisForMode(primaryEp->worldMatrix, gizmoLocal_, false);
        } else if (mode == EditorTool::Move) {
            rg.origin = selectionAveragePivot(eval, targets);
            rg.basis = gizmoBasisForMode(primaryEp->worldMatrix, gizmoLocal_, false);
        } else if (mode == EditorTool::Rotate) {
            if (rotationMode_ == RotationMode::WorldOrigin) {
                rg.origin = Vec3(0.0f);
            } else if (rotationMode_ == RotationMode::ActiveObject) {
                rg.origin = piecePivotWorld(eval, primary);
            } else {
                rg.origin = selectionAveragePivot(eval, targets);
            }
            rg.basis = gizmoBasisForMode(primaryEp->worldMatrix, gizmoLocal_, false);
        } else if (mode == EditorTool::Scale) {
            rg.origin = selectionAveragePivot(eval, targets);
            // Scale is always along the piece's local axes (legacy behaviour).
            rg.basis = gizmoBasisForMode(primaryEp->worldMatrix, false, true);
        }
        return rg;
    }

    GizmoDraw buildGizmoDraw(const Camera& cam, int vw, int vh, const ResolvedGizmo& rg) const {
        GizmoDraw d;
        if (!rg.show) return d;
        d.visible = true;
        d.interactive = rg.interactive;
        d.dimmed = rg.dimmed;
        d.mode = rg.mode;
        d.collision = rg.collision;
        d.origin = rg.origin;
        d.basis = rg.basis;
        const ScreenPoint o = cam.project(rg.origin, vw, vh);
        if (!o.visible) {
            d.visible = false;
            return d;
        }
        d.originPx = Vec2(o.x, o.y);
        float wpp = cam.worldPerPixel(rg.origin, vh);
        if (!std::isfinite(wpp) || wpp <= 0.0f) wpp = 0.01f;
        d.axisLenWorld = wpp * float(kAxisPixels);
        if (!std::isfinite(d.axisLenWorld) || d.axisLenWorld <= 0.0f) d.axisLenWorld = 1.0f;

        for (int i = 0; i < 3; ++i) {
            const Vec3 c = rg.basis[i];
            const float len = glm::length(c);
            if (len > 1e-8f && std::isfinite(len)) {
                d.basis[i] = c / len;
            } else {
                d.basis[i] = Vec3(0.0f);
                d.basis[i][i] = 1.0f;
            }
        }
        for (int i = 0; i < 3; ++i) {
            const ScreenPoint e = cam.project(rg.origin + d.basis[i] * d.axisLenWorld, vw, vh);
            d.axisEnd[i] = Vec2(e.x, e.y);
            d.axisOk[i] = e.visible;
        }
        if (d.mode == EditorTool::Move || d.mode == EditorTool::EditPivot) {
            d.showPlaneHandles = true;
            d.planeQuads = projectPlaneHandles(cam, rg.origin, d.basis, d.axisLenWorld, vw, vh);
        }
        if (d.mode == EditorTool::Rotate && !d.collision) {
            d.ringRadiusWorld = d.axisLenWorld * (kRingRadiusPx / float(kAxisPixels));
            for (int axis = 0; axis < 3; ++axis) {
                const Vec3 n = d.basis[axis];
                const Vec3 u = d.basis[(axis + 1) % 3];
                Vec3 v = glm::cross(n, u);
                const float vl = glm::length(v);
                v = vl > 1e-6f ? v / vl : Vec3(0.0f, 1.0f, 0.0f);
                auto& ring = d.rings[axis];
                ring.resize(kRotateRingSegments + 1);
                bool any = false;
                for (int s = 0; s <= kRotateRingSegments; ++s) {
                    const float a = (2.0f * kPi * float(s)) / float(kRotateRingSegments);
                    const Vec3 world = rg.origin + (u * std::cos(a) + v * std::sin(a)) * d.ringRadiusWorld;
                    const ScreenPoint sp = cam.project(world, vw, vh);
                    ring[static_cast<size_t>(s)].p = Vec2(sp.x, sp.y);
                    ring[static_cast<size_t>(s)].ok = sp.visible;
                }
                for (int s = 0; s < kRotateRingSegments; ++s) {
                    if (ring[static_cast<size_t>(s)].ok && ring[static_cast<size_t>(s + 1)].ok) {
                        any = true;
                        break;
                    }
                }
                d.ringAny[axis] = any;
            }
        }
        return d;
    }

    GizmoHandle hitTestGizmo(const GizmoDraw& d, const Vec2& mouse) const {
        if (!d.visible || !d.interactive) return GizmoHandle::None;
        if (d.mode == EditorTool::Rotate) {
            const float dist = length2(mouse - d.originPx);
            if (std::fabs(dist - kCenterRotateRingPx) <= 6.0f) return GizmoHandle::Center;
        } else if (length2(mouse - d.originPx) <= kCenterHitRadiusPx) {
            return GizmoHandle::Center;
        }
        static constexpr GizmoHandle kHandles[3] = {GizmoHandle::X, GizmoHandle::Y, GizmoHandle::Z};
        float bestDist = kAxisHitRadiusPx;
        GizmoHandle best = GizmoHandle::None;
        if (d.mode == EditorTool::Rotate) {
            for (int axis = 0; axis < 3; ++axis) {
                const auto& ring = d.rings[axis];
                float axisBest = std::numeric_limits<float>::max();
                for (size_t s = 0; s + 1 < ring.size(); ++s) {
                    if (!ring[s].ok || !ring[s + 1].ok) continue;
                    axisBest = std::min(axisBest, distPointSegment(mouse, ring[s].p, ring[s + 1].p));
                }
                if (axisBest < bestDist) {
                    bestDist = axisBest;
                    best = kHandles[axis];
                }
            }
            return best;
        }
        for (int axis = 0; axis < 3; ++axis) {
            if (!d.axisOk[axis]) continue;
            Vec2 end = d.axisEnd[axis];
            if (d.mode != EditorTool::Scale) {
                // Include the arrowhead that extends past the nominal handle end.
                const Vec2 dir = normalize2(end - d.originPx, Vec2(0.0f, 0.0f));
                end += dir * 10.0f;
            }
            const float dist = distPointSegment(mouse, d.originPx, end);
            if (dist < bestDist) {
                bestDist = dist;
                best = kHandles[axis];
            }
        }
        if (best != GizmoHandle::None) return best;
        if (d.showPlaneHandles) return hitTestPlaneHandles(d.planeQuads, mouse, 0.0f);
        return GizmoHandle::None;
    }

    // -----------------------------------------------------------------------
    // Resource lifecycle (context must be current)
    // -----------------------------------------------------------------------

    GLuint compileShader(QOpenGLFunctions_3_3_Core& gl, GLenum type, const char* source, const char* label) {
        const QString stage = (type == GL_VERTEX_SHADER) ? QStringLiteral("vertex") : QStringLiteral("fragment");
        const GLuint shader = gl.glCreateShader(type);
        if (!shader) {
            logMessage("error", QStringLiteral("glCreateShader failed for %1 (%2 shader)").arg(QString::fromLatin1(label), stage));
            return 0;
        }
        const GLchar* src = source;
        gl.glShaderSource(shader, 1, &src, nullptr);
        gl.glCompileShader(shader);
        GLint ok = GL_FALSE;
        gl.glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        GLint len = 0;
        gl.glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
        std::string info;
        if (len > 1) {
            info.resize(static_cast<size_t>(len));
            GLsizei written = 0;
            gl.glGetShaderInfoLog(shader, len, &written, info.data());
            info.resize(static_cast<size_t>(std::max(0, static_cast<int>(written))));
        }
        QString logText = QString::fromStdString(info).trimmed();
        if (logText.isEmpty()) logText = QStringLiteral("(empty)");
        logMessage(ok == GL_TRUE ? "info" : "error",
                   QStringLiteral("Shader compile [%1/%2]: %3. Full info log: %4")
                       .arg(QString::fromLatin1(label), stage,
                            ok == GL_TRUE ? QStringLiteral("OK") : QStringLiteral("FAILED"), logText));
        if (ok != GL_TRUE) {
            gl.glDeleteShader(shader);
            return 0;
        }
        return shader;
    }

    GLuint linkProgram(QOpenGLFunctions_3_3_Core& gl, const char* vsSrc, const char* fsSrc, const char* label) {
        const GLuint vs = compileShader(gl, GL_VERTEX_SHADER, vsSrc, label);
        if (!vs) return 0;
        const GLuint fs = compileShader(gl, GL_FRAGMENT_SHADER, fsSrc, label);
        if (!fs) {
            gl.glDeleteShader(vs);
            return 0;
        }
        const GLuint prog = gl.glCreateProgram();
        if (!prog) {
            gl.glDeleteShader(vs);
            gl.glDeleteShader(fs);
            logMessage("error", QStringLiteral("glCreateProgram failed for %1").arg(QString::fromLatin1(label)));
            return 0;
        }
        gl.glAttachShader(prog, vs);
        gl.glAttachShader(prog, fs);
        gl.glLinkProgram(prog);
        gl.glDeleteShader(vs);
        gl.glDeleteShader(fs);
        GLint ok = GL_FALSE;
        gl.glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        GLint len = 0;
        gl.glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &len);
        std::string info;
        if (len > 1) {
            info.resize(static_cast<size_t>(len));
            GLsizei written = 0;
            gl.glGetProgramInfoLog(prog, len, &written, info.data());
            info.resize(static_cast<size_t>(std::max(0, static_cast<int>(written))));
        }
        QString logText = QString::fromStdString(info).trimmed();
        if (logText.isEmpty()) logText = QStringLiteral("(empty)");
        logMessage(ok == GL_TRUE ? "info" : "error",
                   QStringLiteral("Program link [%1]: %2. Full info log: %3")
                       .arg(QString::fromLatin1(label),
                            ok == GL_TRUE ? QStringLiteral("OK") : QStringLiteral("FAILED"), logText));
        if (ok != GL_TRUE) {
            gl.glDeleteProgram(prog);
            return 0;
        }
        return prog;
    }

    static GLint uniformLoc(QOpenGLFunctions_3_3_Core& gl, GLuint prog, const char* name) {
        return gl.glGetUniformLocation(prog, name);
    }

    static GLuint createTextureFromImage(QOpenGLFunctions_3_3_Core& gl, const TextureImage& img) {
        if (!img.valid()) return 0;
        GLuint id = 0;
        gl.glGenTextures(1, &id);
        if (!id) return 0;
        gl.glBindTexture(GL_TEXTURE_2D, id);
        gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img.width, img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         img.rgba.data());
        gl.glGenerateMipmap(GL_TEXTURE_2D);
        gl.glBindTexture(GL_TEXTURE_2D, 0);
        // Restore the default row alignment for other users of the context (QPainter
        // glyph atlases and Qt's own texture uploads assume 4-byte alignment).
        gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        return id;
    }

    void destroyGpuPiece(QOpenGLFunctions_3_3_Core& gl, GpuPiece& g) {
        if (g.vao) gl.glDeleteVertexArrays(1, &g.vao);
        if (g.vbo) gl.glDeleteBuffers(1, &g.vbo);
        if (g.ebo) gl.glDeleteBuffers(1, &g.ebo);
        g = GpuPiece{};
    }

    void cleanupGl(QOpenGLFunctions_3_3_Core& gl) {
        for (auto& kv : gpuPieces_) destroyGpuPiece(gl, kv.second);
        gpuPieces_.clear();
        for (auto& kv : textures_) {
            if (kv.second.glId) gl.glDeleteTextures(1, &kv.second.glId);
            kv.second.glId = 0;
        }
        for (GLuint id : pendingDeleteTextures_) {
            if (id) gl.glDeleteTextures(1, &id);
        }
        pendingDeleteTextures_.clear();
        if (placeholderTex_) {
            gl.glDeleteTextures(1, &placeholderTex_);
            placeholderTex_ = 0;
        }
        if (meshProg_.id) gl.glDeleteProgram(meshProg_.id);
        if (outlineProg_.id) gl.glDeleteProgram(outlineProg_.id);
        if (lineProg_.id) gl.glDeleteProgram(lineProg_.id);
        if (overlayProg_.id) gl.glDeleteProgram(overlayProg_.id);
        meshProg_ = MeshProgram{};
        outlineProg_ = OutlineProgram{};
        lineProg_ = LineProgram{};
        overlayProg_ = OverlayProgram{};
        if (lineVao_) gl.glDeleteVertexArrays(1, &lineVao_);
        if (lineVbo_) gl.glDeleteBuffers(1, &lineVbo_);
        if (overlayVao_) gl.glDeleteVertexArrays(1, &overlayVao_);
        if (overlayVbo_) gl.glDeleteBuffers(1, &overlayVbo_);
        lineVao_ = lineVbo_ = overlayVao_ = overlayVbo_ = 0;
        gl.glBindVertexArray(0);
        gl.glUseProgram(0);
        glResourcesReady_ = false;
    }

    void initializeGl(QOpenGLFunctions_3_3_Core& gl, ViewportWidget* q) {
        // A (re)created context invalidates all previously created GL objects.
        glResourcesReady_ = false;
        firstFrameLogged_ = false;
        loggedGpuMeshCount_ = -1;
        drawCalls_ = 0;
        lastGlError_.clear();
        meshProg_ = MeshProgram{};
        outlineProg_ = OutlineProgram{};
        lineProg_ = LineProgram{};
        overlayProg_ = OverlayProgram{};
        placeholderTex_ = 0;
        lineVao_ = lineVbo_ = overlayVao_ = overlayVbo_ = 0;
        pendingDeleteTextures_.clear();
        gpuPieces_.clear(); // old VAOs/VBOs died with the previous context
        geometryDirty_ = true; // rebuild GPU geometry in the new context
        lastGeometryModel_ = nullptr;
        for (auto& kv : textures_) kv.second.glId = 0; // CPU images stay, re-upload lazily

        const QSurfaceFormat requested = requestedFormat_;
        logMessage("info", QStringLiteral("Renderer initialization: Qt platform=%1, requested OpenGL %2.%3 %4, renderable=%5, samples=%6")
                               .arg(QGuiApplication::platformName())
                               .arg(requested.majorVersion())
                               .arg(requested.minorVersion())
                               .arg(profileName(requested.profile()))
                               .arg(renderableTypeName(requested.renderableType()))
                               .arg(requested.samples()));

        const bool ok = q->initializeOpenGLFunctions();
        glFunctionsReady_ = ok;
        if (!ok) {
            logMessage("error", QStringLiteral("Failed to resolve OpenGL 3.3 Core functions on Qt platform %1")
                                    .arg(QGuiApplication::platformName()));
            return;
        }
        const QSurfaceFormat fmt = q->context() ? q->context()->format() : QSurfaceFormat();
        logMessage("info", QStringLiteral("OpenGL context: vendor=%1; renderer=%2; version=%3; GLSL=%4; profile=%5 %6.%7; renderable=%8; samples=%9; depth=%10")
                               .arg(glVersionString(gl, GL_VENDOR), glVersionString(gl, GL_RENDERER),
                                    glVersionString(gl, GL_VERSION), glVersionString(gl, GL_SHADING_LANGUAGE_VERSION),
                                    profileName(fmt.profile()))
                               .arg(fmt.majorVersion())
                               .arg(fmt.minorVersion())
                               .arg(renderableTypeName(fmt.renderableType()))
                               .arg(fmt.samples())
                               .arg(fmt.depthBufferSize()));
        if (fmt.profile() != QSurfaceFormat::CoreProfile || fmt.majorVersion() < 3 ||
            (fmt.majorVersion() == 3 && fmt.minorVersion() < 3)) {
            logMessage("warning", QStringLiteral("Expected an OpenGL 3.3 Core profile context, got %1.%2 %3")
                                     .arg(fmt.majorVersion())
                                     .arg(fmt.minorVersion())
                                     .arg(profileName(fmt.profile())));
        }

        // --- programs ---
        meshProg_.id = linkProgram(gl, kMeshVertexSrc, kMeshFragmentSrc, "mesh");
        outlineProg_.id = linkProgram(gl, kOutlineVertexSrc, kSolidColorFragmentSrc, "outline");
        lineProg_.id = linkProgram(gl, kLineVertexSrc, kVertexColorFragmentSrc, "line");
        overlayProg_.id = linkProgram(gl, kOverlayVertexSrc, kOverlayFragmentSrc, "overlay2d");
        if (!meshProg_.id || !outlineProg_.id || !lineProg_.id || !overlayProg_.id) {
            logMessage("error", QStringLiteral("Shader setup failed; viewport rendering disabled"));
            cleanupGl(gl);
            return;
        }
        logMessage("success", QStringLiteral("Shaders compiled and linked: mesh, outline, line, overlay2d"));
        meshProg_.uModel = uniformLoc(gl, meshProg_.id, "uModel");
        meshProg_.uViewProj = uniformLoc(gl, meshProg_.id, "uViewProj");
        meshProg_.uNormalMatrix = uniformLoc(gl, meshProg_.id, "uNormalMatrix");
        meshProg_.uShading = uniformLoc(gl, meshProg_.id, "uShading");
        meshProg_.uBaseColor = uniformLoc(gl, meshProg_.id, "uBaseColor");
        meshProg_.uTex1 = uniformLoc(gl, meshProg_.id, "uTex1");
        meshProg_.uTex2 = uniformLoc(gl, meshProg_.id, "uTex2");
        meshProg_.uHasTex1 = uniformLoc(gl, meshProg_.id, "uHasTex1");
        meshProg_.uHasTex2 = uniformLoc(gl, meshProg_.id, "uHasTex2");
        meshProg_.uTintColor = uniformLoc(gl, meshProg_.id, "uTintColor");
        meshProg_.uTintStrength = uniformLoc(gl, meshProg_.id, "uTintStrength");
        meshProg_.uTeamColor = uniformLoc(gl, meshProg_.id, "uTeamColor");
        meshProg_.uLightDir = uniformLoc(gl, meshProg_.id, "uLightDir");
        meshProg_.uAmbient = uniformLoc(gl, meshProg_.id, "uAmbient");
        meshProg_.uDiffuse = uniformLoc(gl, meshProg_.id, "uDiffuse");
        outlineProg_.uModel = uniformLoc(gl, outlineProg_.id, "uModel");
        outlineProg_.uViewProj = uniformLoc(gl, outlineProg_.id, "uViewProj");
        outlineProg_.uNormalMatrix = uniformLoc(gl, outlineProg_.id, "uNormalMatrix");
        outlineProg_.uOutlineWidth = uniformLoc(gl, outlineProg_.id, "uOutlineWidth");
        outlineProg_.uColor = uniformLoc(gl, outlineProg_.id, "uColor");
        lineProg_.uViewProj = uniformLoc(gl, lineProg_.id, "uViewProj");
        overlayProg_.uViewportSize = uniformLoc(gl, overlayProg_.id, "uViewportSize");

        const struct {
            const char* program;
            const char* name;
            GLint location;
        } expectedUniforms[] = {
            {"mesh", "uModel", meshProg_.uModel}, {"mesh", "uViewProj", meshProg_.uViewProj},
            {"mesh", "uNormalMatrix", meshProg_.uNormalMatrix}, {"mesh", "uShading", meshProg_.uShading},
            {"mesh", "uBaseColor", meshProg_.uBaseColor}, {"mesh", "uTex1", meshProg_.uTex1},
            {"mesh", "uTex2", meshProg_.uTex2}, {"mesh", "uHasTex1", meshProg_.uHasTex1},
            {"mesh", "uHasTex2", meshProg_.uHasTex2}, {"mesh", "uTintColor", meshProg_.uTintColor},
            {"mesh", "uTintStrength", meshProg_.uTintStrength}, {"mesh", "uTeamColor", meshProg_.uTeamColor},
            {"mesh", "uLightDir", meshProg_.uLightDir}, {"mesh", "uAmbient", meshProg_.uAmbient},
            {"mesh", "uDiffuse", meshProg_.uDiffuse}, {"outline", "uModel", outlineProg_.uModel},
            {"outline", "uViewProj", outlineProg_.uViewProj},
            {"outline", "uNormalMatrix", outlineProg_.uNormalMatrix},
            {"outline", "uOutlineWidth", outlineProg_.uOutlineWidth},
            {"outline", "uColor", outlineProg_.uColor}, {"line", "uViewProj", lineProg_.uViewProj},
            {"overlay2d", "uViewportSize", overlayProg_.uViewportSize},
        };
        QStringList missingUniforms;
        for (const auto& u : expectedUniforms) {
            if (u.location < 0) missingUniforms << QStringLiteral("%1.%2").arg(QString::fromLatin1(u.program), QString::fromLatin1(u.name));
        }
        if (!missingUniforms.isEmpty()) {
            logMessage("warning", QStringLiteral("Uniforms not found (optimized out?): %1").arg(missingUniforms.join(QStringLiteral(", "))));
        }

        // --- procedural checkerboard placeholder ---
        TextureImage checker;
        checker.width = 64;
        checker.height = 64;
        checker.rgba.resize(static_cast<size_t>(checker.width) * static_cast<size_t>(checker.height) * 4);
        for (int y = 0; y < checker.height; ++y) {
            for (int x = 0; x < checker.width; ++x) {
                const bool light = ((x / 16) + (y / 16)) % 2 == 0;
                const float c = light ? 0.60f : 0.38f;
                const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(checker.width) + static_cast<size_t>(x)) * 4;
                checker.rgba[i + 0] = static_cast<uint8_t>(c * 235.0f);
                checker.rgba[i + 1] = static_cast<uint8_t>(c * 240.0f);
                checker.rgba[i + 2] = static_cast<uint8_t>(c * 250.0f);
                checker.rgba[i + 3] = 255;
            }
        }
        placeholderTex_ = createTextureFromImage(gl, checker);

        // --- dynamic vertex arrays: 3D coloured lines and 2D overlay ---
        gl.glGenVertexArrays(1, &lineVao_);
        gl.glGenBuffers(1, &lineVbo_);
        gl.glBindVertexArray(lineVao_);
        gl.glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
        gl.glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_STREAM_DRAW);
        gl.glEnableVertexAttribArray(0);
        gl.glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LineVertex),
                                 reinterpret_cast<const void*>(offsetof(LineVertex, x)));
        gl.glEnableVertexAttribArray(1);
        gl.glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(LineVertex),
                                 reinterpret_cast<const void*>(offsetof(LineVertex, r)));
        gl.glBindVertexArray(0);

        gl.glGenVertexArrays(1, &overlayVao_);
        gl.glGenBuffers(1, &overlayVbo_);
        gl.glBindVertexArray(overlayVao_);
        gl.glBindBuffer(GL_ARRAY_BUFFER, overlayVbo_);
        gl.glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_STREAM_DRAW);
        gl.glEnableVertexAttribArray(0);
        gl.glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(OverlayVertex),
                                 reinterpret_cast<const void*>(offsetof(OverlayVertex, x)));
        gl.glEnableVertexAttribArray(1);
        gl.glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(OverlayVertex),
                                 reinterpret_cast<const void*>(offsetof(OverlayVertex, r)));
        gl.glBindVertexArray(0);

        glResourcesReady_ = true;
        drainGlErrors(gl, "initializeGL", true, true);
        logMessage("success", QStringLiteral("Renderer initialized: OpenGL functions=OK, placeholder texture=%1, line VAO=%2, overlay VAO=%3")
                                  .arg(placeholderTex_ != 0)
                                  .arg(lineVao_ != 0)
                                  .arg(overlayVao_ != 0));
    }

    // -----------------------------------------------------------------------
    // Texture cache
    // -----------------------------------------------------------------------

    void rebuildTextureCache(const Model* model) {
        for (auto& kv : textures_) {
            if (kv.second.glId) pendingDeleteTextures_.push_back(kv.second.glId);
        }
        textures_.clear();
        if (!model) return;
        std::vector<std::string> refs;
        auto addRef = [&refs](const std::string& r) {
            if (!r.empty() && std::find(refs.begin(), refs.end(), r) == refs.end()) refs.push_back(r);
        };
        addRef(model->texture1);
        addRef(model->texture2);
        for (const Material& m : model->materials) addRef(m.colorTexture);
        for (const std::string& ref : refs) {
            TextureEntry entry;
            const TextureAsset* asset = findTexture(*model, ref);
            if (!asset) {
                entry.found = false;
                entry.error = "not found";
            } else {
                entry.found = true;
                entry.assetName = asset->name;
                if (asset->data.empty()) {
                    entry.error = "embedded image data is empty";
                } else {
                    Result<TextureImage> res = decodeTexture(asset->data, asset->name.empty() ? ref : asset->name);
                    if (res.ok()) {
                        entry.image = *res;
                        entry.decoded = entry.image.valid();
                        if (!entry.decoded) entry.error = "decoded image is invalid";
                    } else {
                        entry.error = res.diagnostics.empty() ? std::string("decode failed")
                                                              : res.diagnostics.front().message;
                    }
                }
            }
            textures_.emplace(ref, std::move(entry));
        }
    }

    void syncTextures(QOpenGLFunctions_3_3_Core& gl) {
        for (GLuint id : pendingDeleteTextures_) {
            if (id) gl.glDeleteTextures(1, &id);
        }
        pendingDeleteTextures_.clear();
        if (texturesNeedRebuild_) {
            rebuildTextureCache(model_);
            texturesNeedRebuild_ = false;
        }
        for (auto& kv : textures_) {
            TextureEntry& e = kv.second;
            if (e.decoded && e.glId == 0) e.glId = createTextureFromImage(gl, e.image);
        }
    }

    PrimaryTexResult resolvePrimaryTexture(const Model* model, const Piece& piece) const {
        PrimaryTexResult r;
        if (!model) return r;
        auto lookup = [this](const std::string& ref) -> const TextureEntry* {
            const auto it = textures_.find(ref);
            if (it == textures_.end()) return nullptr;
            return &it->second;
        };
        if (piece.material >= 0 && piece.material < static_cast<int>(model->materials.size())) {
            const Material& m = model->materials[static_cast<size_t>(piece.material)];
            if (!m.colorTexture.empty()) {
                const TextureEntry* e = lookup(m.colorTexture);
                if (e && e->decoded && e->glId != 0) {
                    r.texId = e->glId;
                    r.usable = true;
                    return r;
                }
                r.missing = true;
                r.missingRef = m.colorTexture;
            }
        }
        if (!model->texture1.empty()) {
            const TextureEntry* e = lookup(model->texture1);
            if (e && e->decoded && e->glId != 0) {
                r.texId = e->glId;
                r.usable = true;
                r.missing = false;
                r.missingRef.clear();
                return r;
            }
            if (!r.missing) {
                r.missing = true;
                r.missingRef = model->texture1;
            }
        }
        return r;
    }

    // -----------------------------------------------------------------------
    // GPU geometry cache
    // -----------------------------------------------------------------------

    static bool uploadGpuPiece(QOpenGLFunctions_3_3_Core& gl, const Mesh& mesh, GpuPiece& out) {
        if (mesh.vertices.empty() || mesh.indices.size() < 3) return false;
        const size_t vertexCount = mesh.vertices.size();
        std::vector<uint32_t> indices;
        indices.reserve(mesh.indices.size());
        for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            const uint32_t a = mesh.indices[t];
            const uint32_t b = mesh.indices[t + 1];
            const uint32_t c = mesh.indices[t + 2];
            if (a < vertexCount && b < vertexCount && c < vertexCount) {
                indices.push_back(a);
                indices.push_back(b);
                indices.push_back(c);
            }
        }
        if (indices.empty()) return false;

        struct PackedVertex {
            float px, py, pz, nx, ny, nz, u, v;
        };
        std::vector<PackedVertex> packed;
        packed.resize(vertexCount);
        for (size_t i = 0; i < vertexCount; ++i) {
            const Vertex& v = mesh.vertices[i];
            packed[i] = {v.position.x, v.position.y, v.position.z, v.normal.x, v.normal.y,
                         v.normal.z,     v.uv.x,       v.uv.y};
        }

        gl.glGenVertexArrays(1, &out.vao);
        gl.glGenBuffers(1, &out.vbo);
        gl.glGenBuffers(1, &out.ebo);
        if (!out.vao || !out.vbo || !out.ebo) {
            destroyStatic(gl, out);
            return false;
        }
        gl.glBindVertexArray(out.vao);
        gl.glBindBuffer(GL_ARRAY_BUFFER, out.vbo);
        gl.glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(packed.size() * sizeof(PackedVertex)),
                         packed.data(), GL_STATIC_DRAW);
        gl.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.ebo);
        gl.glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(uint32_t)),
                         indices.data(), GL_STATIC_DRAW);
        gl.glEnableVertexAttribArray(0);
        gl.glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVertex),
                                 reinterpret_cast<const void*>(offsetof(PackedVertex, px)));
        gl.glEnableVertexAttribArray(1);
        gl.glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVertex),
                                 reinterpret_cast<const void*>(offsetof(PackedVertex, nx)));
        gl.glEnableVertexAttribArray(2);
        gl.glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(PackedVertex),
                                 reinterpret_cast<const void*>(offsetof(PackedVertex, u)));
        gl.glBindVertexArray(0);
        gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
        out.indexCount = static_cast<GLsizei>(indices.size());
        return true;
    }

    static void destroyStatic(QOpenGLFunctions_3_3_Core& gl, GpuPiece& g) {
        if (g.vao) gl.glDeleteVertexArrays(1, &g.vao);
        if (g.vbo) gl.glDeleteBuffers(1, &g.vbo);
        if (g.ebo) gl.glDeleteBuffers(1, &g.ebo);
        g.vao = g.vbo = g.ebo = 0;
        g.indexCount = 0;
    }

    void syncGpuGeometry(QOpenGLFunctions_3_3_Core& gl) {
        if (!geometryDirty_ && lastGeometryModel_ == model_) return;
        geometryDirty_ = false;
        lastGeometryModel_ = model_;
        if (!model_) {
            for (auto& kv : gpuPieces_) destroyGpuPiece(gl, kv.second);
            gpuPieces_.clear();
            return;
        }
        for (auto it = gpuPieces_.begin(); it != gpuPieces_.end();) {
            if (!model_->findPiece(it->first)) {
                destroyGpuPiece(gl, it->second);
                it = gpuPieces_.erase(it);
            } else {
                ++it;
            }
        }
        for (const Piece& p : model_->pieces) {
            const bool empty = p.marker || p.mesh.vertices.empty() || p.mesh.indices.size() < 3;
            const auto it = gpuPieces_.find(p.id);
            if (empty) {
                if (it != gpuPieces_.end()) {
                    destroyGpuPiece(gl, it->second);
                    gpuPieces_.erase(it);
                }
                continue;
            }
            const uint64_t sig = pieceSignature(p);
            if (it != gpuPieces_.end() && it->second.signature == sig) continue;
            GpuPiece g;
            g.signature = sig;
            if (uploadGpuPiece(gl, p.mesh, g)) {
                if (it != gpuPieces_.end()) destroyGpuPiece(gl, it->second);
                gpuPieces_[p.id] = g;
            } else if (it != gpuPieces_.end()) {
                destroyGpuPiece(gl, it->second);
                it->second = GpuPiece{};
                it->second.signature = sig; // remember the broken mesh so we don't retry every frame
            } else {
                gpuPieces_[p.id] = g; // keeps signature, indexCount == 0, vao == 0
            }
        }
    }

    void syncResources(QOpenGLFunctions_3_3_Core& gl) {
        syncTextures(gl);
        syncGpuGeometry(gl);
    }

    // -----------------------------------------------------------------------
    // Framing / camera helpers
    // -----------------------------------------------------------------------

    static float widgetAspect(const ViewportWidget* q) {
        const int w = std::max(1, q->width());
        const int h = std::max(1, q->height());
        return static_cast<float>(w) / static_cast<float>(h);
    }

    void frameAll(const ViewportWidget* q) {
        const float aspect = widgetAspect(q);
        if (model_) {
            const SceneEval eval = evaluateScene(*model_, pose_, overrides_);
            BoundingBox b = evaluatedModelBounds(eval, true);
            if (!b.valid) b = evaluatedModelBounds(eval, false);
            if (!b.valid) b = effectiveBounds(*model_);
            if (b.valid) {
                const Vec3 c = b.center();
                camera_.frameSphere(c, std::max(b.radiusFrom(c), 0.05f), aspect);
                return;
            }
        }
        camera_.frameSphere(Vec3(0.0f), 1.0f, aspect);
    }

    void focusOnPiece(const ViewportWidget* q, PieceId piece) {
        if (!model_) return;
        const SceneEval eval = evaluateScene(*model_, pose_, overrides_);
        const EvaluatedPiece* ep = eval.find(piece);
        if (!ep || !ep->piece) {
            frameAll(q);
            return;
        }
        const float aspect = widgetAspect(q);
        BoundingBox b = evaluatedSubtreeBounds(eval, piece, true);
        if (!b.valid) b = evaluatedSubtreeBounds(eval, piece, false);
        if (b.valid) {
            const Vec3 c = b.center();
            camera_.frameSphere(c, std::max(b.radiusFrom(c), 0.05f), aspect);
            return;
        }
        // Empty / marker piece: frame its pivot using a modest radius relative to the model.
        const Vec3 pivot = piecePivotWorld(eval, piece);
        float radius = 0.5f;
        const BoundingBox mb = evaluatedModelBounds(eval, false);
        if (mb.valid) {
            const float mr = mb.radiusFrom(pivot);
            if (std::isfinite(mr) && mr > 1e-4f) radius = std::clamp(mr * 0.3f, 0.25f, 1000.0f);
        }
        camera_.frameSphere(pivot, radius, aspect);
    }

    void focusOnSelection(const ViewportWidget* q) {
        if (!model_) return;
        if (selectedPieces_.empty()) {
            frameAll(q);
            return;
        }
        const float aspect = widgetAspect(q);
        const SceneEval eval = evaluateScene(*model_, pose_, overrides_);
        BoundingBox bounds;
        BoundingBox pivotBox;
        bool anyEntry = false;
        for (PieceId id : selectedPieces_) {
            const EvaluatedPiece* ep = eval.find(id);
            if (!ep || !ep->piece) continue;
            anyEntry = true;
            BoundingBox b = evaluatedSubtreeBounds(eval, id, true);
            if (!b.valid) b = evaluatedSubtreeBounds(eval, id, false);
            if (b.valid) {
                bounds.expand(b);
            } else {
                pivotBox.expand(piecePivotWorld(eval, id));
            }
        }
        if (!anyEntry) {
            frameAll(q);
            return;
        }
        if (bounds.valid) {
            // Include selected empty markers alongside selected mesh geometry.
            if (pivotBox.valid) bounds.expand(pivotBox);
            const Vec3 c = bounds.center();
            camera_.frameSphere(c, std::max(bounds.radiusFrom(c), 0.05f), aspect);
            return;
        }
        if (pivotBox.valid) {
            const Vec3 c = pivotBox.center();
            float r = pivotBox.radiusFrom(c);
            const BoundingBox mb = evaluatedModelBounds(eval, false);
            if (mb.valid) r = std::max(r, std::min(mb.radiusFrom(c) * 0.3f, 1000.0f));
            camera_.frameSphere(c, std::max(r, 0.35f), aspect);
            return;
        }
        frameAll(q);
    }

    // -----------------------------------------------------------------------
    // Gizmo dragging
    // -----------------------------------------------------------------------

    static QString collisionDescription(EditorTool mode, CollisionEditTarget target) {
        const bool scale = mode == EditorTool::Scale;
        switch (target) {
            case CollisionEditTarget::UnitCollision:
                return scale ? QStringLiteral("Scale unit collision") : QStringLiteral("Move unit collision");
            case CollisionEditTarget::SelectionVolume:
                return scale ? QStringLiteral("Scale selection volume") : QStringLiteral("Move selection volume");
            case CollisionEditTarget::PieceCollision:
                return scale ? QStringLiteral("Scale piece collision") : QStringLiteral("Move piece collision");
            case CollisionEditTarget::None:
                break;
        }
        return scale ? QStringLiteral("Scale collision volume") : QStringLiteral("Move collision volume");
    }

    static QString transformDescription(EditorTool mode) {
        switch (mode) {
            case EditorTool::Move: return QStringLiteral("Move piece");
            case EditorTool::Rotate: return QStringLiteral("Rotate piece");
            case EditorTool::Scale: return QStringLiteral("Scale piece");
            case EditorTool::EditPivot: return QStringLiteral("Move pivot");
            case EditorTool::Select:
            case EditorTool::BoxSelect: break;
        }
        return QStringLiteral("Transform piece");
    }

    bool beginGizmoDrag(const Model& model, const AnimationPose* pose, const Vec2& mouse, int vw, int vh) {
        const SceneEval eval = evaluateScene(model, pose, overrides_);
        const ResolvedGizmo rg = resolveGizmo(eval, &model);
        const GizmoDraw d = buildGizmoDraw(camera_, vw, vh, rg);
        const GizmoHandle hit = hitTestGizmo(d, mouse);
        if (hit == GizmoHandle::None) return false;

        GizmoDragState g;
        g.active = true;
        g.kind = rg.kind;
        g.mode = rg.mode;
        g.handle = hit;
        g.piece = rg.piece;
        g.pieces = rg.pieces;
        if (g.pieces.empty() && rg.piece != kInvalidPiece) g.pieces.push_back(rg.piece);
        g.collisionTarget = rg.collisionTarget;
        g.pressMouse = mouse;
        g.lastMouse = mouse;
        g.originStart = rg.origin;
        g.basis = d.basis;
        g.axisLenWorld = d.axisLenWorld;
        g.originPx = d.originPx;
        for (int i = 0; i < 3; ++i) g.axisEndPx[i] = d.axisEnd[i];
        g.planeNormal = camera_.forward();
        if (!std::isfinite(g.planeNormal.x) || glm::length(g.planeNormal) < 1e-6f) {
            g.planeNormal = Vec3(0.0f, 0.0f, -1.0f);
        } else {
            g.planeNormal = glm::normalize(g.planeNormal);
        }

        const Ray pressRay = camera_.rayThroughPixel(mouse.x, mouse.y, vw, vh);
        g.pressPlaneHitValid = intersectRayPlane(pressRay, g.originStart, g.planeNormal, &g.pressPlaneHit);
        if (!g.pressPlaneHitValid) g.pressPlaneHit = g.originStart;

        const int axisIndex = axisIndexForHandle(hit);
        if (axisIndex >= 0) {
            float t0 = 0.0f;
            if (closestRayLineParam(pressRay, g.originStart, g.basis[axisIndex], &t0)) {
                g.axisParamValid = true;
                g.axisParam0 = t0;
            }
        }

        if (rg.kind == GizmoTargetKind::Piece) {
            const EvaluatedPiece* ep = eval.find(rg.piece);
            const Piece* piece = model.findPiece(rg.piece);
            if (!ep || !piece) return false;
            g.startTransform = sanitizeTransform(piece->transform);
            g.currentTransform = g.startTransform;
            Mat4 parentWorld(1.0f);
            if (piece->parent != kInvalidPiece) {
                if (const EvaluatedPiece* pep = eval.find(piece->parent)) parentWorld = pep->worldMatrix;
            }
            const Mat3 parentLinear(parentWorld);
            g.invParentLinear = safeInverse3(parentLinear);
            g.parentRot = rotationFromMatrix(parentWorld);
            for (PieceId id : g.pieces) {
                if (!eval.find(id)) return false;
                g.startPivots[id] = piecePivotWorld(eval, id);
            }
            g.startPivot = piecePivotWorld(eval, rg.piece);
            if (const auto it = g.startPivots.find(rg.piece); it != g.startPivots.end()) g.startPivot = it->second;
            g.currentPivot = g.startPivot;

            if (rg.mode == EditorTool::Rotate) {
                Vec3 axis = (hit == GizmoHandle::Center) ? g.planeNormal : g.basis[axisIndex];
                if (axisIndex < 0) axis = g.planeNormal;
                const float alen = glm::length(axis);
                axis = alen > 1e-8f ? axis / alen : Vec3(1.0f, 0.0f, 0.0f);
                g.rotAxis = axis;
                Vec3 planeHit;
                Vec3 refDir(0.0f);
                if (intersectRayPlane(pressRay, g.originStart, axis, &planeHit)) {
                    const Vec3 diff = planeHit - g.originStart;
                    const Vec3 perp = diff - axis * glm::dot(diff, axis);
                    if (glm::length(perp) > 1e-5f) refDir = glm::normalize(perp);
                }
                if (glm::length(refDir) < 1e-5f) {
                    // Fall back to the camera right/up projected into the rotation plane.
                    Vec3 right = camera_.right();
                    right -= axis * glm::dot(right, axis);
                    if (glm::length(right) < 1e-5f) {
                        right = camera_.up();
                        right -= axis * glm::dot(right, axis);
                    }
                    if (glm::length(right) > 1e-5f) refDir = glm::normalize(right);
                    else refDir = Vec3(1.0f, 0.0f, 0.0f);
                }
                g.rotRefDir = refDir;
                g.rotationSnapMode = currentRotateSnapMode();
                g.rotationSnapStepDegrees = currentRotateSnapStep();
            }
        } else if (rg.kind == GizmoTargetKind::Collision) {
            g.startVolume = rg.volume;
            g.currentVolume = rg.volume;
            if (rg.collisionTarget == CollisionEditTarget::PieceCollision) {
                const EvaluatedPiece* ownerEp = eval.find(rg.piece);
                if (!ownerEp) return false;
                const Mat3 ownerLinear = glm::mat3(ownerEp->worldMatrix);
                g.invOwnerLinear = safeInverse3(ownerLinear);
            } else {
                g.invOwnerLinear = Mat3(1.0f);
            }
        } else {
            return false;
        }

        input_.gizmo = g;
        input_.drag = DragKind::Gizmo;
        input_.button = Qt::LeftButton;
        input_.pressPos = mouse;
        input_.lastPos = mouse;
        hoverHandle_ = hit;
        return true;
    }

    // Computes the world-space movement along a gizmo axis line from the press ray
    // to the current ray. Returns false if the drag cannot be resolved.
    static bool axisDragDistance(const Ray& ray, const GizmoDragState& g, int axisIndex, Vec3* worldDelta) {
        const Vec3 axis = g.basis[axisIndex];
        float t = 0.0f;
        if (g.axisParamValid && closestRayLineParam(ray, g.originStart, axis, &t)) {
            *worldDelta = axis * (t - g.axisParam0);
            return true;
        }
        Vec3 hit;
        if (g.pressPlaneHitValid && intersectRayPlane(ray, g.originStart, g.planeNormal, &hit)) {
            const float d = glm::dot(hit - g.pressPlaneHit, axis);
            *worldDelta = axis * d;
            return true;
        }
        return false;
    }

    static MoveConstraint moveConstraintForHandle(GizmoHandle handle) {
        switch (handle) {
            case GizmoHandle::X: return MoveConstraint::AxisX;
            case GizmoHandle::Y: return MoveConstraint::AxisY;
            case GizmoHandle::Z: return MoveConstraint::AxisZ;
            case GizmoHandle::PlaneXY: return MoveConstraint::PlaneXY;
            case GizmoHandle::PlaneXZ: return MoveConstraint::PlaneXZ;
            case GizmoHandle::PlaneYZ: return MoveConstraint::PlaneYZ;
            case GizmoHandle::Center:
            case GizmoHandle::None:
                break;
        }
        return MoveConstraint::Free;
    }

    bool updateGizmoDrag(const Model& model, const AnimationPose* pose, const Vec2& mouse, int vw, int vh,
                         bool force = false) {
        GizmoDragState& g = input_.gizmo;
        if (!g.active) return false;
        if (!force && mouse.x == g.lastMouse.x && mouse.y == g.lastMouse.y) return false;
        g.lastMouse = mouse;

        const int safeW = std::max(1, vw);
        const int safeH = std::max(1, vh);
        const Ray ray = camera_.rayThroughPixel(mouse.x, mouse.y, safeW, safeH);
        const Ray pressRay = camera_.rayThroughPixel(g.pressMouse.x, g.pressMouse.y, safeW, safeH);
        const bool snap = options_.gridSnap;
        const float step = snapStep(options_);
        const MoveSnapSettings snapSettings = moveSnapSettings();
        const MoveSnapMode moveSnapModeValue = resolveMoveSnapMode(snapCtrl_, snapShift_, snapSettings);
        const float moveStep = rme::renderer::moveSnapStep(moveSnapModeValue, snapSettings);
        const MoveConstraint moveConstraint = moveConstraintForHandle(g.handle);
        const int axisIndex = axisIndexForHandle(g.handle);
        const bool planeHandle = isPlaneHandle(g.handle);
        const int planeA = planeAxisA(g.handle);
        const int planeB = planeAxisB(g.handle);

        if (g.kind == GizmoTargetKind::Piece) {
            auto computeDelta = [&](Vec3* outDelta, bool allowVertexSnap) -> bool {
                Vec3 delta(0.0f);
                if (planeHandle && planeA >= 0 && planeB >= 0) {
                    const Vec3 normal = glm::normalize(glm::cross(g.basis[planeA], g.basis[planeB]));
                    if (!computePlaneDragDelta(ray, pressRay, g.originStart, normal, g.basis[planeA], g.basis[planeB],
                                               step, false, &delta)) {
                        return false;
                    }
                } else if (axisIndex >= 0) {
                    if (!computeAxisDragDelta(ray, pressRay, g.originStart, g.basis[axisIndex], g.axisParamValid,
                                              g.axisParam0, g.pressPlaneHitValid, g.pressPlaneHit, g.planeNormal,
                                              &delta)) {
                        return false;
                    }
                } else {
                    Vec3 hit;
                    if (!g.pressPlaneHitValid || !intersectRayPlane(ray, g.originStart, g.planeNormal, &hit)) return false;
                    delta = hit - g.pressPlaneHit;
                }
                if (!isFinite(delta)) return false;
                if (allowVertexSnap && options_.vertexSnap) {
                    const SceneEval snapEval = evaluateScene(model, pose, PoseOverrides{});
                    const VertexSnapResult vr = findNearestVertex(snapEval, camera_, mouse, safeW, safeH, 14.0f);
                    if (vr.found) {
                        const Vec3 snapped = snapDeltaToVertex(g.startPivot, vr);
                        if (isFinite(snapped)) {
                            delta = snapped;
                            g.snapActive = true;
                            g.snapPoint = vr.world;
                            g.snapPiece = vr.piece;
                            g.snapVertex = vr.vertex;
                        } else {
                            g.snapActive = false;
                        }
                    } else {
                        g.snapActive = false;
                    }
                } else {
                    g.snapActive = false;
                }
                if (!isFinite(delta)) return false;
                *outDelta = delta;
                return true;
            };

            if (g.mode == EditorTool::EditPivot) {
                Vec3 rawDelta;
                if (!computeDelta(&rawDelta, true)) return false;
                std::vector<PiecePivotChange> changes;
                std::string error;
                const float effectiveStep = g.snapActive ? 0.0f : moveStep;
                const MoveConstraint effectiveConstraint =
                    g.snapActive ? MoveConstraint::Free : moveConstraint;
                if (!computeSnappedPivotChanges(g.pieces, g.startPivots, rawDelta, g.basis, effectiveConstraint,
                                                effectiveStep, &changes, &error)) {
                    return false;
                }
                if (changes.empty()) return false;
                overrides_.pivotOverrides.clear();
                for (const PiecePivotChange& change : changes) {
                    overrides_.pivotOverrides[change.piece] = change.worldPivot;
                    if (change.piece == g.piece) g.currentPivot = change.worldPivot;
                }
                if (changes.size() == 1) {
                    overrides_.hasPivot = true;
                    overrides_.pivotPiece = changes.front().piece;
                    overrides_.pivotWorld = changes.front().worldPivot;
                } else {
                    overrides_.hasPivot = false;
                    overrides_.pivotPiece = kInvalidPiece;
                }
                g.currentPivotChanges = std::move(changes);
                g.moved = true;
                return true;
            }

            if (g.mode == EditorTool::Move) {
                Vec3 rawDelta;
                if (!computeDelta(&rawDelta, false)) return false;
                std::vector<PieceTransformChange> changes;
                std::string error;
                if (!computeSnappedSelectionMove(model, g.pieces, rawDelta, g.basis, moveConstraint, moveStep,
                                                &changes, &error)) {
                    return false;
                }
                if (changes.empty()) return false;
                setTransformOverrides(changes);
                overrides_.hasTransform = true;
                overrides_.transformPiece = g.piece;
                for (const PieceTransformChange& change : changes) {
                    if (change.id == g.piece) {
                        g.currentTransform = change.transform;
                        overrides_.transform = change.transform;
                        break;
                    }
                }
                g.currentChanges = std::move(changes);
                g.moved = true;
                return true;
            }

            if (g.mode == EditorTool::Rotate) {
                Vec3 hit;
                if (!intersectRayPlane(ray, g.originStart, g.rotAxis, &hit)) return false;
                Vec3 curDirVec = hit - g.originStart;
                curDirVec -= g.rotAxis * glm::dot(curDirVec, g.rotAxis);
                const float curLen = glm::length(curDirVec);
                if (!(curLen > 1e-6f)) return false;
                const Vec3 curDir = curDirVec / curLen;
                const float rawAngle = rotationAngleRadians(g.rotRefDir, curDir, g.rotAxis);
                if (!std::isfinite(rawAngle)) return false;
                const RotateSnapMode rotateMode = currentRotateSnapMode();
                const float rotateStep = currentRotateSnapStep();
                float appliedAngle = snapRotationAngleRadians(rawAngle, rotateStep);
                if (!std::isfinite(appliedAngle)) return false;
                if (appliedAngle == 0.0f) appliedAngle = 0.0f;
                std::vector<PieceTransformChange> changes;
                if (!computeSelectionRotate(model, g.pieces, g.piece, rotationMode_, g.rotAxis, appliedAngle, changes)) {
                    return false;
                }
                if (changes.empty()) return false;
                setTransformOverrides(changes);
                overrides_.hasTransform = true;
                overrides_.transformPiece = g.piece;
                for (const PieceTransformChange& change : changes) {
                    if (change.id == g.piece) {
                        g.currentTransform = change.transform;
                        overrides_.transform = change.transform;
                        break;
                    }
                }
                g.currentChanges = std::move(changes);
                g.rawRotationAngleRad = rawAngle;
                g.appliedRotationAngleRad = appliedAngle;
                g.appliedRotationAngleDegrees = appliedAngle * (180.0f / kPi);
                g.rotationSnapMode = rotateMode;
                g.rotationSnapStepDegrees = rotateStep;
                g.moved = true;
                return true;
            }

            if (g.mode == EditorTool::Scale) {
                Vec3 factors(1.0f);
                Vec3 startScale = g.startTransform.scale;
                if (!isFinite(startScale)) startScale = Vec3(1.0f);
                if (std::fabs(startScale.x) < 1e-8f) startScale.x = 1.0f;
                if (std::fabs(startScale.y) < 1e-8f) startScale.y = 1.0f;
                if (std::fabs(startScale.z) < 1e-8f) startScale.z = 1.0f;
                if (axisIndex >= 0) {
                    const Vec2 sv = g.axisEndPx[axisIndex] - g.originPx;
                    const float len2 = dot2(sv, sv);
                    float factor = 1.0f;
                    if (len2 > 25.0f) {
                        factor = 1.0f + dot2(mouse - g.pressMouse, sv) / len2;
                    } else {
                        Vec3 worldDelta(0.0f);
                        if (axisDragDistance(ray, g, axisIndex, &worldDelta)) {
                            factor = 1.0f + glm::dot(worldDelta, g.basis[axisIndex]) / std::max(g.axisLenWorld, 1e-5f);
                        }
                    }
                    const float startComp = startScale[axisIndex];
                    float raw = startComp * factor;
                    if (snap) raw = snappedFromStart(raw, startComp, step);
                    const float newComp = clampScaleMagnitude(raw, startComp, true);
                    factors[axisIndex] = newComp / startComp;
                } else {
                    const Vec2 d = mouse - g.pressMouse;
                    const float factor = 1.0f + (d.x - d.y) / 140.0f;
                    for (int i = 0; i < 3; ++i) {
                        const float startComp = startScale[i];
                        float raw = startComp * factor;
                        if (snap) raw = snappedFromStart(raw, startComp, step);
                        const float newComp = clampScaleMagnitude(raw, startComp, true);
                        factors[i] = newComp / startComp;
                    }
                }
                std::vector<PieceTransformChange> changes;
                if (!computeSelectionScale(model, g.pieces, g.originStart, g.basis, factors, changes)) return false;
                if (changes.empty()) return false;
                setTransformOverrides(changes);
                overrides_.hasTransform = true;
                overrides_.transformPiece = g.piece;
                for (const PieceTransformChange& change : changes) {
                    if (change.id == g.piece) {
                        g.currentTransform = change.transform;
                        overrides_.transform = change.transform;
                        break;
                    }
                }
                g.currentChanges = std::move(changes);
                g.moved = true;
                return true;
            }
            return false;
        }

        if (g.kind == GizmoTargetKind::Collision) {
            if (g.mode == EditorTool::Move) {
                Vec3 rawDelta(0.0f);
                if (planeHandle && planeA >= 0 && planeB >= 0) {
                    const Vec3 normal = glm::normalize(glm::cross(g.basis[planeA], g.basis[planeB]));
                    if (!computePlaneDragDelta(ray, pressRay, g.originStart, normal, g.basis[planeA], g.basis[planeB],
                                               0.0f, false, &rawDelta)) {
                        return false;
                    }
                } else if (axisIndex >= 0) {
                    if (!axisDragDistance(ray, g, axisIndex, &rawDelta)) return false;
                } else {
                    Vec3 hit;
                    if (!g.pressPlaneHitValid || !intersectRayPlane(ray, g.originStart, g.planeNormal, &hit)) return false;
                    rawDelta = hit - g.pressPlaneHit;
                }
                CollisionVolume v;
                std::string error;
                if (!computeSnappedCollisionMove(g.startVolume, rawDelta, g.invOwnerLinear, g.basis, moveConstraint,
                                                 moveStep, &v, &error)) {
                    return false;
                }
                if (!v.isFinite()) return false;
                g.currentVolume = v;
                g.moved = true;
                collisionOverride_ = true;
                collisionOverrideTarget_ = g.collisionTarget;
                collisionOverridePiece_ = g.piece;
                collisionOverrideVolume_ = v;
                return true;
            }
            if (g.mode == EditorTool::Scale) {
                CollisionVolume v = g.startVolume;
                if (axisIndex >= 0) {
                    const Vec2 sv = g.axisEndPx[axisIndex] - g.originPx;
                    const float len2 = dot2(sv, sv);
                    float factor = 1.0f;
                    if (len2 > 25.0f) {
                        factor = 1.0f + dot2(mouse - g.pressMouse, sv) / len2;
                    } else {
                        Vec3 worldDelta(0.0f);
                        if (axisDragDistance(ray, g, axisIndex, &worldDelta)) {
                            factor = 1.0f + glm::dot(worldDelta, g.basis[axisIndex]) / std::max(g.axisLenWorld, 1e-5f);
                        }
                    }
                    const float startComp = g.startVolume.scales[axisIndex];
                    float raw = startComp * factor;
                    if (snap) raw = snappedFromStart(raw, startComp, step);
                    v.scales[axisIndex] = clampCollisionScale(raw, startComp);
                } else {
                    const Vec2 d = mouse - g.pressMouse;
                    const float factor = 1.0f + (d.x - d.y) / 140.0f;
                    for (int i = 0; i < 3; ++i) {
                        const float startComp = g.startVolume.scales[i];
                        float raw = startComp * factor;
                        if (snap) raw = snappedFromStart(raw, startComp, step);
                        v.scales[i] = clampCollisionScale(raw, startComp);
                    }
                }
                if (!v.isFinite()) return false;
                g.currentVolume = v;
                g.moved = true;
                collisionOverride_ = true;
                collisionOverrideTarget_ = g.collisionTarget;
                collisionOverridePiece_ = g.piece;
                collisionOverrideVolume_ = v;
                return true;
            }
            return false;
        }
        return false;
    }

    void cancelGizmoDrag() {
        clearOverrides();
        cancelGizmoDragState();
        input_.gizmo.moved = false;
    }

    // -----------------------------------------------------------------------
    // Line / overlay geometry builders
    // -----------------------------------------------------------------------

    static float niceGridFactor(float raw) {
        if (!std::isfinite(raw) || raw <= 0.0f) return 1.0f;
        const float exponent = std::floor(std::log10(raw));
        const float base = std::pow(10.0f, exponent);
        const float f = raw / base;
        float nice = 1.0f;
        if (f < 1.5f) nice = 1.0f;
        else if (f < 3.5f) nice = 2.0f;
        else if (f < 7.5f) nice = 5.0f;
        else nice = 10.0f;
        return nice * base;
    }

    void buildGridAndAxesLines(const Theme& theme, int vh, std::vector<LineVertex>& out, bool showGrid,
                               bool showAxes) const {
        const float wpp = std::max(camera_.worldPerPixel(camera_.target(), vh), 1e-6f);
        const float baseStep = (std::isfinite(options_.gridStep) && options_.gridStep > 1e-5f) ? options_.gridStep : 1.0f;
        // Roughly 30-70 px between minor grid lines, in nice multiples of gridStep.
        const float minorStep = baseStep * niceGridFactor(wpp * 40.0f / baseStep);
        if (showGrid) {
            // Snap world coordinates to multiples of minorStep so lines stay anchored to the world.
            const float cx = camera_.target().x;
            const float cz = camera_.target().z;
            const long long kx = static_cast<long long>(std::llround(cx / minorStep));
            const long long kz = static_cast<long long>(std::llround(cz / minorStep));
            const int halfCount = 26;
            auto pushLine = [&out](float x0, float z0, float x1, float z1, const Vec4& c) {
                out.push_back({x0, 0.0f, z0, c.x, c.y, c.z, c.w});
                out.push_back({x1, 0.0f, z1, c.x, c.y, c.z, c.w});
            };
            for (int i = -halfCount; i <= halfCount; ++i) {
                const long long k = kx + i;
                const float x = static_cast<float>(k) * minorStep;
                const bool major = (k % 5) == 0;
                const Vec4& c = major ? theme.gridMajor : theme.gridMinor;
                pushLine(x, static_cast<float>(kz - halfCount) * minorStep, x,
                         static_cast<float>(kz + halfCount) * minorStep, c);
            }
            for (int i = -halfCount; i <= halfCount; ++i) {
                const long long k = kz + i;
                const float z = static_cast<float>(k) * minorStep;
                const bool major = (k % 5) == 0;
                const Vec4& c = major ? theme.gridMajor : theme.gridMinor;
                pushLine(static_cast<float>(kx - halfCount) * minorStep, z,
                         static_cast<float>(kx + halfCount) * minorStep, z, c);
            }
        }
        if (showAxes) {
            const float axisLen = std::max(minorStep * 4.0f, wpp * 90.0f);
            auto pushAxis = [&out](const Vec3& a, const Vec3& b, const Vec4& c) {
                out.push_back({a.x, a.y, a.z, c.x, c.y, c.z, c.w});
                out.push_back({b.x, b.y, b.z, c.x, c.y, c.z, c.w});
            };
            pushAxis(Vec3(0.0f), Vec3(axisLen, 0.0f, 0.0f), theme.axisX);
            pushAxis(Vec3(0.0f), Vec3(0.0f, axisLen, 0.0f), theme.axisY);
            pushAxis(Vec3(0.0f), Vec3(0.0f, 0.0f, axisLen), theme.axisZ);
        }
    }

    static void appendLine(std::vector<LineVertex>& out, const Vec3& a, const Vec3& b, const Vec4& c) {
        out.push_back({a.x, a.y, a.z, c.x, c.y, c.z, c.w});
        out.push_back({b.x, b.y, b.z, c.x, c.y, c.z, c.w});
    }

    static void appendTransformedLines(std::vector<LineVertex>& out, const std::vector<Vec3>& pts, const Mat4& m,
                                       bool transform, const Vec4& c) {
        const size_t pairs = pts.size() / 2;
        for (size_t i = 0; i < pairs; ++i) {
            Vec3 a = pts[i * 2];
            Vec3 b = pts[i * 2 + 1];
            if (transform) {
                a = Vec3(m * Vec4(a, 1.0f));
                b = Vec3(m * Vec4(b, 1.0f));
            }
            if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z) || !std::isfinite(b.x) ||
                !std::isfinite(b.y) || !std::isfinite(b.z)) {
                continue;
            }
            appendLine(out, a, b, c);
        }
    }

    static void appendBoxEdges(std::vector<LineVertex>& out, const Vec3& mn, const Vec3& mx, const Vec4& c) {
        const Vec3 p000(mn.x, mn.y, mn.z);
        const Vec3 p100(mx.x, mn.y, mn.z);
        const Vec3 p010(mn.x, mx.y, mn.z);
        const Vec3 p110(mx.x, mx.y, mn.z);
        const Vec3 p001(mn.x, mn.y, mx.z);
        const Vec3 p101(mx.x, mn.y, mx.z);
        const Vec3 p011(mn.x, mx.y, mx.z);
        const Vec3 p111(mx.x, mx.y, mx.z);
        appendLine(out, p000, p100, c);
        appendLine(out, p100, p110, c);
        appendLine(out, p110, p010, c);
        appendLine(out, p010, p000, c);
        appendLine(out, p001, p101, c);
        appendLine(out, p101, p111, c);
        appendLine(out, p111, p011, c);
        appendLine(out, p011, p001, c);
        appendLine(out, p000, p001, c);
        appendLine(out, p100, p101, c);
        appendLine(out, p110, p111, c);
        appendLine(out, p010, p011, c);
    }

    static void appendCircle3D(std::vector<LineVertex>& out, const Vec3& center, const Vec3& axisU, const Vec3& axisV,
                               float radius, int segments, const Vec4& c) {
        Vec3 prev = center + axisU * radius;
        for (int i = 1; i <= segments; ++i) {
            const float a = (2.0f * kPi * float(i)) / float(segments);
            const Vec3 cur = center + (axisU * std::cos(a) + axisV * std::sin(a)) * radius;
            appendLine(out, prev, cur, c);
            prev = cur;
        }
    }

    void buildCollisionLines(const Theme& theme, const SceneEval& eval, std::vector<LineVertex>& depthLines,
                             std::vector<LineVertex>& overlayLines, bool forceAll = false) const {
        if (!model_) return;
        const bool ghostMode = renderMode_ == RenderMode::Collision;
        const bool showPieces = forceAll || options_.showCollisions || ghostMode;
        const bool showUnit = forceAll || options_.showCollisions || ghostMode;
        const bool showSelection = forceAll || options_.showSelectionVolume || ghostMode;

        // The active collision edit target stays visible even when its display
        // category is toggled off, so the gizmo never floats around a hidden volume.
        const bool highlightUnit = collisionTarget_ == CollisionEditTarget::UnitCollision;
        const bool highlightSelection = collisionTarget_ == CollisionEditTarget::SelectionVolume;
        if ((showUnit || highlightUnit) && model_->unitCollision.enabled()) {
            bool valid = false;
            const CollisionVolume vol = effectiveVolume(*model_, CollisionEditTarget::UnitCollision, kInvalidPiece, valid);
            if (valid && vol.enabled()) {
                const auto pts = collisionWireframeLines(vol, 24);
                const Vec4 col = highlightUnit ? theme.collisionHighlight : theme.collisionUnit;
                appendTransformedLines(highlightUnit ? overlayLines : depthLines, pts, Mat4(1.0f), false, col);
            }
        }
        if ((showSelection || highlightSelection) && model_->selectionCollision.enabled()) {
            bool valid = false;
            const CollisionVolume vol = effectiveVolume(*model_, CollisionEditTarget::SelectionVolume, kInvalidPiece, valid);
            if (valid && vol.enabled()) {
                const auto pts = collisionWireframeLines(vol, 24);
                const Vec4 col = highlightSelection ? theme.collisionHighlight : theme.collisionSelection;
                appendTransformedLines(highlightSelection ? overlayLines : depthLines, pts, Mat4(1.0f), false, col);
            }
        }
        if (showPieces || (collisionTarget_ == CollisionEditTarget::PieceCollision && collisionPiece_ != kInvalidPiece)) {
            for (const EvaluatedPiece& ep : eval.pieces) {
                if (!ep.piece) continue;
                const bool isTarget = collisionTarget_ == CollisionEditTarget::PieceCollision && collisionPiece_ == ep.id;
                if (!ep.visible && !isTarget) continue;
                if (!showPieces && !isTarget) continue;
                bool valid = false;
                const CollisionVolume vol = effectiveVolume(*model_, CollisionEditTarget::PieceCollision, ep.id, valid);
                if (!valid || !vol.enabled()) continue;
                const auto pts = collisionWireframeLines(vol, 24);
                if (pts.empty()) continue;
                const Vec4 col = isTarget ? theme.collisionHighlight : theme.collisionPiece;
                appendTransformedLines(isTarget ? overlayLines : depthLines, pts, ep.worldMatrix, true, col);
            }
        }
    }

    void buildBoundsLines(const Theme& theme, std::vector<LineVertex>& out, bool showBox, bool showSphere) const {
        if (!model_ || (!showBox && !showSphere)) return;
        const S3OProperties& s3o = model_->s3o;
        const Vec3 mid = sanitizeVec3(s3o.mid, Vec3(0.0f));
        const bool radiusOk = std::isfinite(s3o.radius) && s3o.radius > 0.001f;
        const bool heightOk = std::isfinite(s3o.height) && s3o.height > 0.001f;
        if (showSphere && radiusOk) {
            // S3O bounding sphere guide (header radius around header mid).
            appendCircle3D(out, mid, Vec3(1, 0, 0), Vec3(0, 1, 0), s3o.radius, 48, theme.boundsSphere);
            appendCircle3D(out, mid, Vec3(1, 0, 0), Vec3(0, 0, 1), s3o.radius, 48, theme.boundsSphere);
            appendCircle3D(out, mid, Vec3(0, 1, 0), Vec3(0, 0, 1), s3o.radius, 48, theme.boundsSphere);
        }
        if (showBox && radiusOk && heightOk) {
            // S3O has no box field: derive a guide box from radius (X/Z) and height (Y) around mid.
            const Vec3 mn(mid.x - s3o.radius, mid.y - s3o.height * 0.5f, mid.z - s3o.radius);
            const Vec3 mx(mid.x + s3o.radius, mid.y + s3o.height * 0.5f, mid.z + s3o.radius);
            appendBoxEdges(out, mn, mx, theme.boundsBox);
        }
        if (showBox && s3o.boundsOverride.valid) {
            const Vec3 mn = sanitizeVec3(s3o.boundsOverride.min, Vec3(0.0f));
            const Vec3 mx = sanitizeVec3(s3o.boundsOverride.max, Vec3(0.0f));
            appendBoxEdges(out, mn, mx, theme.boundsManual);
        }
    }

    void buildNormalLines(const Theme& theme, const SceneEval& eval, int vh, std::vector<LineVertex>& out) const {
        for (const EvaluatedPiece& ep : eval.pieces) {
            if (!ep.piece || !ep.visible || ep.isEmptyMarker) continue;
            const Mesh& mesh = ep.piece->mesh;
            if (mesh.vertices.empty()) continue;
            const float wpp = camera_.worldPerPixel(Vec3(ep.worldMatrix[3]), vh);
            const float len = std::isfinite(wpp) && wpp > 0.0f ? wpp * 14.0f : 0.1f;
            const Mat3& nm = ep.normalMatrix;
            const Mat4& wm = ep.worldMatrix;
            out.reserve(out.size() + mesh.vertices.size() * 2);
            for (const Vertex& v : mesh.vertices) {
                const Vec3 wp = Vec3(wm * Vec4(v.position, 1.0f));
                Vec3 wn = nm * v.normal;
                const float l = glm::length(wn);
                if (!(l > 1e-8f) || !std::isfinite(l)) continue;
                wn /= l;
                if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z)) continue;
                appendLine(out, wp, wp + wn * len, theme.normalsLine);
            }
        }
    }

    // -----------------------------------------------------------------------
    // Main render (called from paintGL with the context current)
    // -----------------------------------------------------------------------

    void render(QOpenGLFunctions_3_3_Core& gl, int vw, int vh) {
        const Theme theme = makeTheme(options_.darkBackground);
        axisLabels_.clear();
        objectLabels_.clear();
        hudHint_.clear();

        const int diagnosticStage = static_cast<int>(options_.diagnosticStage);
        const bool diagnosticMode = diagnosticStage > 0;
        if (diagnosticMode && diagnosticStage == static_cast<int>(RenderDiagnosticStage::Background)) return;

        gl.glEnable(GL_DEPTH_TEST);
        gl.glDepthFunc(GL_LEQUAL);
        gl.glDepthMask(GL_TRUE);
        gl.glDisable(GL_CULL_FACE);
        gl.glCullFace(GL_BACK);
        gl.glEnable(GL_BLEND);
        gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        gl.glEnable(GL_MULTISAMPLE);
        gl.glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        gl.glDisable(GL_POLYGON_OFFSET_LINE);
        gl.glDisable(GL_POLYGON_OFFSET_FILL);
        gl.glLineWidth(1.0f);

        const float aspect = static_cast<float>(vw) / static_cast<float>(std::max(1, vh));
        const Mat4 view = camera_.view();
        const Mat4 proj = camera_.projection(aspect);
        const Mat4 viewProj = proj * view;

        SceneEval eval;
        if (model_) eval = evaluateScene(*model_, pose_, overrides_);

        if (options_.showObjectNames && model_) {
            for (const EvaluatedPiece& ep : eval.pieces) {
                if (!ep.visible || !ep.piece) continue;
                const QString name = QString::fromStdString(ep.piece->name);
                if (name.isEmpty()) continue;
                const ScreenPoint sp = camera_.project(piecePivotWorld(eval, ep.id), vw, vh);
                if (!sp.visible || !std::isfinite(sp.x) || !std::isfinite(sp.y)) continue;
                ObjectLabel label;
                label.x = sp.x;
                label.y = sp.y;
                label.text = name;
                const bool isActive = ep.id == activePiece_;
                const bool isSelected = isActive || selectedSet_.count(ep.id) != 0;
                if (options_.darkBackground) {
                    label.background = QColor(14, 17, 22, 205);
                    label.color = isActive ? QColor(255, 214, 132)
                                           : (isSelected ? QColor(255, 190, 120) : QColor(232, 236, 242));
                } else {
                    label.background = QColor(250, 252, 255, 225);
                    label.color = isActive ? QColor(140, 70, 0)
                                           : (isSelected ? QColor(150, 75, 0) : QColor(30, 34, 42));
                }
                objectLabels_.push_back(label);
            }
        }

        const bool drawModel = !diagnosticMode || diagnosticStage >= static_cast<int>(RenderDiagnosticStage::Geometry);
        const bool showDiagGizmoOverlay =
            !diagnosticMode || diagnosticStage >= static_cast<int>(RenderDiagnosticStage::CollisionsAndGizmos);
        const RenderMode effectiveMode =
            diagnosticMode
                ? (diagnosticStage >= static_cast<int>(RenderDiagnosticStage::Textures) ? RenderMode::Textured : RenderMode::Solid)
                : renderMode_;
        const bool ghostMode = effectiveMode == RenderMode::Collision;
        const bool pureWire = effectiveMode == RenderMode::Wireframe;
        const bool filledMode = !ghostMode && !pureWire;
        const bool texturedMode = effectiveMode == RenderMode::Textured || effectiveMode == RenderMode::TexturedWireframe ||
                                  effectiveMode == RenderMode::TeamColor;
        const bool teamMode = effectiveMode == RenderMode::TeamColor;
        const bool normalsMode = effectiveMode == RenderMode::Normals;
        const bool wireOverlay = effectiveMode == RenderMode::TexturedWireframe ||
                                 (options_.showWireframeOverlay &&
                                  (effectiveMode == RenderMode::Solid || effectiveMode == RenderMode::Textured ||
                                   effectiveMode == RenderMode::TeamColor || effectiveMode == RenderMode::Normals));

        // Lighting uniforms (lightDirection is the direction the light travels).
        Vec3 toLight = -options_.lightDirection;
        if (!std::isfinite(toLight.x) || !std::isfinite(toLight.y) || !std::isfinite(toLight.z) ||
            glm::length(toLight) < 1e-5f) {
            toLight = Vec3(0.0f, 1.0f, 0.0f);
        }
        toLight = glm::normalize(toLight);
        const float ambient = std::isfinite(options_.ambient) ? std::clamp(options_.ambient, 0.0f, 2.0f) : 0.35f;
        const float diffuse = std::isfinite(options_.diffuse) ? std::clamp(options_.diffuse, 0.0f, 3.0f) : 0.85f;
        const Vec3 teamColor = sanitizeVec3(options_.teamColor, Vec3(0.25f, 0.6f, 1.0f));

        // Resolve model-level texture2 (TeamColor / glow preview).
        GLuint tex2Id = 0;
        bool hasTex2 = false;
        if (model_ && !model_->texture2.empty()) {
            const auto it = textures_.find(model_->texture2);
            if (it != textures_.end() && it->second.decoded && it->second.glId != 0) {
                tex2Id = it->second.glId;
                hasTex2 = true;
            }
        }

        // --- HUD texture hint (Textured / TeamColor modes) ---
        if (model_ && texturedMode) {
            std::vector<std::string> missingNotFound;
            std::vector<std::string> missingDecode;
            bool anyNoTexture = false;
            bool anyMissing = false;
            bool anyVisibleMesh = false;
            for (const EvaluatedPiece& ep : eval.pieces) {
                if (!ep.visible || ep.isEmptyMarker || !ep.piece) continue;
                anyVisibleMesh = true;
                const PrimaryTexResult tex = resolvePrimaryTexture(model_, *ep.piece);
                if (tex.usable) continue;
                anyMissing = true;
                if (!tex.missing || tex.missingRef.empty()) {
                    anyNoTexture = true;
                    continue;
                }
                const auto it = textures_.find(tex.missingRef);
                const bool known = it != textures_.end();
                if (known && it->second.found) {
                    if (std::find(missingDecode.begin(), missingDecode.end(), tex.missingRef) == missingDecode.end())
                        missingDecode.push_back(tex.missingRef);
                } else {
                    if (std::find(missingNotFound.begin(), missingNotFound.end(), tex.missingRef) == missingNotFound.end())
                        missingNotFound.push_back(tex.missingRef);
                }
            }
            QStringList lines;
            auto shortName = [](const std::string& s) {
                QString name = QString::fromStdString(s);
                if (name.size() > 36) name = QStringLiteral("...") + name.right(33);
                return name;
            };
            if (anyMissing) {
                if (!missingNotFound.empty()) {
                    QStringList names;
                    for (size_t i = 0; i < missingNotFound.size() && i < 2; ++i) names << shortName(missingNotFound[i]);
                    if (missingNotFound.size() > 2) names << QStringLiteral("+%1").arg(missingNotFound.size() - 2);
                    lines << QStringLiteral("Texture not found: %1 — placeholder shown").arg(names.join(QStringLiteral(", ")));
                }
                if (!missingDecode.empty()) {
                    lines << QStringLiteral("Texture could not be decoded: %1 — placeholder shown")
                                 .arg(shortName(missingDecode.front()));
                }
                if (missingNotFound.empty() && missingDecode.empty() && (anyNoTexture || anyVisibleMesh)) {
                    lines << QStringLiteral("No texture assigned — placeholder shown");
                }
            }
            if (teamMode && anyVisibleMesh && !hasTex2) {
                lines << (model_->texture2.empty()
                              ? QStringLiteral("TeamColor preview: texture2 missing — tinted fallback")
                              : QStringLiteral("TeamColor preview: texture2 unavailable — tinted fallback"));
            }
            hudHint_ = lines.join(QLatin1Char('\n'));
        }

        // --- resolved gizmo / draw geometry ---
        ResolvedGizmo resolvedGizmo;
        if (showDiagGizmoOverlay) resolvedGizmo = resolveGizmo(eval, model_);
        if (options_.showTransformGizmo && diagnosticMode &&
            diagnosticStage >= static_cast<int>(RenderDiagnosticStage::CollisionsAndGizmos) && !resolvedGizmo.show) {
            // Diagnostic stage 8: always show a demo move gizmo at the view
            // centre even without an active/selected piece.
            resolvedGizmo.show = true;
            resolvedGizmo.interactive = false;
            resolvedGizmo.dimmed = false;
            resolvedGizmo.mode = EditorTool::Move;
            resolvedGizmo.kind = GizmoTargetKind::None;
            resolvedGizmo.origin = camera_.target();
            resolvedGizmo.basis = Mat3(1.0f);
        }
        const GizmoDraw gizmoDraw = buildGizmoDraw(camera_, vw, vh, resolvedGizmo);
        const bool gizmoDragging = input_.gizmo.active && input_.drag == DragKind::Gizmo;
        const GizmoHandle activeHandle = gizmoDragging ? input_.gizmo.handle : hoverHandle_;

        // --- grid & world axes vertex data ---
        bool showGrid = options_.showGrid;
        bool showAxes = options_.showAxes;
        if (diagnosticMode) {
            showGrid = diagnosticStage >= static_cast<int>(RenderDiagnosticStage::Grid);
            showAxes = diagnosticStage >= static_cast<int>(RenderDiagnosticStage::Axes);
        }
        std::vector<LineVertex> gridLines;
        if ((drawModel && model_ != nullptr) || showGrid || showAxes) {
            buildGridAndAxesLines(theme, vh, gridLines, showGrid, showAxes);
        }

        auto drawLineBatch = [&](const std::vector<LineVertex>& verts, bool depthTest) {
            if (verts.empty() || lineProg_.id == 0 || lineVao_ == 0) return;
            gl.glBindVertexArray(lineVao_);
            gl.glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
            gl.glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(LineVertex)), verts.data(),
                            GL_STREAM_DRAW);
            if (depthTest) {
                gl.glEnable(GL_DEPTH_TEST);
                gl.glDepthMask(GL_FALSE);
            } else {
                gl.glDisable(GL_DEPTH_TEST);
                gl.glDepthMask(GL_FALSE);
            }
            gl.glEnable(GL_BLEND);
            gl.glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(verts.size()));
            ++drawCalls_;
            gl.glEnable(GL_DEPTH_TEST);
            gl.glDepthMask(GL_TRUE);
        };

        auto bindLineProgram = [&]() -> bool {
            if (lineProg_.id == 0) return false;
            gl.glUseProgram(lineProg_.id);
            gl.glUniformMatrix4fv(lineProg_.uViewProj, 1, GL_FALSE, glm::value_ptr(viewProj));
            return true;
        };

        // Collision mode draws the grid under the translucent ghost geometry.
        if (ghostMode) {
            if (bindLineProgram()) drawLineBatch(gridLines, true);
        }

        // --- Selection outline pass (inverted hull; filled modes only) ---
        if (drawModel && filledMode && outlineProg_.id != 0 && !eval.pieces.empty()) {
            gl.glUseProgram(outlineProg_.id);
            gl.glUniformMatrix4fv(outlineProg_.uViewProj, 1, GL_FALSE, glm::value_ptr(viewProj));
            gl.glEnable(GL_DEPTH_TEST);
            gl.glDepthMask(GL_TRUE);
            gl.glEnable(GL_CULL_FACE);
            gl.glCullFace(GL_FRONT);
            for (const EvaluatedPiece& ep : eval.pieces) {
                if (!ep.visible || ep.isEmptyMarker) continue;
                const auto it = gpuPieces_.find(ep.id);
                if (it == gpuPieces_.end() || it->second.indexCount == 0 || it->second.vao == 0) continue;
                const bool isActive = ep.id == activePiece_;
                const bool isSelected = isActive || selectedSet_.count(ep.id) != 0;
                if (!isSelected) continue;
                float wpp = camera_.worldPerPixel(Vec3(ep.worldMatrix[3]), vh);
                if (!std::isfinite(wpp) || wpp <= 0.0f) continue;
                const float widthWorld = wpp * (isActive ? kOutlinePixelsActive : kOutlinePixelsSelected);
                if (!std::isfinite(widthWorld) || widthWorld <= 0.0f) continue;
                const Vec4 col = isActive ? theme.outlineActive : theme.outlineSelected;
                // Keep selected transparent pieces readable even when their mesh
                // fill is skipped or nearly invisible.
                const float outlineAlpha = std::max(col.w, 0.45f);
                gl.glUniformMatrix4fv(outlineProg_.uModel, 1, GL_FALSE, glm::value_ptr(ep.worldMatrix));
                gl.glUniformMatrix3fv(outlineProg_.uNormalMatrix, 1, GL_FALSE, glm::value_ptr(ep.normalMatrix));
                gl.glUniform1f(outlineProg_.uOutlineWidth, widthWorld);
                gl.glUniform4f(outlineProg_.uColor, col.x, col.y, col.z, outlineAlpha);
                gl.glBindVertexArray(it->second.vao);
                gl.glDrawElements(GL_TRIANGLES, it->second.indexCount, GL_UNSIGNED_INT, nullptr);
                ++drawCalls_;
            }
            gl.glDisable(GL_CULL_FACE);
            gl.glCullFace(GL_BACK);
        }

        // --- Main mesh passes ---
        if (drawModel && meshProg_.id != 0) {
            gl.glUseProgram(meshProg_.id);
            gl.glUniformMatrix4fv(meshProg_.uViewProj, 1, GL_FALSE, glm::value_ptr(viewProj));
            gl.glUniform1i(meshProg_.uTex1, 0);
            gl.glUniform1i(meshProg_.uTex2, 1);
            gl.glUniform3f(meshProg_.uLightDir, toLight.x, toLight.y, toLight.z);
            gl.glUniform1f(meshProg_.uAmbient, ambient);
            gl.glUniform1f(meshProg_.uDiffuse, diffuse);
            gl.glUniform3f(meshProg_.uTeamColor, teamColor.x, teamColor.y, teamColor.z);
            gl.glActiveTexture(GL_TEXTURE1);
            gl.glBindTexture(GL_TEXTURE_2D, hasTex2 ? tex2Id : 0);
            gl.glActiveTexture(GL_TEXTURE0);

            auto applyPieceUniforms = [&](const EvaluatedPiece& ep, const GpuPiece& g, int shading, const Vec4& baseColor,
                                          const Vec4& tintColor, float tintStrength, int hasTex1, GLuint tex1Id,
                                          int useTex2) {
                gl.glUniformMatrix4fv(meshProg_.uModel, 1, GL_FALSE, glm::value_ptr(ep.worldMatrix));
                gl.glUniformMatrix3fv(meshProg_.uNormalMatrix, 1, GL_FALSE, glm::value_ptr(ep.normalMatrix));
                gl.glUniform1i(meshProg_.uShading, shading);
                gl.glUniform4f(meshProg_.uBaseColor, baseColor.x, baseColor.y, baseColor.z, baseColor.w);
                gl.glUniform3f(meshProg_.uTintColor, tintColor.x, tintColor.y, tintColor.z);
                gl.glUniform1f(meshProg_.uTintStrength, tintStrength);
                gl.glUniform1i(meshProg_.uHasTex1, hasTex1);
                gl.glUniform1i(meshProg_.uHasTex2, useTex2);
                if (hasTex1) {
                    gl.glActiveTexture(GL_TEXTURE0);
                    gl.glBindTexture(GL_TEXTURE_2D, tex1Id);
                }
                gl.glBindVertexArray(g.vao);
                gl.glDrawElements(GL_TRIANGLES, g.indexCount, GL_UNSIGNED_INT, nullptr);
                ++drawCalls_;
            };

            auto tintFor = [&](const EvaluatedPiece& ep, float selectedStrength, float activeStrength, Vec4* color,
                               float* strength) {
                const bool isActive = ep.id == activePiece_;
                const bool isSelected = isActive || selectedSet_.count(ep.id) != 0;
                if (!isSelected) {
                    *color = Vec4(0.0f);
                    *strength = 0.0f;
                } else if (isActive) {
                    *color = theme.tintActive;
                    *strength = activeStrength;
                } else {
                    *color = theme.tintSelected;
                    *strength = selectedStrength;
                }
            };

            auto pieceAlpha = [](const EvaluatedPiece& ep) -> float {
                if (!ep.piece) return 1.0f;
                const float opacity = ep.piece->editorOpacity;
                if (!std::isfinite(opacity)) return 1.0f;
                return std::clamp(opacity, 0.0f, 1.0f);
            };
            auto pieceColor = [](const EvaluatedPiece& ep) -> Vec3 {
                const Vec3 fallback(0.72f, 0.74f, 0.78f);
                if (!ep.piece) return fallback;
                const Vec3 c = sanitizeVec3(ep.piece->editorColor, fallback);
                return Vec3(std::clamp(c.x, 0.0f, 1.0f), std::clamp(c.y, 0.0f, 1.0f),
                            std::clamp(c.z, 0.0f, 1.0f));
            };
            auto pieceBaseColor = [&](const EvaluatedPiece& ep, float alpha) -> Vec4 {
                const Vec3 c = pieceColor(ep);
                return Vec4(c.x, c.y, c.z, alpha);
            };
            auto tintedBase = [](const Vec4& themeColor, const Vec3& color, float alpha) -> Vec4 {
                return Vec4(themeColor.x * color.x, themeColor.y * color.y, themeColor.z * color.z,
                            std::clamp(themeColor.w * alpha, 0.0f, 1.0f));
            };
            auto isPieceWireframe = [](const EvaluatedPiece& ep) {
                return ep.piece && ep.piece->editorWireframe;
            };

            auto forEachDrawablePiece = [&](auto&& fn) {
                for (const EvaluatedPiece& ep : eval.pieces) {
                    if (!ep.visible || ep.isEmptyMarker) continue;
                    const auto it = gpuPieces_.find(ep.id);
                    if (it == gpuPieces_.end() || it->second.vao == 0 || it->second.indexCount == 0) continue;
                    fn(ep, it->second);
                }
            };

            auto drawPiece = [&](const EvaluatedPiece& ep, const GpuPiece& g, int shading, const Vec4& baseColor,
                                 const Vec4& tintColor, float tintStrength, int hasTex1, GLuint tex1Id,
                                 int useTex2, bool forceLine) {
                const bool line = forceLine || isPieceWireframe(ep);
                if (line) gl.glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
                applyPieceUniforms(ep, g, shading, baseColor, tintColor, tintStrength, hasTex1, tex1Id, useTex2);
                if (line) gl.glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
            };

            struct DrawItem {
                const EvaluatedPiece* ep = nullptr;
                const GpuPiece* g = nullptr;
                float alpha = 1.0f;
                float distSq = 0.0f;
            };
            std::vector<DrawItem> opaqueItems;
            std::vector<DrawItem> transparentItems;
            opaqueItems.reserve(eval.pieces.size());
            transparentItems.reserve(eval.pieces.size());
            const Vec3 eye = camera_.eye();
            forEachDrawablePiece([&](const EvaluatedPiece& ep, const GpuPiece& g) {
                const float alpha = pieceAlpha(ep);
                if (alpha <= 0.001f) return; // Fully transparent: outline/selection only.
                const Vec3 toPiece = Vec3(ep.worldMatrix[3]) - eye;
                float distSq = glm::dot(toPiece, toPiece);
                if (!std::isfinite(distSq)) distSq = 0.0f;
                const DrawItem item{&ep, &g, alpha, distSq};
                if (alpha >= 0.999f) {
                    opaqueItems.push_back(item);
                } else {
                    transparentItems.push_back(item);
                }
            });
            std::stable_sort(transparentItems.begin(), transparentItems.end(),
                             [](const DrawItem& a, const DrawItem& b) { return a.distSq > b.distSq; });

            if (ghostMode) {
                // Translucent solid + faint wireframe ghost of the model geometry.
                gl.glEnable(GL_BLEND);
                gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                gl.glEnable(GL_DEPTH_TEST);
                gl.glDepthMask(GL_FALSE);
                gl.glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

                std::vector<DrawItem> ghostItems = opaqueItems;
                ghostItems.insert(ghostItems.end(), transparentItems.begin(), transparentItems.end());
                std::stable_sort(ghostItems.begin(), ghostItems.end(),
                                 [](const DrawItem& a, const DrawItem& b) { return a.distSq > b.distSq; });

                for (const DrawItem& item : ghostItems) {
                    const EvaluatedPiece& ep = *item.ep;
                    Vec4 tint;
                    float strength = 0.0f;
                    tintFor(ep, 0.55f, 0.70f, &tint, &strength);
                    const Vec4 base = tintedBase(theme.ghostFill, pieceColor(ep), item.alpha);
                    drawPiece(ep, *item.g, 1, base, tint, strength, 0, 0, 0, false);
                }

                gl.glEnable(GL_POLYGON_OFFSET_LINE);
                gl.glPolygonOffset(-1.0f, -1.0f);
                for (const DrawItem& item : ghostItems) {
                    const EvaluatedPiece& ep = *item.ep;
                    Vec4 tint;
                    float strength = 0.0f;
                    tintFor(ep, 0.7f, 0.85f, &tint, &strength);
                    const Vec4 base = tintedBase(theme.ghostWire, pieceColor(ep), item.alpha);
                    drawPiece(ep, *item.g, 1, base, tint, strength, 0, 0, 0, true);
                }
                gl.glDisable(GL_POLYGON_OFFSET_LINE);
                gl.glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
                gl.glDepthMask(GL_TRUE);
            } else if (pureWire) {
                gl.glEnable(GL_BLEND);
                gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                gl.glEnable(GL_DEPTH_TEST);
                auto drawWireItem = [&](const DrawItem& item) {
                    const EvaluatedPiece& ep = *item.ep;
                    Vec4 tint;
                    float strength = 0.0f;
                    tintFor(ep, 0.82f, 0.95f, &tint, &strength);
                    const Vec4 base = tintedBase(theme.wire, pieceColor(ep), item.alpha);
                    drawPiece(ep, *item.g, 1, base, tint, strength, 0, 0, 0, true);
                };
                gl.glDepthMask(GL_TRUE);
                for (const DrawItem& item : opaqueItems) drawWireItem(item);
                gl.glDepthMask(GL_FALSE);
                for (const DrawItem& item : transparentItems) drawWireItem(item);
                gl.glDepthMask(GL_TRUE);
                gl.glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
            } else {
                // Filled passes: Solid / Textured / TexturedWireframe / TeamColor / Normals.
                gl.glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
                gl.glEnable(GL_DEPTH_TEST);
                gl.glEnable(GL_BLEND);
                gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

                auto drawFilledItem = [&](const DrawItem& item) {
                    const EvaluatedPiece& ep = *item.ep;
                    const GpuPiece& g = *item.g;
                    Vec4 tint;
                    float strength = 0.0f;
                    if (texturedMode) {
                        tintFor(ep, 0.24f, 0.36f, &tint, &strength);
                        const PrimaryTexResult tex = resolvePrimaryTexture(model_, *ep.piece);
                        const bool useTex = tex.usable || placeholderTex_ != 0;
                        const GLuint texId = tex.usable ? tex.texId : placeholderTex_;
                        const Vec4 base = tex.usable ? Vec4(1.0f, 1.0f, 1.0f, item.alpha)
                                                     : pieceBaseColor(ep, item.alpha);
                        drawPiece(ep, g, teamMode ? 3 : 0, base, tint, strength, useTex ? 1 : 0, texId,
                                  hasTex2 ? 1 : 0, false);
                    } else if (normalsMode) {
                        tintFor(ep, 0.22f, 0.34f, &tint, &strength);
                        drawPiece(ep, g, 2, pieceBaseColor(ep, item.alpha), tint, strength, 0, 0, 0, false);
                    } else {
                        tintFor(ep, 0.24f, 0.36f, &tint, &strength);
                        drawPiece(ep, g, 0, pieceBaseColor(ep, item.alpha), tint, strength, 0, 0, 0, false);
                    }
                };

                auto drawWireOverlayItem = [&](const DrawItem& item) {
                    const EvaluatedPiece& ep = *item.ep;
                    Vec4 tint;
                    float strength = 0.0f;
                    tintFor(ep, 0.85f, 0.95f, &tint, &strength);
                    const Vec4 base = tintedBase(theme.wireOverlay, pieceColor(ep), item.alpha);
                    drawPiece(ep, *item.g, 1, base, tint, strength, 0, 0, 0, true);
                };

                // Opaque pieces first with depth writes enabled.
                gl.glDepthMask(GL_TRUE);
                for (const DrawItem& item : opaqueItems) drawFilledItem(item);

                if (wireOverlay) {
                    // Depth-offset line overlay so edges stay visible on top of surfaces.
                    gl.glEnable(GL_POLYGON_OFFSET_LINE);
                    gl.glPolygonOffset(-1.0f, -1.0f);
                    gl.glDepthMask(GL_FALSE);
                    for (const DrawItem& item : opaqueItems) drawWireOverlayItem(item);
                    gl.glDisable(GL_POLYGON_OFFSET_LINE);
                    gl.glDepthMask(GL_TRUE);
                }

                // Transparent pieces after opaque geometry, far to near, no depth writes.
                gl.glDepthMask(GL_FALSE);
                for (const DrawItem& item : transparentItems) drawFilledItem(item);
                if (wireOverlay && !transparentItems.empty()) {
                    gl.glEnable(GL_POLYGON_OFFSET_LINE);
                    gl.glPolygonOffset(-1.0f, -1.0f);
                    for (const DrawItem& item : transparentItems) drawWireOverlayItem(item);
                    gl.glDisable(GL_POLYGON_OFFSET_LINE);
                }
                gl.glDepthMask(GL_TRUE);
                gl.glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
            }
            gl.glBindVertexArray(0);
        }

        // --- 3D overlays (grid, axes, collisions, bounds, normals) ---
        if (!ghostMode) {
            if (bindLineProgram()) drawLineBatch(gridLines, true);
        }

        if (bindLineProgram()) {
            const bool diagnosticCollisionStage =
                diagnosticMode && diagnosticStage >= static_cast<int>(RenderDiagnosticStage::CollisionsAndGizmos);
            const bool drawOverlay3D = !diagnosticMode || diagnosticCollisionStage;
            std::vector<LineVertex> collisionDepth;
            std::vector<LineVertex> collisionOverlay;
            if (drawOverlay3D &&
                (!eval.pieces.empty() || (model_ && (model_->unitCollision.enabled() || model_->selectionCollision.enabled())))) {
                buildCollisionLines(theme, eval, collisionDepth, collisionOverlay, diagnosticCollisionStage);
            }
            drawLineBatch(collisionDepth, !diagnosticCollisionStage);
            if (drawOverlay3D && options_.showNormals) {
                std::vector<LineVertex> normalLines;
                buildNormalLines(theme, eval, vh, normalLines);
                drawLineBatch(normalLines, true);
            }
            const bool showBoundsBox = options_.showBoundingBox || options_.showBoundingVolumes;
            const bool showBoundsSphere = options_.showBoundingSphere || options_.showBoundingVolumes;
            if (drawOverlay3D && (showBoundsBox || showBoundsSphere)) {
                std::vector<LineVertex> bounds;
                buildBoundsLines(theme, bounds, showBoundsBox, showBoundsSphere);
                drawLineBatch(bounds, false);
            }
            drawLineBatch(collisionOverlay, false);
        }
        gl.glBindVertexArray(0);

        // --- Renderer diagnostic test geometry (stages 2 and 3) ---
        if (diagnosticMode && diagnosticStage >= static_cast<int>(RenderDiagnosticStage::TestTriangle)) {
            auto drawDiagnosticTriangles = [&](const std::vector<LineVertex>& verts, const Mat4& mvp, bool depthTest) {
                if (verts.empty() || lineProg_.id == 0 || lineVao_ == 0) return;
                gl.glUseProgram(lineProg_.id);
                gl.glUniformMatrix4fv(lineProg_.uViewProj, 1, GL_FALSE, glm::value_ptr(mvp));
                gl.glBindVertexArray(lineVao_);
                gl.glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
                gl.glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(LineVertex)), verts.data(),
                                GL_STREAM_DRAW);
                if (depthTest) {
                    gl.glEnable(GL_DEPTH_TEST);
                    gl.glDepthMask(GL_TRUE);
                } else {
                    gl.glDisable(GL_DEPTH_TEST);
                    gl.glDepthMask(GL_FALSE);
                }
                gl.glDisable(GL_CULL_FACE);
                gl.glEnable(GL_BLEND);
                gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                gl.glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
                gl.glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts.size()));
                ++drawCalls_;
                gl.glDepthMask(GL_TRUE);
                gl.glEnable(GL_DEPTH_TEST);
                gl.glBindVertexArray(0);
            };

            if (diagnosticStage >= static_cast<int>(RenderDiagnosticStage::TestCube)) {
                std::vector<LineVertex> cubeVerts;
                appendDiagnosticCube(cubeVerts);
                const Mat4 diagProj = glm::perspective(glm::radians(45.0f), aspect, 0.1f, 50.0f);
                const Mat4 diagView = glm::lookAt(Vec3(2.6f, 2.2f, 3.4f), Vec3(0.0f), Vec3(0.0f, 1.0f, 0.0f));
                Mat4 clipShift(1.0f);
                clipShift[3][0] = -0.62f;
                clipShift[3][1] = 0.46f;
                drawDiagnosticTriangles(cubeVerts, clipShift * diagProj * diagView, true);
            }
            {
                std::vector<LineVertex> triangle;
                appendDiagnosticTriangle(triangle);
                drawDiagnosticTriangles(triangle, Mat4(1.0f), false);
            }
        }

        // --- 2D overlay: markers, pivots, gizmo, orientation mini-axis ---
        std::vector<OverlayVertex> overlay;
        overlay.reserve(8192);

        if (showDiagGizmoOverlay && model_) {
            // 1) Empty markers (only visible pieces, only when showEmptyMarkers).
            if (options_.showEmptyMarkers) {
                for (const EvaluatedPiece& ep : eval.pieces) {
                    if (!ep.visible || !ep.isEmptyMarker) continue;
                    const ScreenPoint sp = camera_.project(piecePivotWorld(eval, ep.id), vw, vh);
                    if (!sp.visible) continue;
                    const bool isActive = ep.id == activePiece_;
                    const bool isSelected = isActive || selectedSet_.count(ep.id) != 0;
                    const Vec4 col = isActive ? theme.markerActive : (isSelected ? theme.markerSelected : theme.marker);
                    const Vec2 c(sp.x, sp.y);
                    // Soft shadow then diamond + center dot (screen-constant symbol).
                    addDiamond(overlay, c, 8.5f, false, 3.6f, Vec4(0.0f, 0.0f, 0.0f, 0.35f));
                    addDiamond(overlay, c, 8.0f, false, 2.0f, col);
                    addCircleOutline(overlay, c, 5.2f, 1.5f, col, 20);
                    addFilledCircle(overlay, c, 2.2f, col, 12);
                }
            }
            // 2) Pivot markers according to PivotDisplayMode; hovered pivot is highlighted.
            for (const EvaluatedPiece& ep : eval.pieces) {
                const bool isActive = ep.id == activePiece_;
                const bool isSelected = isActive || selectedSet_.count(ep.id) != 0;
                if (!pivotMarkerVisible(ep, isSelected)) continue;
                const Vec3 pivot = piecePivotWorld(eval, ep.id);
                const ScreenPoint sp = camera_.project(pivot, vw, vh);
                if (!sp.visible) continue;
                const bool hasOverride = (overrides_.hasPivot && overrides_.pivotPiece == ep.id) ||
                                         overrides_.pivotOverrides.find(ep.id) != overrides_.pivotOverrides.end();
                const Vec2 c(sp.x, sp.y);
                if (isActive) {
                    const Vec4 col = hasOverride ? theme.pivotOverride : theme.pivotActive;
                    addCircleOutline(overlay, c, 9.5f, 3.4f, Vec4(0.0f, 0.0f, 0.0f, 0.32f), 24);
                    addCircleOutline(overlay, c, 9.0f, 2.0f, col, 24);
                    addCross(overlay, c, 7.0f, 3.2f, Vec4(0.0f, 0.0f, 0.0f, 0.32f));
                    addCross(overlay, c, 7.0f, 1.8f, col);
                } else if (isSelected) {
                    const Vec4 col = hasOverride ? theme.pivotOverride : theme.pivotSelected;
                    addCircleOutline(overlay, c, 7.0f, 1.8f, col, 20);
                    addCross(overlay, c, 5.5f, 1.8f, col);
                } else {
                    addDiamond(overlay, c, 4.6f, false, 1.6f, theme.pivotAll);
                    addCross(overlay, c, 2.6f, 1.2f, theme.pivotAll);
                }
                if (ep.id == hoveredPivot_) {
                    const Vec4 hoverCol(1.0f, 1.0f, 1.0f, 0.95f);
                    addCircleOutline(overlay, c, 12.5f, 3.0f, Vec4(0.0f, 0.0f, 0.0f, 0.35f), 24);
                    addCircleOutline(overlay, c, 12.0f, 1.6f, hoverCol, 24);
                }
            }
            // Selected vertex highlight (for Set Pivot to Selected Vertex).
            if (selectedVertexPiece_ != kInvalidPiece && selectedVertexIndex_ >= 0) {
                if (const EvaluatedPiece* ep = eval.find(selectedVertexPiece_)) {
                    if (ep->piece && static_cast<size_t>(selectedVertexIndex_) < ep->piece->mesh.vertices.size()) {
                        const Vec3 world = Vec3(ep->worldMatrix *
                                                Vec4(ep->piece->mesh.vertices[static_cast<size_t>(selectedVertexIndex_)].position, 1.0f));
                        const ScreenPoint sp = camera_.project(world, vw, vh);
                        if (sp.visible) {
                            const Vec2 c(sp.x, sp.y);
                            addDiamond(overlay, c, 7.0f, true, 2.0f, Vec4(0.05f, 0.05f, 0.05f, 0.8f));
                            addDiamond(overlay, c, 5.2f, true, 1.0f, Vec4(1.0f, 0.93f, 0.20f, 1.0f));
                        }
                    }
                }
            }
            // Vertex snap indicator during Edit Pivot drag.
            if (gizmoDragging && activeTool() == EditorTool::EditPivot && input_.gizmo.snapActive) {
                const ScreenPoint sp = camera_.project(input_.gizmo.snapPoint, vw, vh);
                if (sp.visible) {
                    const Vec2 c(sp.x, sp.y);
                    const Vec4 col(0.30f, 0.95f, 1.00f, 1.0f);
                    addCircleOutline(overlay, c, 7.5f, 3.0f, Vec4(0.0f, 0.0f, 0.0f, 0.4f), 18);
                    addCircleOutline(overlay, c, 6.5f, 1.6f, col, 18);
                    addCross(overlay, c, 4.0f, 1.4f, col);
                }
            }
        }

        // 3) Gizmo overlay (current mode / collision target).
        if (showDiagGizmoOverlay && options_.showTransformGizmo && gizmoDraw.visible &&
            gizmoDraw.mode != EditorTool::Select) {
            const Vec4 colX = gizmoDraw.dimmed ? Vec4(theme.gizmoLocked.x, theme.gizmoLocked.y, theme.gizmoLocked.z, 0.45f) : theme.gizmoX;
            const Vec4 colY = gizmoDraw.dimmed ? colX : theme.gizmoY;
            const Vec4 colZ = gizmoDraw.dimmed ? colX : theme.gizmoZ;
            const Vec4 colC = gizmoDraw.dimmed ? colX : theme.gizmoCenter;
            const Vec4 cols[3] = {colX, colY, colZ};
            const Vec4 shadow(0.0f, 0.0f, 0.0f, 0.32f);
            const bool interactive = gizmoDraw.interactive;

            // Handles are drawn normally first; hovered/active handle last so it sits on top.
            auto drawAxisHandle = [&](int axis, const GizmoHandle handleId, bool highlighted) {
                const bool dragging = gizmoDragging && activeHandle == handleId;
                const Vec4 base = cols[axis];
                Vec4 col = base;
                float thickness = (gizmoDraw.mode == EditorTool::Rotate) ? 2.0f : 3.0f;
                if (interactive && highlighted) {
                    col = mixColor(base, Vec4(1.0f, 1.0f, 1.0f, base.w), dragging ? 0.55f : 0.38f);
                    thickness += dragging ? 1.4f : 0.8f;
                }
                if (gizmoDraw.mode == EditorTool::Rotate) {
                    const auto& ring = gizmoDraw.rings[axis];
                    auto drawRing = [&](float th, const Vec4& c) {
                        for (size_t s = 0; s + 1 < ring.size(); ++s) {
                            if (!ring[s].ok || !ring[s + 1].ok) continue;
                            addThickSegment(overlay, ring[s].p, ring[s + 1].p, th, c);
                        }
                    };
                    if (interactive && highlighted) drawRing(thickness + 2.4f, shadow);
                    drawRing(thickness + 1.8f, shadow);
                    drawRing(thickness, col);
                    return;
                }
                if (!gizmoDraw.axisOk[axis]) return;
                const Vec2 a = gizmoDraw.originPx;
                const Vec2 b = gizmoDraw.axisEnd[axis];
                const Vec2 dir = normalize2(b - a);
                const bool showEnd = length2(b - a) > 2.0f;
                if (gizmoDraw.mode == EditorTool::Scale) {
                    if (showEnd) addRectFilled(overlay, b, 8.0f, 8.0f, shadow);
                    addThickSegment(overlay, a, b, thickness + 2.0f, shadow);
                    addThickSegment(overlay, a, b, thickness, col);
                    if (showEnd) {
                        addRectFilled(overlay, b, 5.2f, 5.2f, col);
                        addThickSegment(overlay, Vec2(b.x - 5.2f, b.y - 5.2f), Vec2(b.x + 5.2f, b.y - 5.2f), 1.4f, shadow);
                    }
                } else {
                    // Move / Pivot: line + arrowhead.
                    addThickSegment(overlay, a, b, thickness + 2.0f, shadow);
                    addThickSegment(overlay, a, b, thickness, col);
                    if (showEnd) {
                        const Vec2 tip = b + dir * 9.0f;
                        addArrowHead(overlay, tip + dir * 2.0f, dir, 16.0f, 8.0f, shadow);
                        addArrowHead(overlay, tip, dir, 13.0f, 6.0f, col);
                    }
                }
            };

            auto drawCenterHandle = [&]() {
                const bool highlighted = interactive && activeHandle == GizmoHandle::Center && gizmoDragging;
                const bool hovered = interactive && activeHandle == GizmoHandle::Center && !gizmoDragging;
                Vec4 col = colC;
                if (hovered) col = mixColor(colC, Vec4(1.0f, 1.0f, 1.0f, colC.w), 0.35f);
                if (highlighted) col = mixColor(colC, Vec4(1.0f, 0.95f, 0.4f, colC.w), 0.55f);
                const Vec2 c = gizmoDraw.originPx;
                if (gizmoDraw.mode == EditorTool::Rotate) {
                    const float th = 2.0f + (highlighted ? 1.4f : (hovered ? 0.8f : 0.0f));
                    addCircleOutline(overlay, c, kCenterRotateRingPx, th + 2.0f, shadow, 40);
                    addCircleOutline(overlay, c, kCenterRotateRingPx, th, col, 40);
                } else if (gizmoDraw.mode == EditorTool::EditPivot) {
                    // Cross marker at the pivot plus center free handle ring.
                    addCross(overlay, c, 9.0f, 3.6f, shadow);
                    addCross(overlay, c, 9.0f, 2.0f, col);
                    addCircleOutline(overlay, c, 5.0f, 1.6f, col, 20);
                } else if (gizmoDraw.mode == EditorTool::Scale) {
                    addRectFilled(overlay, c, 9.0f, 9.0f, shadow);
                    addRectFilled(overlay, c, 6.5f, 6.5f, col);
                    addRectOutline(overlay, c, 6.5f, 6.5f, 1.4f, shadow);
                } else {
                    // Move: circle with a center dot (screen-plane free move).
                    addFilledCircle(overlay, c, 8.5f, shadow, 20);
                    addFilledCircle(overlay, c, 6.2f, col, 20);
                    addCircleOutline(overlay, c, 6.2f, 1.2f, shadow, 20);
                    addFilledCircle(overlay, c, 1.8f, shadow, 10);
                }
            };

            // Plane handles (XY/XZ/YZ) for Move and Edit Pivot.
            if (gizmoDraw.showPlaneHandles) {
                static constexpr GizmoHandle kPlaneHandles[3] = {GizmoHandle::PlaneXY, GizmoHandle::PlaneXZ,
                                                                 GizmoHandle::PlaneYZ};
                static constexpr int kPlaneColorAxis[3] = {2, 1, 0};
                const GizmoHandle currentHandle = gizmoDraw.interactive ? activeHandle : GizmoHandle::None;
                for (int i = 0; i < 3; ++i) {
                    const PlaneHandleQuad& q = gizmoDraw.planeQuads[static_cast<size_t>(i)];
                    if (!q.ok) continue;
                    const bool highlighted = currentHandle == kPlaneHandles[i];
                    const Vec4 base = cols[kPlaneColorAxis[i]];
                    const Vec4 fill(base.x, base.y, base.z, highlighted ? 0.42f : 0.22f);
                    const Vec4 edge = mixColor(base, Vec4(1.0f, 1.0f, 1.0f, base.w),
                                               highlighted ? 0.35f : 0.0f);
                    addTri(overlay, q.p[0], q.p[1], q.p[2], fill);
                    addTri(overlay, q.p[0], q.p[2], q.p[3], fill);
                    const float th = highlighted ? 2.4f : 1.4f;
                    for (int e = 0; e < 4; ++e) {
                        addThickSegment(overlay, q.p[e], q.p[(e + 1) % 4], th + 1.2f, shadow);
                        addThickSegment(overlay, q.p[e], q.p[(e + 1) % 4], th, edge);
                    }
                }
            }

            const GizmoHandle hovered = gizmoDraw.interactive ? activeHandle : GizmoHandle::None;
            static constexpr GizmoHandle kAxisHandles[3] = {GizmoHandle::X, GizmoHandle::Y, GizmoHandle::Z};
            for (int axis = 0; axis < 3; ++axis) {
                if (hovered == kAxisHandles[axis]) continue;
                drawAxisHandle(axis, kAxisHandles[axis], false);
            }
            if (hovered != GizmoHandle::None && hovered != GizmoHandle::Center) {
                for (int axis = 0; axis < 3; ++axis) {
                    if (hovered == kAxisHandles[axis]) drawAxisHandle(axis, kAxisHandles[axis], true);
                }
            }
            drawCenterHandle();
            if (gizmoDraw.visible) {
                // If center was the active hovered handle it was already highlighted above.
            }
            if (gizmoDraw.collision && gizmoDraw.dimmed) {
                // Draw a tiny lock hint? Keep the dimmed handles as the indicator.
            }
        }

        // 4) Interactive orientation indicator (top-right) + labels for QPainter.
        if (showDiagGizmoOverlay && options_.showOrientationGizmo) {
            const OrientationGizmoLayout navLayout = computeOrientationGizmoLayout(camera_, vw, vh);
            if (navLayout.visible) {
                const Vec2 center = navLayout.center;
                const Vec4 backdrop = theme.dark ? Vec4(0.0f, 0.0f, 0.0f, 0.24f) : Vec4(1.0f, 1.0f, 1.0f, 0.42f);
                const Vec4 border = theme.dark ? Vec4(1.0f, 1.0f, 1.0f, 0.18f) : Vec4(0.0f, 0.0f, 0.0f, 0.14f);
                addFilledCircle(overlay, center, navLayout.radius, backdrop, 36);
                addCircleOutline(overlay, center, navLayout.radius, 1.4f, border, 36);
                const Vec4 shadow(0.0f, 0.0f, 0.0f, 0.32f);
                const Vec4 axisCols[3] = {theme.gizmoX, theme.gizmoY, theme.gizmoZ};
                const Vec3 labelCols[3] = {theme.labelX, theme.labelY, theme.labelZ};
                std::array<int, 6> order{0, 1, 2, 3, 4, 5};
                std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
                    return navLayout.axes[static_cast<size_t>(a)].depth <
                           navLayout.axes[static_cast<size_t>(b)].depth;
                });
                for (int idx : order) {
                    const OrientationGizmoAxis& axis = navLayout.axes[static_cast<size_t>(idx)];
                    const bool positive = axis.sign > 0;
                    const Vec4 base = axisCols[axis.axis];
                    Vec4 col = positive ? base : Vec4(base.x * 0.72f, base.y * 0.72f, base.z * 0.72f, base.w);
                    const bool active = fixedView_ && *fixedView_ == axis.view;
                    const bool hovered = hoveredOrientationView_ && *hoveredOrientationView_ == axis.view;
                    if (active) {
                        col = mixColor(col, Vec4(1.0f, 1.0f, 1.0f, 1.0f), 0.45f);
                    } else if (hovered) {
                        col = mixColor(col, Vec4(1.0f, 1.0f, 1.0f, 1.0f), 0.30f);
                    }
                    const float armLen = length2(axis.end - center);
                    if (armLen > 2.0f) {
                        addThickSegment(overlay, center, axis.end, 4.4f, shadow);
                        addThickSegment(overlay, center, axis.end, positive ? 2.4f : 1.8f, col);
                    }
                    const float dotRadius = axis.outOfPlane ? 4.0f : 3.4f;
                    addFilledCircle(overlay, axis.end, dotRadius + 1.8f, shadow, 14);
                    if (positive) {
                        addFilledCircle(overlay, axis.end, dotRadius, col, 14);
                    } else {
                        addFilledCircle(overlay, axis.end, dotRadius, mixColor(col, backdrop, 0.55f), 14);
                        addCircleOutline(overlay, axis.end, dotRadius, 1.3f, col, 16);
                    }
                    if (active || hovered) {
                        addCircleOutline(overlay, axis.end, dotRadius + 3.2f, active ? 2.0f : 1.4f,
                                         active ? Vec4(1.0f, 1.0f, 1.0f, 0.95f) : col, 18);
                    }
                    const Vec2 labelPos = axis.end + axis.dir * (dotRadius + 7.5f);
                    AxisLabel label;
                    label.x = labelPos.x;
                    label.y = labelPos.y;
                    label.text = QStringLiteral("%1%2")
                                     .arg(positive ? QStringLiteral("+") : QStringLiteral("-"))
                                     .arg(axis.axis == 0 ? QStringLiteral("X")
                                                         : (axis.axis == 1 ? QStringLiteral("Y")
                                                                           : QStringLiteral("Z")));
                    const Vec3 lc = labelCols[axis.axis];
                    const float brighten = positive ? 1.0f : 0.72f;
                    label.color = QColor::fromRgbF(std::clamp(lc.x * brighten, 0.0f, 1.0f),
                                                   std::clamp(lc.y * brighten, 0.0f, 1.0f),
                                                   std::clamp(lc.z * brighten, 0.0f, 1.0f));
                    axisLabels_.push_back(label);
                }
                addFilledCircle(overlay, center, 2.2f, theme.gizmoCenter, 12);
            }
        }

        // Draw 2D overlay batch.
        if (!overlay.empty() && overlayProg_.id != 0 && overlayVao_ != 0) {
            gl.glUseProgram(overlayProg_.id);
            gl.glUniform2f(overlayProg_.uViewportSize, static_cast<float>(vw), static_cast<float>(vh));
            gl.glBindVertexArray(overlayVao_);
            gl.glBindBuffer(GL_ARRAY_BUFFER, overlayVbo_);
            gl.glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(overlay.size() * sizeof(OverlayVertex)),
                            overlay.data(), GL_STREAM_DRAW);
            gl.glDisable(GL_DEPTH_TEST);
            gl.glDisable(GL_CULL_FACE);
            gl.glEnable(GL_BLEND);
            gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            gl.glDepthMask(GL_FALSE);
            gl.glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(overlay.size()));
            ++drawCalls_;
            gl.glDepthMask(GL_TRUE);
            gl.glEnable(GL_DEPTH_TEST);
        }
        gl.glBindVertexArray(0);
    }

    void applyCursor(ViewportWidget* q) {
        Qt::CursorShape shape = Qt::ArrowCursor;
        if (fpsInput_.isCapturing() || input_.drag == DragKind::FreeLook) {
            shape = Qt::BlankCursor;
        } else if (input_.drag == DragKind::Orbit || input_.drag == DragKind::Pan ||
                   input_.drag == DragKind::Gizmo) {
            shape = Qt::ClosedHandCursor;
        } else if (input_.drag == DragKind::BoxSelect) {
            shape = Qt::CrossCursor;
        } else if (input_.drag == DragKind::None &&
                   (hoverHandle_ != GizmoHandle::None || hoveredPivot_ != kInvalidPiece ||
                    hoveredOrientationView_.has_value())) {
            shape = Qt::PointingHandCursor;
        }
        if (shape != cursorShape_) {
            cursorShape_ = shape;
            q->setCursor(shape);
        }
    }

    bool updateHover(ViewportWidget* q, const Vec2& mouse) {
        const GizmoHandle previous = hoverHandle_;
        const PieceId previousPivot = hoveredPivot_;
        const QString previousLabel = hoverPivotLabel_;
        const Vec2 previousPivotScreen = hoverPivotScreen_;
        const std::optional<FixedView> previousNav = hoveredOrientationView_;
        GizmoHandle h = GizmoHandle::None;
        clearHoverPivot();
        hoverHandle_ = GizmoHandle::None;
        hoveredOrientationView_.reset();
        if (input_.drag == DragKind::None && options_.showOrientationGizmo) {
            const int vw = std::max(1, q->width());
            const int vh = std::max(1, q->height());
            const OrientationGizmoLayout navLayout = computeOrientationGizmoLayout(camera_, vw, vh);
            FixedView navView = FixedView::PosX;
            if (hitTestOrientationGizmo(navLayout, mouse, &navView)) {
                hoveredOrientationView_ = navView;
            }
        }
        if (model_ && input_.drag == DragKind::None && !hoveredOrientationView_) {
            const int vw = std::max(1, q->width());
            const int vh = std::max(1, q->height());
            const SceneEval eval = evaluateScene(*model_, pose_, overrides_);
            const EditorTool currentTool = activeTool();
            if (gizmoVisible_ && options_.showTransformGizmo && currentTool != EditorTool::Select &&
                currentTool != EditorTool::BoxSelect) {
                const ResolvedGizmo rg = resolveGizmo(eval, model_);
                const GizmoDraw d = buildGizmoDraw(camera_, vw, vh, rg);
                h = hitTestGizmo(d, mouse);
            }
            if (h == GizmoHandle::None && options_.showPivots) {
                const PieceId marker = hitTestPivotMarker(eval, mouse, vw, vh);
                if (marker != kInvalidPiece) {
                    if (const EvaluatedPiece* ep = eval.find(marker)) {
                        if (ep->piece) hoverPivotLabel_ = QString::fromStdString(ep->piece->name);
                    }
                    if (const Piece* piece = model_->findPiece(marker)) {
                        if (hoverPivotLabel_.isEmpty()) hoverPivotLabel_ = QString::fromStdString(piece->name);
                        hoveredPivot_ = marker;
                        const ScreenPoint sp = camera_.project(piecePivotWorld(eval, marker), vw, vh);
                        if (sp.visible) hoverPivotScreen_ = Vec2(sp.x, sp.y);
                    }
                }
            }
        }
        hoverHandle_ = h;
        applyCursor(q);
        return hoverHandle_ != previous || hoveredPivot_ != previousPivot ||
               hoverPivotLabel_ != previousLabel || hoveredOrientationView_ != previousNav ||
               (hoveredPivot_ != kInvalidPiece &&
                (hoverPivotScreen_.x != previousPivotScreen.x || hoverPivotScreen_.y != previousPivotScreen.y));
    }
};

// ===========================================================================
// ViewportWidget public API
// ===========================================================================

ViewportWidget::ViewportWidget(QWidget* parent) : QOpenGLWidget(parent), impl_(std::make_unique<Impl>()) {
    impl_->host_ = this;
    QSurfaceFormat fmt;
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setDepthBufferSize(24);
    fmt.setStencilBufferSize(8);
    fmt.setSamples(4);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    setFormat(fmt);
    impl_->requestedFormat_ = fmt;

    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(120, 90);

    impl_->flyTimer_.setInterval(16);
    connect(&impl_->flyTimer_, &QTimer::timeout, this, [this]() {
        Impl& im = *impl_;
        if (!im.isFpsNavigationActive() || !im.fpsInput_.isCapturing()) {
            im.flyTimer_.stop();
            if (im.isFpsNavigationActive() || im.fpsInput_.isCapturing()) {
                im.cancelFpsOnFocusLoss(this);
            }
            return;
        }
        float dt = 0.0f;
        if (im.flyClock_.isValid()) {
            const qint64 elapsedMs = im.flyClock_.restart();
            dt = std::clamp(static_cast<float>(elapsedMs) / 1000.0f, 0.0f, 0.1f);
        } else {
            im.flyClock_.start();
        }
        const FpsKeyState& keys = im.fpsInput_.keyState();
        FpsMovementInput input;
        input.forward = keys.forward;
        input.back = keys.back;
        input.left = keys.left;
        input.right = keys.right;
        input.up = keys.up;
        input.down = keys.down;
        input.sprint = keys.sprint;
        input.precision = keys.precision;
        if (im.fpsController_.moveCamera(im.camera_, input, dt)) {
            update();
            emit cameraChanged();
        }
    });
    impl_->fpsTimer_.setInterval(250);
    connect(&impl_->fpsTimer_, &QTimer::timeout, this, [this]() {
        Impl& im = *impl_;
        if (!im.options_.showFpsCounter) {
            im.fpsTimer_.stop();
            return;
        }
        update();
    });
    if (qGuiApp) {
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state != Qt::ApplicationActive) impl_->cancelFpsOnFocusLoss(this);
                });
    }
    impl_->textureSignature_ = 0;
    impl_->texturesNeedRebuild_ = true;
}

ViewportWidget::~ViewportWidget() {
    if (!impl_) return;
    impl_->detachToolManager();
    impl_->flyTimer_.stop();
    impl_->fpsTimer_.stop();
    impl_->fpsInput_.endCapture();
    if (impl_->glResourcesReady_ && context()) {
        makeCurrent();
        impl_->cleanupGl(*this);
        doneCurrent();
    }
}

// ---------------------------------------------------------------------------
// Data inputs
// ---------------------------------------------------------------------------

void ViewportWidget::setModel(const Model* model) {
    Impl& im = *impl_;
    const bool hadGeometry = im.lastModelHadGeometry_;
    const bool hasGeometry = modelHasRenderableGeometry(model);
    im.model_ = model;
    // Any edit result replaces stale preview overrides and in-flight drags.
    im.clearOverrides();
    if (im.isFpsNavigationActive() || im.fpsInput_.isCapturing()) {
        im.finishFpsNavigation(this);
    }
    if (im.input_.drag == DragKind::Gizmo) {
        im.cancelGizmoDragState();
    } else if (im.input_.drag == DragKind::BoxSelect || im.input_.drag == DragKind::ClickPending) {
        im.input_.drag = DragKind::None;
        im.input_.button = Qt::NoButton;
        im.input_.boxMoved = false;
    }
    im.hoverHandle_ = GizmoHandle::None;
    im.clearHoverPivot();
    im.applyCursor(this);

    const uint64_t sig = computeTextureSignature(model);
    if (sig != im.textureSignature_ || model == nullptr) {
        im.textureSignature_ = sig;
        im.texturesNeedRebuild_ = true;
    } else if (model == nullptr) {
        im.texturesNeedRebuild_ = true;
    }
    im.geometryDirty_ = true;
    if (model == nullptr) {
        // Clearing the model resets first-frame framing for the next model.
        im.initialFrameDone_ = false;
        im.pendingInitialFrame_ = false;
        im.pendingInitialFrameNatural_ = false;
        im.lastModelHadGeometry_ = false;
    } else {
        if (!hadGeometry && hasGeometry && !im.pendingInitialFrame_) {
            // First non-empty geometry (including import into the empty default
            // document) is framed automatically on the next paint in the natural
            // three-quarter view unless the caller explicitly chose a view.
            im.pendingInitialFrame_ = true;
            im.pendingInitialFrameNatural_ = true;
        }
        im.lastModelHadGeometry_ = hasGeometry;
    }
    update();
}

void ViewportWidget::setAnimationPose(const AnimationPose* pose) {
    impl_->pose_ = pose;
    impl_->hoverHandle_ = GizmoHandle::None;
    impl_->clearHoverPivot();
    impl_->applyCursor(this);
    update();
}

void ViewportWidget::setSelectedPieces(const std::vector<PieceId>& selected) {
    Impl& im = *impl_;
    if (im.selectedPieces_ != selected) {
        if (im.input_.drag == DragKind::Gizmo || im.input_.drag == DragKind::BoxSelect ||
            im.input_.drag == DragKind::ClickPending) {
            if (im.cancelInteractionInternal(this, false)) emit interactionCanceled();
        }
        im.hoverHandle_ = GizmoHandle::None;
    }
    im.selectedPieces_ = selected;
    im.selectedSet_.clear();
    im.selectedSet_.reserve(selected.size() * 2 + 1);
    for (PieceId id : selected) im.selectedSet_.insert(id);
    im.clearHoverPivot();
    im.applyCursor(this);
    update();
}

void ViewportWidget::setActivePiece(PieceId active) {
    Impl& im = *impl_;
    if (im.activePiece_ != active) {
        if (im.input_.drag == DragKind::Gizmo || im.input_.drag == DragKind::BoxSelect ||
            im.input_.drag == DragKind::ClickPending) {
            if (im.cancelInteractionInternal(this, false)) emit interactionCanceled();
        }
        im.hoverHandle_ = GizmoHandle::None;
        im.clearHoverPivot();
        im.applyCursor(this);
    }
    im.activePiece_ = active;
    update();
}

void ViewportWidget::setSelectedVertex(PieceId piece, int vertexIndex) {
    Impl& im = *impl_;
    if (im.selectedVertexPiece_ == piece && im.selectedVertexIndex_ == vertexIndex) return;
    im.selectedVertexPiece_ = piece;
    im.selectedVertexIndex_ = vertexIndex;
    update();
}

// ---------------------------------------------------------------------------
// Tool state
// ---------------------------------------------------------------------------

void ViewportWidget::setToolManager(ToolManager* manager) {
    Impl& im = *impl_;
    im.attachToolManager(this, manager);
    im.clearHoverPivot();
    im.hoverHandle_ = GizmoHandle::None;
    im.applyCursor(this);
    update();
}

ToolManager* ViewportWidget::toolManager() const {
    return impl_->tools_;
}

EditorTool ViewportWidget::tool() const {
    return impl_->activeTool();
}

// ---------------------------------------------------------------------------
// Display settings
// ---------------------------------------------------------------------------

void ViewportWidget::setRenderMode(RenderMode mode) {
    if (impl_->renderMode_ == mode) return;
    impl_->hoverHandle_ = GizmoHandle::None;
    impl_->renderMode_ = mode;
    impl_->applyCursor(this);
    update();
    emit renderModeChanged(mode);
}

RenderMode ViewportWidget::renderMode() const {
    return impl_->renderMode_;
}

void ViewportWidget::setGizmoLocal(bool localSpace) {
    Impl& im = *impl_;
    if (im.gizmoLocal_ == localSpace) return;
    if (im.input_.drag == DragKind::Gizmo) {
        im.cancelGizmoDrag();
        emit interactionCanceled();
    }
    im.gizmoLocal_ = localSpace;
    im.hoverHandle_ = GizmoHandle::None;
    im.clearHoverPivot();
    im.applyCursor(this);
    update();
}

bool ViewportWidget::gizmoLocal() const {
    return impl_->gizmoLocal_;
}

void ViewportWidget::setRotationMode(RotationMode mode) {
    Impl& im = *impl_;
    if (im.rotationMode_ == mode) return;
    if (im.input_.drag == DragKind::Gizmo) {
        im.cancelGizmoDrag();
        emit interactionCanceled();
    }
    im.rotationMode_ = mode;
    im.hoverHandle_ = GizmoHandle::None;
    im.clearHoverPivot();
    im.applyCursor(this);
    update();
}

RotationMode ViewportWidget::rotationMode() const {
    return impl_->rotationMode_;
}

void ViewportWidget::setViewportOptions(const ViewportOptions& options) {
    Impl& im = *impl_;
    const bool fpsWasEnabled = im.options_.showFpsCounter;
    im.options_ = options;
    im.hoverHandle_ = GizmoHandle::None;
    im.hoveredOrientationView_.reset();
    im.clearHoverPivot();
    if (im.options_.showFpsCounter != fpsWasEnabled) {
        im.fpsClock_.invalidate();
        im.fpsHasSample_ = false;
        im.smoothedFps_ = 0.0;
        im.fpsText_.clear();
        if (im.options_.showFpsCounter)
            im.fpsTimer_.start();
        else
            im.fpsTimer_.stop();
    }
    im.applyCursor(this);
    im.notifyMoveSnapChanged(this);
    im.notifyRotateSnapChanged(this);
    update();
}

const ViewportOptions& ViewportWidget::viewportOptions() const {
    return impl_->options_;
}

void ViewportWidget::setDarkTheme(bool dark) {
    impl_->options_.darkBackground = dark;
    update();
}

void ViewportWidget::setGizmoVisible(bool visible) {
    impl_->gizmoVisible_ = visible;
    impl_->hoverHandle_ = GizmoHandle::None;
    impl_->clearHoverPivot();
    impl_->applyCursor(this);
    update();
}

// ---------------------------------------------------------------------------
// Camera
// ---------------------------------------------------------------------------

void ViewportWidget::setViewPreset(ViewPreset preset) {
    Impl& im = *impl_;
    if (im.cancelInteractionInternal(this, true)) emit interactionCanceled();
    im.leaveFixedView();
    im.pendingInitialFrameNatural_ = false;
    switch (preset) {
        case ViewPreset::Top:
            im.camera_.setYawPitch(0.0f, kPi * 0.5f);
            break;
        case ViewPreset::Bottom:
            im.camera_.setYawPitch(0.0f, -kPi * 0.5f);
            break;
        case ViewPreset::Front:
            im.camera_.setYawPitch(0.0f, 0.0f);
            break;
        case ViewPreset::Back:
            im.camera_.setYawPitch(kPi, 0.0f);
            break;
        case ViewPreset::Left:
            im.camera_.setYawPitch(-kPi * 0.5f, 0.0f);
            break;
        case ViewPreset::Right:
            im.camera_.setYawPitch(kPi * 0.5f, 0.0f);
            break;
    }
    im.freeCamera_ = im.camera_;
    im.hoverHandle_ = GizmoHandle::None;
    im.clearHoverPivot();
    im.applyCursor(this);
    update();
    emit cameraChanged();
}

void ViewportWidget::setFixedView(FixedView view) {
    Impl& im = *impl_;
    if (im.cancelInteractionInternal(this, true)) emit interactionCanceled();
    im.enterFixedView(this, view);
}

std::optional<FixedView> ViewportWidget::activeFixedView() const {
    return impl_->fixedView_;
}

bool ViewportWidget::orientationGizmoHitTest(const Vec2& mouse, FixedView* outView) const {
    const Impl& im = *impl_;
    if (!im.options_.showOrientationGizmo) return false;
    const int vw = std::max(1, width());
    const int vh = std::max(1, height());
    const OrientationGizmoLayout layout = computeOrientationGizmoLayout(im.camera_, vw, vh);
    FixedView view = FixedView::PosX;
    if (!hitTestOrientationGizmo(layout, mouse, &view)) return false;
    if (outView) *outView = view;
    return true;
}

MoveSnapMode ViewportWidget::moveSnapMode() const {
    return impl_->currentMoveSnapMode();
}

float ViewportWidget::moveSnapStep() const {
    return impl_->currentMoveSnapStep();
}

RotateSnapMode ViewportWidget::rotateSnapMode() const {
    return impl_->currentRotateSnapMode();
}

float ViewportWidget::rotateSnapStep() const {
    return impl_->currentRotateSnapStep();
}

float ViewportWidget::currentRotationAngleDegrees() const {
    const Impl& im = *impl_;
    const GizmoDragState& g = im.input_.gizmo;
    if (im.input_.drag != DragKind::Gizmo || !g.active || g.kind != GizmoTargetKind::Piece ||
        g.mode != EditorTool::Rotate) {
        return 0.0f;
    }
    return g.appliedRotationAngleDegrees;
}

QString ViewportWidget::rotationHudText() const {
    return impl_->rotationHudText();
}

void ViewportWidget::setProjectionOrthographic(bool orthographic) {
    if (impl_->camera_.orthographic() == orthographic) return;
    if (impl_->cancelInteractionInternal(this, true)) emit interactionCanceled();
    if (!orthographic) impl_->fixedView_.reset(); // fixed views are strictly orthographic
    impl_->pendingInitialFrameNatural_ = false;
    impl_->camera_.setOrthographic(orthographic);
    if (!orthographic) impl_->freeCamera_ = impl_->camera_;
    impl_->hoverHandle_ = GizmoHandle::None;
    impl_->clearHoverPivot();
    impl_->applyCursor(this);
    update();
    emit cameraChanged();
}

bool ViewportWidget::isOrthographic() const {
    return impl_->camera_.orthographic();
}

void ViewportWidget::setFpsCameraSettings(const rme::renderer::FpsCameraSettings& settings) {
    impl_->fpsController_.setSettings(settings);
    impl_->fpsController_.resetSpeed();
}

rme::renderer::FpsCameraSettings ViewportWidget::fpsCameraSettings() const {
    return impl_->fpsController_.settings();
}

bool ViewportWidget::isFpsNavigationActive() const {
    return impl_->isFpsNavigationActive();
}

void ViewportWidget::focusOnPiece(PieceId piece) {
    if (!impl_->model_) return;
    if (impl_->cancelInteractionInternal(this, true)) emit interactionCanceled();
    impl_->focusOnPiece(this, piece);
    impl_->pendingInitialFrame_ = false;
    impl_->pendingInitialFrameNatural_ = false;
    impl_->initialFrameDone_ = true;
    impl_->hoverHandle_ = GizmoHandle::None;
    impl_->clearHoverPivot();
    impl_->applyCursor(this);
    update();
    emit cameraChanged();
}

void ViewportWidget::focusOnSelection() {
    if (!impl_->model_) return;
    if (impl_->cancelInteractionInternal(this, true)) emit interactionCanceled();
    impl_->focusOnSelection(this);
    impl_->pendingInitialFrame_ = false;
    impl_->pendingInitialFrameNatural_ = false;
    impl_->initialFrameDone_ = true;
    impl_->hoverHandle_ = GizmoHandle::None;
    impl_->clearHoverPivot();
    impl_->applyCursor(this);
    update();
    emit cameraChanged();
}

void ViewportWidget::frameAll() {
    if (impl_->cancelInteractionInternal(this, true)) emit interactionCanceled();
    impl_->frameAll(this);
    impl_->pendingInitialFrame_ = false;
    impl_->pendingInitialFrameNatural_ = false;
    impl_->initialFrameDone_ = true;
    impl_->hoverHandle_ = GizmoHandle::None;
    impl_->clearHoverPivot();
    impl_->applyCursor(this);
    update();
    emit cameraChanged();
}

void ViewportWidget::resetCamera() {
    Impl& im = *impl_;
    if (im.cancelInteractionInternal(this, true)) emit interactionCanceled();
    im.fixedView_.reset();
    im.camera_.setOrthographic(false);
    im.camera_.setNaturalThreeQuarterView();
    im.frameAll(this);
    im.freeCamera_ = im.camera_;
    im.pendingInitialFrame_ = false;
    im.pendingInitialFrameNatural_ = false;
    im.initialFrameDone_ = true;
    im.hoveredOrientationView_.reset();
    im.hoverHandle_ = GizmoHandle::None;
    im.clearHoverPivot();
    im.applyCursor(this);
    update();
    emit cameraChanged();
}

void ViewportWidget::setFovYDegrees(float degrees) {
    Impl& im = *impl_;
    const float before = im.camera_.fovYDegrees();
    im.camera_.setFovYDegrees(degrees);
    // Keep the saved free camera snapshot in sync for fixed-view toggling.
    im.freeCamera_.setFovYDegrees(im.camera_.fovYDegrees());
    if (im.camera_.fovYDegrees() == before) return;
    im.hoverHandle_ = GizmoHandle::None;
    im.clearHoverPivot();
    im.hoveredOrientationView_.reset();
    im.applyCursor(this);
    update();
    emit cameraChanged();
}

float ViewportWidget::fovYDegrees() const {
    return impl_->camera_.fovYDegrees();
}

void ViewportWidget::resetFov() {
    Impl& im = *impl_;
    const float before = im.camera_.fovYDegrees();
    im.camera_.resetFov();
    im.freeCamera_.resetFov();
    if (im.camera_.fovYDegrees() == before) return;
    im.hoverHandle_ = GizmoHandle::None;
    im.clearHoverPivot();
    im.hoveredOrientationView_.reset();
    im.applyCursor(this);
    update();
    emit cameraChanged();
}

ScreenPoint ViewportWidget::projectToScreen(const Vec3& world) const {
    const Impl& im = *impl_;
    return im.camera_.project(world, std::max(1, width()), std::max(1, height()));
}

// ---------------------------------------------------------------------------
// Interaction state / cancellation
// ---------------------------------------------------------------------------

bool ViewportWidget::isDragging() const {
    const DragKind drag = impl_->input_.drag;
    return drag == DragKind::Gizmo || drag == DragKind::BoxSelect || drag == DragKind::ClickPending ||
           drag == DragKind::Orbit || drag == DragKind::Pan || drag == DragKind::FreeLook;
}

bool ViewportWidget::cancelActiveOperation() {
    Impl& im = *impl_;
    const bool canceled = im.cancelInteractionInternal(this, true);
    if (canceled) {
        if (QWidget::mouseGrabber() == this) releaseMouse();
        im.input_.boxMoved = false;
        im.hoverHandle_ = GizmoHandle::None;
        im.clearHoverPivot();
        im.applyCursor(this);
        update();
        emit interactionCanceled();
    }
    return canceled;
}

// ---------------------------------------------------------------------------
// Collision gizmo editing
// ---------------------------------------------------------------------------

void ViewportWidget::setCollisionEditTarget(CollisionEditTarget target, PieceId piece) {
    Impl& im = *impl_;
    if (im.collisionTarget_ == target && im.collisionPiece_ == piece) return;
    const bool wasDragging = im.input_.drag == DragKind::Gizmo || im.input_.drag == DragKind::BoxSelect ||
                             im.input_.drag == DragKind::ClickPending;
    if (im.input_.drag == DragKind::Gizmo) {
        im.cancelGizmoDrag();
    } else if (im.input_.drag == DragKind::BoxSelect || im.input_.drag == DragKind::ClickPending) {
        im.input_.drag = DragKind::None;
        im.input_.button = Qt::NoButton;
        im.input_.boxMoved = false;
        im.clearOverrides();
    } else {
        im.clearOverrides();
    }
    im.collisionTarget_ = target;
    im.collisionPiece_ = piece;
    im.hoverHandle_ = GizmoHandle::None;
    im.clearHoverPivot();
    im.applyCursor(this);
    update();
    if (wasDragging) emit interactionCanceled();
}

CollisionEditTarget ViewportWidget::collisionEditTarget() const {
    return impl_->collisionTarget_;
}

PieceId ViewportWidget::collisionEditPiece() const {
    return impl_->collisionPiece_;
}

std::vector<PieceId> ViewportWidget::selectedPieces() const {
    return impl_->selectedPieces_;
}

// ---------------------------------------------------------------------------
// GL lifecycle
// ---------------------------------------------------------------------------

void ViewportWidget::initializeGL() {
    impl_->initializeGl(*this, this);
}

void ViewportWidget::resizeGL(int w, int h) {
    Q_UNUSED(w);
    Q_UNUSED(h);
}

void ViewportWidget::resizeEvent(QResizeEvent* event) {
    QOpenGLWidget::resizeEvent(event);
    if (impl_->errorOverlay_) impl_->errorOverlay_->setGeometry(rect());
}

void ViewportWidget::showEvent(QShowEvent* event) {
    QOpenGLWidget::showEvent(event);
    // QOpenGLWidget never invokes initializeGL()/paintGL() when context
    // creation fails, so check the context explicitly and show a readable
    // fallback instead of leaving an unexplained black rectangle.
    auto checkContext = [this]() {
        if (isValid()) return;
        Impl& im = *impl_;
        if (!im.contextFailureLogged_) {
            im.contextFailureLogged_ = true;
            const QSurfaceFormat req = im.requestedFormat_;
            const QSurfaceFormat actual = context() ? context()->format() : QSurfaceFormat();
            const QString diagnostics =
                QStringLiteral("Qt platform=%1; requested OpenGL %2.%3 %4, renderable=%5, samples=%6; "
                               "actual context %7.%8 %9, renderable=%10, valid=%11")
                    .arg(QGuiApplication::platformName())
                    .arg(req.majorVersion())
                    .arg(req.minorVersion())
                    .arg(Impl::profileName(req.profile()))
                    .arg(Impl::renderableTypeName(req.renderableType()))
                    .arg(req.samples())
                    .arg(actual.majorVersion())
                    .arg(actual.minorVersion())
                    .arg(Impl::profileName(actual.profile()))
                    .arg(Impl::renderableTypeName(actual.renderableType()))
                    .arg(context() && context()->isValid() ? QStringLiteral("true") : QStringLiteral("false"));
            im.logMessage("error", QStringLiteral("OpenGL context initialization failed. %1").arg(diagnostics));
        }
        const QString message =
            tr("Не удалось инициализировать OpenGL 3.3 Core.\n"
               "Платформа Qt: %1\n"
               "Контекст не создан или не соответствует OpenGL 3.3 Core.\n"
               "Проверьте драйвер видеокарты и поддержку OpenGL (Wayland/EGL или XWayland).\n"
               "Подробности — в журнале приложения.")
                .arg(QGuiApplication::platformName());
        im.showGraphicsError(this, message);
    };
    QTimer::singleShot(0, this, checkContext);
    QTimer::singleShot(300, this, checkContext);
}

void ViewportWidget::paintGL() {
    Impl& im = *impl_;
    if (!im.glFunctionsReady_ || !im.glResourcesReady_) {
        QPainter painter(this);
        if (painter.isActive()) {
            painter.fillRect(rect(), QColor(22, 25, 31));
            painter.setPen(QColor(235, 238, 242));
            painter.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap,
                             tr("OpenGL 3.3 Core rendering is unavailable.\n"
                                "Check the graphics driver and OpenGL setup.\n"
                                "See the application log for shader/context diagnostics."));
        }
        return;
    }

    QOpenGLFunctions_3_3_Core& gl = *this;
    const GLuint defaultFbo = static_cast<GLuint>(defaultFramebufferObject());
    gl.glBindFramebuffer(GL_FRAMEBUFFER, defaultFbo);
    const GLenum fbStatus = gl.glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (fbStatus != GL_FRAMEBUFFER_COMPLETE) {
        const QString message = tr("Framebuffer QOpenGLWidget is incomplete (status 0x%1).\n"
                                   "See the application log for OpenGL diagnostics.")
                                    .arg(static_cast<quint32>(fbStatus), 0, 16);
        if (!im.contextFailureLogged_) {
            im.contextFailureLogged_ = true;
            im.logMessage("error", message);
        }
        im.showGraphicsError(this, message);
        return;
    }
    im.hideGraphicsError();
    if (im.options_.showFpsCounter) im.updateFpsSample();

    // Reset state that QPainter/Qt may leave behind on the shared context.
    gl.glBindVertexArray(0);
    gl.glUseProgram(0);
    gl.glActiveTexture(GL_TEXTURE0);
    gl.glDisable(GL_SCISSOR_TEST);
    gl.glDisable(GL_STENCIL_TEST);
    gl.glDisable(GL_CULL_FACE);
    gl.glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl.glDepthMask(GL_TRUE);
    gl.glBlendEquation(GL_FUNC_ADD);
    gl.glFrontFace(GL_CCW);

    const int vw = std::max(1, width());
    const int vh = std::max(1, height());
    const qreal dpr = devicePixelRatioF();
    const int fbW = std::max(1, static_cast<int>(std::lround(static_cast<double>(vw) * dpr)));
    const int fbH = std::max(1, static_cast<int>(std::lround(static_cast<double>(vh) * dpr)));
    gl.glViewport(0, 0, fbW, fbH);

    if (im.pendingInitialFrame_) {
        const bool natural = im.pendingInitialFrameNatural_;
        im.pendingInitialFrame_ = false;
        im.pendingInitialFrameNatural_ = false;
        im.initialFrameDone_ = true;
        if (natural) {
            im.fixedView_.reset();
            im.camera_.setOrthographic(false);
            im.camera_.setNaturalThreeQuarterView();
        }
        im.frameAll(this);
        if (natural) im.freeCamera_ = im.camera_;
    }

    im.syncResources(gl);

    Vec4 bg = im.options_.darkBackground ? Vec4(0.102f, 0.114f, 0.137f, 1.0f)
                                         : Vec4(0.878f, 0.898f, 0.925f, 1.0f);
    if (im.options_.diagnosticStage != RenderDiagnosticStage::Off) {
        // Stage 1: clearly coloured diagnostic background independent of model.
        bg = im.options_.darkBackground ? Vec4(0.16f, 0.38f, 0.46f, 1.0f) : Vec4(0.72f, 0.88f, 0.94f, 1.0f);
    }
    gl.glClearColor(bg.x, bg.y, bg.z, bg.w);
    gl.glClearDepth(1.0);
    gl.glDepthMask(GL_TRUE);
    gl.glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    im.drawCalls_ = 0;
    im.render(gl, vw, vh);
    const bool firstFrame = !im.firstFrameLogged_;
    im.drainGlErrors(gl, "frame render", firstFrame, firstFrame);

    if (firstFrame) {
        im.firstFrameLogged_ = true;
        im.loggedGpuMeshCount_ = Impl::gpuMeshCount(im.gpuPieces_);
        im.logMessage("success",
                      QStringLiteral("First frame rendered: defaultFramebufferObject=%1 (%2x%3, dpr=%4), GPU meshes=%5, draw calls=%6")
                          .arg(defaultFbo)
                          .arg(fbW)
                          .arg(fbH)
                          .arg(dpr)
                          .arg(im.loggedGpuMeshCount_)
                          .arg(im.drawCalls_));
    } else {
        const int gpuMeshes = Impl::gpuMeshCount(im.gpuPieces_);
        if (gpuMeshes != im.loggedGpuMeshCount_) {
            im.loggedGpuMeshCount_ = gpuMeshes;
            im.logMessage("info", QStringLiteral("GPU meshes: %1; draw calls: %2").arg(gpuMeshes).arg(im.drawCalls_));
        }
    }

    // Reset raw GL state before QPainter draws the HUD text.
    gl.glBindVertexArray(0);
    gl.glUseProgram(0);
    gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    gl.glActiveTexture(GL_TEXTURE1);
    gl.glBindTexture(GL_TEXTURE_2D, 0);
    gl.glActiveTexture(GL_TEXTURE0);
    gl.glBindTexture(GL_TEXTURE_2D, 0);
    gl.glDisable(GL_DEPTH_TEST);
    gl.glDisable(GL_CULL_FACE);
    gl.glDisable(GL_BLEND);
    gl.glDisable(GL_POLYGON_OFFSET_LINE);
    gl.glDisable(GL_POLYGON_OFFSET_FILL);
    gl.glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    gl.glDepthMask(GL_TRUE);
    gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    const bool hasBoxOverlay = im.input_.drag == DragKind::BoxSelect;
    const bool hasPivotLabel = im.options_.showPivots && im.hoveredPivot_ != kInvalidPiece &&
                               !im.hoverPivotLabel_.isEmpty();
    const bool hasObjectLabels = !im.objectLabels_.empty();
    const bool hasFpsCounter = im.options_.showFpsCounter && !im.fpsText_.isEmpty();
    const QString rotationHud = im.rotationHudText();
    if (!im.axisLabels_.empty() || !im.hudHint_.isEmpty() || hasBoxOverlay || hasPivotLabel ||
        !rotationHud.isEmpty() || hasObjectLabels || hasFpsCounter) {
        QPainter painter(this);
        if (painter.isActive()) {
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setRenderHint(QPainter::TextAntialiasing, true);
            if (!im.axisLabels_.empty()) {
                QFont font = painter.font();
                font.setBold(true);
                qreal pt = font.pointSizeF();
                if (pt <= 0.0) pt = 9.0;
                font.setPointSizeF(std::max(8.5, pt));
                painter.setFont(font);
                for (const AxisLabel& label : im.axisLabels_) {
                    painter.setPen(label.color);
                    painter.drawText(QRectF(label.x - 14.0, label.y - 11.0, 28.0, 22.0), Qt::AlignCenter, label.text);
                }
            }
            if (hasObjectLabels) {
                QFont font = painter.font();
                font.setBold(false);
                qreal pt = font.pointSizeF();
                if (pt <= 0.0) pt = 9.0;
                font.setPointSizeF(std::max(8.0, pt - 0.5));
                painter.setFont(font);
                const QFontMetrics fm(font);
                const qreal viewW = static_cast<qreal>(width());
                const qreal viewH = static_cast<qreal>(height());
                const qreal maxBoxW = std::max<qreal>(24.0, viewW - 8.0);
                for (const ObjectLabel& label : im.objectLabels_) {
                    QString text = label.text;
                    const int maxTextW = static_cast<int>(std::max<qreal>(8.0, maxBoxW - 12.0));
                    if (fm.horizontalAdvance(text) > maxTextW) {
                        text = fm.elidedText(text, Qt::ElideRight, maxTextW);
                    }
                    const qreal boxW =
                        std::min<qreal>(static_cast<qreal>(fm.horizontalAdvance(text)) + 12.0, maxBoxW);
                    const qreal boxH = static_cast<qreal>(fm.lineSpacing()) + 6.0;
                    qreal bx = static_cast<qreal>(label.x) + 8.0;
                    qreal by = static_cast<qreal>(label.y) - boxH - 6.0;
                    bx = std::clamp(bx, 4.0, std::max<qreal>(4.0, viewW - boxW - 4.0));
                    by = std::clamp(by, 4.0, std::max<qreal>(4.0, viewH - boxH - 4.0));
                    const QRectF box(bx, by, boxW, boxH);
                    const bool dark = im.options_.darkBackground;
                    const QColor bg = label.background.isValid()
                                          ? label.background
                                          : (dark ? QColor(14, 17, 22, 205) : QColor(250, 252, 255, 225));
                    const QColor fg = label.color.isValid()
                                          ? label.color
                                          : (dark ? QColor(232, 236, 242) : QColor(30, 34, 42));
                    painter.setPen(QPen(dark ? QColor(255, 255, 255, 45) : QColor(60, 70, 90, 70), 1.0));
                    painter.setBrush(bg);
                    painter.drawRoundedRect(box, 3.5, 3.5);
                    painter.setPen(fg);
                    painter.drawText(box.adjusted(6.0, 3.0, -6.0, -3.0), Qt::AlignCenter, text);
                }
            }
            if (hasBoxOverlay) {
                const QRectF selectRect(QPointF(std::min(im.input_.boxStart.x, im.input_.boxCurrent.x),
                                                std::min(im.input_.boxStart.y, im.input_.boxCurrent.y)),
                                        QPointF(std::max(im.input_.boxStart.x, im.input_.boxCurrent.x),
                                                std::max(im.input_.boxStart.y, im.input_.boxCurrent.y)));
                painter.save();
                painter.setClipRect(QRectF(0.0, 0.0, static_cast<qreal>(width()), static_cast<qreal>(height())));
                painter.setPen(QPen(QColor(130, 195, 255, 235), 1.5, Qt::SolidLine));
                painter.setBrush(QColor(95, 160, 255, 55));
                painter.drawRect(selectRect);
                painter.restore();
            }
            if (!im.hudHint_.isEmpty()) {
                QFont font = painter.font();
                font.setBold(false);
                qreal pt = font.pointSizeF();
                if (pt <= 0.0) pt = 9.0;
                font.setPointSizeF(std::max(8.0, pt - 0.5));
                painter.setFont(font);
                const QFontMetrics fm(font);
                const QStringList lines = im.hudHint_.split(QLatin1Char('\n'));
                const int lineH = fm.lineSpacing();
                int textW = 0;
                for (const QString& line : lines) textW = std::max(textW, fm.horizontalAdvance(line));
                const int textH = lineH * static_cast<int>(lines.size());
                const qreal boxW = std::min<qreal>(static_cast<qreal>(textW) + 20.0,
                                                   std::max<qreal>(120.0, static_cast<qreal>(width()) - 20.0));
                const qreal boxH = static_cast<qreal>(textH) + 12.0;
                const QRectF box(10.0, static_cast<qreal>(height()) - boxH - 10.0, boxW, boxH);
                const bool dark = im.options_.darkBackground;
                painter.setPen(QPen(dark ? QColor(255, 255, 255, 38) : QColor(120, 80, 0, 80), 1.0));
                painter.setBrush(dark ? QColor(14, 17, 22, 210) : QColor(252, 247, 234, 230));
                painter.drawRoundedRect(box, 5.0, 5.0);
                painter.setPen(dark ? QColor(255, 214, 132) : QColor(112, 68, 0));
                painter.drawText(box.adjusted(10.0, 5.0, -10.0, -5.0), Qt::AlignLeft | Qt::AlignVCenter, im.hudHint_);
            }
            if (!rotationHud.isEmpty()) {
                QFont font = painter.font();
                font.setBold(true);
                qreal pt = font.pointSizeF();
                if (pt <= 0.0) pt = 9.0;
                font.setPointSizeF(std::max(8.5, pt));
                painter.setFont(font);
                const QFontMetrics fm(font);
                const qreal boxW = std::min<qreal>(
                    static_cast<qreal>(fm.horizontalAdvance(rotationHud)) + 24.0,
                    std::max<qreal>(120.0, static_cast<qreal>(width()) - 20.0));
                const qreal boxH = static_cast<qreal>(fm.lineSpacing()) + 12.0;
                const QRectF box((static_cast<qreal>(width()) - boxW) * 0.5, 10.0, boxW, boxH);
                const bool dark = im.options_.darkBackground;
                painter.setPen(QPen(dark ? QColor(255, 205, 120, 170) : QColor(110, 70, 0, 150), 1.0));
                painter.setBrush(dark ? QColor(16, 20, 26, 225) : QColor(255, 250, 236, 235));
                painter.drawRoundedRect(box, 5.0, 5.0);
                painter.setPen(dark ? QColor(255, 235, 190) : QColor(70, 45, 0));
                painter.drawText(box.adjusted(10.0, 5.0, -10.0, -5.0), Qt::AlignCenter, rotationHud);
            }
            if (hasPivotLabel) {
                QFont font = painter.font();
                font.setBold(true);
                qreal pt = font.pointSizeF();
                if (pt <= 0.0) pt = 9.0;
                font.setPointSizeF(std::max(8.5, pt - 0.5));
                painter.setFont(font);
                const QFontMetrics fm(font);
                const QString text = im.hoverPivotLabel_;
                const qreal boxW = static_cast<qreal>(fm.horizontalAdvance(text)) + 16.0;
                const qreal boxH = static_cast<qreal>(fm.lineSpacing()) + 8.0;
                qreal bx = static_cast<qreal>(im.hoverPivotScreen_.x) + 14.0;
                qreal by = static_cast<qreal>(im.hoverPivotScreen_.y) - boxH - 12.0;
                bx = std::clamp(bx, 4.0, std::max(4.0, static_cast<qreal>(width()) - boxW - 4.0));
                by = std::clamp(by, 4.0, std::max(4.0, static_cast<qreal>(height()) - boxH - 4.0));
                const QRectF box(bx, by, boxW, boxH);
                const bool dark = im.options_.darkBackground;
                painter.setPen(QPen(dark ? QColor(255, 205, 120, 170) : QColor(110, 70, 0, 150), 1.0));
                painter.setBrush(dark ? QColor(16, 20, 26, 225) : QColor(255, 250, 236, 235));
                painter.drawRoundedRect(box, 4.0, 4.0);
                painter.setPen(dark ? QColor(255, 235, 190) : QColor(70, 45, 0));
                painter.drawText(box.adjusted(8.0, 4.0, -8.0, -4.0), Qt::AlignCenter, text);
            }
            if (hasFpsCounter) {
                QFont font = painter.font();
                font.setBold(true);
                qreal pt = font.pointSizeF();
                if (pt <= 0.0) pt = 9.0;
                font.setPointSizeF(std::max(9.0, pt));
                painter.setFont(font);
                const QFontMetrics fm(font);
                const QString text = im.fpsText_;
                const qreal maxBoxW = std::max<qreal>(40.0, static_cast<qreal>(width()) - 20.0);
                const qreal boxW = std::min<qreal>(
                    std::max<qreal>(static_cast<qreal>(fm.horizontalAdvance(text)) + 20.0, 82.0), maxBoxW);
                const qreal boxH = static_cast<qreal>(fm.lineSpacing()) + 10.0;
                const QRectF box(10.0, 10.0, boxW, boxH);
                const bool dark = im.options_.darkBackground;
                painter.setPen(QPen(dark ? QColor(255, 255, 255, 45) : QColor(60, 70, 90, 80), 1.0));
                painter.setBrush(dark ? QColor(14, 17, 22, 205) : QColor(250, 252, 255, 225));
                painter.drawRoundedRect(box, 4.0, 4.0);
                painter.setPen(dark ? QColor(210, 230, 255) : QColor(30, 44, 66));
                painter.drawText(box.adjusted(8.0, 4.0, -8.0, -4.0), Qt::AlignCenter, text);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

void ViewportWidget::mousePressEvent(QMouseEvent* event) {
    Impl& im = *impl_;
    setFocus(Qt::MouseFocusReason);
    const Vec2 pos(event->position().x(), event->position().y());
    const Qt::MouseButton button = event->button();
    const Qt::KeyboardModifiers mods = event->modifiers();

    // FPS navigation owns the mouse while RMB is still held. If the RMB
    // release event was lost, the next press arrives without RightButton in
    // `buttons`: end FPS capture and process this press normally.
    if (im.isFpsNavigationActive()) {
        if (event->buttons() & Qt::RightButton) {
            event->accept();
            return;
        }
        im.finishFpsNavigation(this);
        im.setSnapModifiers(this, mods.testFlag(Qt::ControlModifier),
                            mods.testFlag(Qt::ShiftModifier));
        im.updateHover(this, pos);
        im.applyCursor(this);
    }

    if (button == Qt::RightButton) {
        if (im.cancelInteractionInternal(this, true)) emit interactionCanceled();
        im.clearOverrides();
        im.hoverHandle_ = GizmoHandle::None;
        im.clearHoverPivot();
        im.hoveredOrientationView_.reset();
        if (im.fixedView_.has_value()) {
            // Leave the fixed axis-aligned view so free-look can rotate the
            // camera, but preserve the current orientation, projection, FOV
            // and scale (no forced switch to perspective).
            im.leaveFixedView();
            emit cameraChanged();
        }
        im.input_.pressPos = pos;
        im.input_.lastPos = pos;
        im.input_.button = Qt::RightButton;
        im.input_.drag = DragKind::FreeLook;
        im.input_.boxMoved = false;
        im.fpsInput_.beginCapture(this, QPointF(static_cast<qreal>(pos.x), static_cast<qreal>(pos.y)));
        im.fpsInput_.syncModifiers(mods);
        im.applyCursor(this);
        if (im.flyClock_.isValid()) im.flyClock_.restart();
        else im.flyClock_.start();
        im.flyTimer_.start(16);
        update();
        event->accept();
        return;
    }

    im.setSnapModifiers(this, mods.testFlag(Qt::ControlModifier), mods.testFlag(Qt::ShiftModifier));
    if (im.input_.drag != DragKind::None) {
        if (im.cancelInteractionInternal(this, true)) emit interactionCanceled();
    }
    im.clearOverrides();
    im.input_.pressPos = pos;
    im.input_.lastPos = pos;
    im.input_.button = button;
    im.input_.drag = DragKind::None;
    im.input_.boxMoved = false;

    // Clicking an axis of the top-right orientation indicator switches to the
    // corresponding fixed view (or restores the free camera when already active).
    if (button == Qt::LeftButton && !mods.testFlag(Qt::AltModifier) && im.options_.showOrientationGizmo) {
        const OrientationGizmoLayout navLayout =
            computeOrientationGizmoLayout(im.camera_, std::max(1, width()), std::max(1, height()));
        FixedView navView = FixedView::PosX;
        if (hitTestOrientationGizmo(navLayout, pos, &navView)) {
            im.enterFixedView(this, navView);
            event->accept();
            return;
        }
    }

    if (button == Qt::MiddleButton) {
        im.input_.drag = mods.testFlag(Qt::ShiftModifier) ? DragKind::Pan : DragKind::Orbit;
        im.hoverHandle_ = GizmoHandle::None;
        im.clearHoverPivot();
        im.applyCursor(this);
        update();
        event->accept();
        return;
    }
    if (button == Qt::LeftButton && mods.testFlag(Qt::AltModifier)) {
        im.input_.drag = DragKind::Pan;
        im.hoverHandle_ = GizmoHandle::None;
        im.clearHoverPivot();
        im.applyCursor(this);
        update();
        event->accept();
        return;
    }
    if (button == Qt::LeftButton) {
        const int vw = std::max(1, width());
        const int vh = std::max(1, height());
        const EditorTool currentTool = im.activeTool();
        const bool vertexPickModifier =
            currentTool == EditorTool::EditPivot && mods.testFlag(Qt::ControlModifier);
        // Ctrl+Click in Edit Pivot first tries to pick the nearest vertex (even
        // when it lies under a gizmo handle). If no vertex is near, the press
        // falls through to normal gizmo dragging so Ctrl can still snap pivots.
        if (vertexPickModifier && im.model_ && im.collisionTarget_ == CollisionEditTarget::None) {
            const SceneEval eval = evaluateScene(*im.model_, im.pose_, im.overrides_);
            const VertexSnapResult vr = findNearestVertex(eval, im.camera_, pos, vw, vh, 14.0f);
            if (vr.found) {
                im.hoverHandle_ = GizmoHandle::None;
                im.applyCursor(this);
                update();
                emit vertexPicked(vr.piece, vr.vertex);
                event->accept();
                return;
            }
        }
        if (im.model_ && im.gizmoVisible_ && im.options_.showTransformGizmo &&
            currentTool != EditorTool::Select && currentTool != EditorTool::BoxSelect) {
            if (im.beginGizmoDrag(*im.model_, im.pose_, pos, vw, vh)) {
                im.applyCursor(this);
                update();
                event->accept();
                return;
            }
        }
        if (currentTool == EditorTool::Select || currentTool == EditorTool::BoxSelect) {
            // Unified Select tool: always start a pending click/drag. A release
            // without movement performs single-object/empty-space selection;
            // crossing the DPI-aware drag threshold switches to rectangle select.
            im.input_.drag = (currentTool == EditorTool::BoxSelect) ? DragKind::BoxSelect : DragKind::ClickPending;
            im.input_.boxStart = pos;
            im.input_.boxCurrent = pos;
            im.input_.boxMods = mods;
            im.input_.boxMoved = false;
            im.hoverHandle_ = GizmoHandle::None;
            im.hoveredOrientationView_.reset();
            im.clearHoverPivot();
            im.applyCursor(this);
            update();
            event->accept();
            return;
        }
        if (im.collisionTarget_ == CollisionEditTarget::None) {
            im.input_.drag = DragKind::ClickPending;
            im.input_.boxStart = pos;
            im.input_.boxCurrent = pos;
            im.input_.boxMods = mods;
            im.input_.boxMoved = false;
            im.hoverHandle_ = GizmoHandle::None;
            im.applyCursor(this);
            update();
            event->accept();
            return;
        }
        event->accept();
        return;
    }
    QOpenGLWidget::mousePressEvent(event);
}

void ViewportWidget::mouseMoveEvent(QMouseEvent* event) {
    Impl& im = *impl_;
    const Vec2 pos(event->position().x(), event->position().y());
    if (im.isFpsNavigationActive()) {
        const Qt::KeyboardModifiers mods = event->modifiers();
        im.input_.lastPos = pos;
        auto finishFps = [&]() {
            im.finishFpsNavigation(this);
            im.setSnapModifiers(this, mods.testFlag(Qt::ControlModifier), mods.testFlag(Qt::ShiftModifier));
            im.updateHover(this, pos);
            im.applyCursor(this);
            update();
            event->accept();
        };
        if (!(event->buttons() & Qt::RightButton)) {
            // Lost the RMB release event: end navigation immediately.
            finishFps();
            return;
        }
        im.fpsInput_.syncModifiers(mods);
        QPointF deltaPx;
        if (!im.fpsInput_.handleMouseMove(this, QPointF(static_cast<qreal>(pos.x), static_cast<qreal>(pos.y)),
                                          &deltaPx)) {
            finishFps();
            return;
        }
        if (deltaPx.x() != 0.0 || deltaPx.y() != 0.0) {
            im.fpsController_.applyMouseLook(im.camera_, static_cast<float>(deltaPx.x()),
                                             static_cast<float>(deltaPx.y()));
            update();
            emit cameraChanged();
        }
        event->accept();
        return;
    }

    const Vec2 delta = pos - im.input_.lastPos;
    const float dpr = static_cast<float>(devicePixelRatioF());
    im.setSnapModifiers(this, event->modifiers().testFlag(Qt::ControlModifier),
                        event->modifiers().testFlag(Qt::ShiftModifier));

    if (im.input_.drag == DragKind::Orbit || im.input_.drag == DragKind::Pan) {
        if (!(event->buttons() & im.input_.button)) {
            im.input_.drag = DragKind::None;
            im.input_.button = Qt::NoButton;
            im.updateHover(this, pos);
            im.applyCursor(this);
            update();
            event->accept();
            return;
        }
        if (delta.x != 0.0f || delta.y != 0.0f) {
            switch (im.input_.drag) {
                case DragKind::Orbit:
                    im.leaveFixedView();
                    im.camera_.orbit(delta.x, delta.y);
                    break;
                case DragKind::Pan:
                    im.camera_.pan(delta.x, delta.y, height());
                    break;
                default:
                    break;
            }
            im.input_.lastPos = pos;
            update();
            emit cameraChanged();
        }
        event->accept();
        return;
    }

    if (im.input_.drag == DragKind::Gizmo && im.input_.gizmo.active) {
        const int vw = std::max(1, width());
        const int vh = std::max(1, height());
        if (!(event->buttons() & Qt::LeftButton)) {
            im.cancelGizmoDrag();
            im.input_.pressPos = pos;
            im.input_.lastPos = pos;
            im.updateHover(this, pos);
            im.applyCursor(this);
            update();
            event->accept();
            emit interactionCanceled();
            return;
        }
        if (!im.model_) {
            event->accept();
            return;
        }
        if (im.updateGizmoDrag(*im.model_, im.pose_, pos, vw, vh)) {
            const GizmoDragState& g = im.input_.gizmo;
            const GizmoTargetKind kind = g.kind;
            const EditorTool mode = g.mode;
            const PieceId piece = g.piece;
            const Transform transform = g.currentTransform;
            const Vec3 pivot = g.currentPivot;
            const CollisionEditTarget ct = g.collisionTarget;
            const CollisionVolume volume = g.currentVolume;
            update();
            if (kind == GizmoTargetKind::Piece) {
                if (mode == EditorTool::EditPivot) {
                    if (g.pieces.size() <= 1) emit pivotDragUpdated(piece, pivot);
                    else emit selectionPivotDragUpdated(g.currentPivotChanges);
                } else {
                    if (g.pieces.size() <= 1) emit transformDragUpdated(piece, transform);
                    else emit selectionTransformDragUpdated(g.currentChanges);
                }
            } else if (kind == GizmoTargetKind::Collision) {
                emit collisionDragUpdated(ct, piece, volume);
            }
        }
        event->accept();
        return;
    }

    if (im.input_.drag == DragKind::BoxSelect || im.input_.drag == DragKind::ClickPending) {
        if (!(event->buttons() & Qt::LeftButton)) {
            const bool wasBox = im.input_.drag == DragKind::BoxSelect;
            im.input_.drag = DragKind::None;
            im.input_.button = Qt::NoButton;
            im.input_.boxMoved = false;
            im.updateHover(this, pos);
            im.applyCursor(this);
            update();
            if (wasBox) emit interactionCanceled();
            event->accept();
            return;
        }
        im.input_.boxCurrent = pos;
        im.input_.lastPos = pos;
        if (isDragBeyondThreshold(im.input_.boxStart, pos, dpr)) {
            im.input_.boxMoved = true;
            if (im.input_.drag == DragKind::ClickPending) {
                const EditorTool currentTool = im.activeTool();
                if (currentTool == EditorTool::Select || currentTool == EditorTool::BoxSelect) {
                    im.input_.drag = DragKind::BoxSelect;
                }
            }
        }
        if (im.input_.drag == DragKind::BoxSelect) update();
        event->accept();
        return;
    }

    im.input_.lastPos = pos;
    if (im.updateHover(this, pos)) update();
}

void ViewportWidget::mouseReleaseEvent(QMouseEvent* event) {
    Impl& im = *impl_;
    const Vec2 pos(event->position().x(), event->position().y());
    im.input_.lastPos = pos;
    if (im.isFpsNavigationActive()) {
        if (event->button() != Qt::RightButton) {
            event->accept();
            return;
        }
        im.finishFpsNavigation(this);
        im.setSnapModifiers(this, event->modifiers().testFlag(Qt::ControlModifier),
                            event->modifiers().testFlag(Qt::ShiftModifier));
        im.updateHover(this, pos);
        im.applyCursor(this);
        update();
        event->accept();
        return;
    }
    const int vw = std::max(1, width());
    const int vh = std::max(1, height());
    const float dpr = static_cast<float>(devicePixelRatioF());
    im.setSnapModifiers(this, event->modifiers().testFlag(Qt::ControlModifier),
                        event->modifiers().testFlag(Qt::ShiftModifier));

    if (im.input_.drag == DragKind::Gizmo) {
        if (event->button() != Qt::LeftButton) {
            event->accept();
            return;
        }
        // Fold a release at an unprocessed position into the drag result.
        bool lateUpdate = false;
        if (im.input_.gizmo.active && im.model_ &&
            (pos.x != im.input_.gizmo.lastMouse.x || pos.y != im.input_.gizmo.lastMouse.y)) {
            lateUpdate = im.updateGizmoDrag(*im.model_, im.pose_, pos, vw, vh);
        }
        const GizmoDragState g = im.input_.gizmo;
        im.cancelGizmoDragState(); // keeps the preview override until setModel()
        if (g.moved) {
            update();
            if (g.kind == GizmoTargetKind::Piece) {
                if (g.mode == EditorTool::EditPivot) {
                    if (g.pieces.size() <= 1) {
                        if (lateUpdate) emit pivotDragUpdated(g.piece, g.currentPivot);
                        emit pivotDragFinished(g.piece, g.currentPivot, QStringLiteral("Move pivot"));
                    } else {
                        if (lateUpdate) emit selectionPivotDragUpdated(g.currentPivotChanges);
                        emit selectionPivotDragFinished(g.currentPivotChanges, QStringLiteral("Move pivot"));
                    }
                } else {
                    if (g.pieces.size() <= 1) {
                        if (lateUpdate) emit transformDragUpdated(g.piece, g.currentTransform);
                        emit transformDragFinished(g.piece, g.currentTransform, Impl::transformDescription(g.mode));
                    } else {
                        if (lateUpdate) emit selectionTransformDragUpdated(g.currentChanges);
                        emit selectionTransformDragFinished(g.currentChanges, Impl::transformDescription(g.mode));
                    }
                }
            } else if (g.kind == GizmoTargetKind::Collision) {
                if (lateUpdate) emit collisionDragUpdated(g.collisionTarget, g.piece, g.currentVolume);
                emit collisionDragFinished(g.collisionTarget, g.piece, g.currentVolume,
                                           Impl::collisionDescription(g.mode, g.collisionTarget));
            }
        } else {
            update();
        }
        im.updateHover(this, pos);
        im.applyCursor(this);
        event->accept();
        return;
    }

    if (im.input_.drag == DragKind::BoxSelect || im.input_.drag == DragKind::ClickPending) {
        if (event->button() != Qt::LeftButton) {
            event->accept();
            return;
        }
        const bool wasBox = im.input_.drag == DragKind::BoxSelect;
        const EditorTool currentTool = im.activeTool();
        const Vec2 boxStart = im.input_.boxStart;
        im.input_.boxCurrent = pos;
        const bool moved = im.input_.boxMoved || isDragBeyondThreshold(boxStart, pos, dpr);
        const Qt::KeyboardModifiers boxMods = im.input_.boxMods | event->modifiers();
        im.input_.drag = DragKind::None;
        im.input_.button = Qt::NoButton;
        im.input_.boxMoved = false;
        const SceneEval eval = im.model_ ? evaluateScene(*im.model_, im.pose_, im.overrides_) : SceneEval{};
        if (moved) {
            // Rectangle selection belongs to the unified Select tool (legacy
            // BoxSelect keeps its old behavior). Other tools ignore drags that
            // did not grab a gizmo/collision handle.
            if (wasBox || currentTool == EditorTool::Select || currentTool == EditorTool::BoxSelect) {
                const ScreenRect rect = normalizedScreenRect(boxStart, pos);
                std::vector<PieceId> hits;
                if (im.options_.xraySelection) {
                    hits = selectPiecesXRay(eval, im.camera_, rect, vw, vh, im.options_.showEmptyMarkers);
                } else {
                    VisibleBoxRect vrect;
                    vrect.x0 = rect.x0;
                    vrect.y0 = rect.y0;
                    vrect.x1 = rect.x1;
                    vrect.y1 = rect.y1;
                    hits = selectPiecesVisibleOnly(eval, im.camera_, vrect, vw, vh, im.options_.showEmptyMarkers);
                }
                update();
                emit boxSelectFinished(hits, boxMods);
            }
        } else {
            PieceId picked = im.hitTestPivotMarker(eval, pos, vw, vh);
            if (picked == kInvalidPiece) {
                const PickResult pick =
                    pickInScene(eval, im.camera_, pos.x, pos.y, vw, vh, im.options_.showEmptyMarkers);
                picked = pick.hit ? pick.piece : kInvalidPiece;
            }
            update();
            emit pieceClicked(picked, boxMods);
        }
        im.updateHover(this, pos);
        im.applyCursor(this);
        update();
        event->accept();
        return;
    }

    if (im.input_.drag == DragKind::Orbit || im.input_.drag == DragKind::Pan) {
        if (event->button() != im.input_.button) {
            event->accept();
            return;
        }
        im.input_.drag = DragKind::None;
        im.input_.button = Qt::NoButton;
        im.updateHover(this, pos);
        im.applyCursor(this);
        update();
        event->accept();
        return;
    }

    im.input_.button = Qt::NoButton;
    QOpenGLWidget::mouseReleaseEvent(event);
}

void ViewportWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    Impl& im = *impl_;
    if (im.isFpsNavigationActive()) {
        if (event->buttons() & Qt::RightButton) {
            event->accept();
            return;
        }
        im.finishFpsNavigation(this);
        im.setSnapModifiers(this, event->modifiers().testFlag(Qt::ControlModifier),
                            event->modifiers().testFlag(Qt::ShiftModifier));
        im.updateHover(this, Vec2(event->position().x(), event->position().y()));
        im.applyCursor(this);
    }
    if (event->button() != Qt::LeftButton) {
        // Forward rapid RMB/MMB double-clicks to the normal press path so the
        // second drag (FPS navigation or orbit) is not swallowed.
        mousePressEvent(event);
        return;
    }
    if (im.activeTool() == EditorTool::Select && !event->modifiers().testFlag(Qt::AltModifier)) {
        const int vw = std::max(1, width());
        const int vh = std::max(1, height());
        const SceneEval eval = im.model_ ? evaluateScene(*im.model_, im.pose_, im.overrides_) : SceneEval{};
        const PickResult pick = pickInScene(eval, im.camera_, event->position().x(), event->position().y(), vw, vh,
                                            im.options_.showEmptyMarkers);
        emit pieceDoubleClicked(pick.hit ? pick.piece : kInvalidPiece);
        event->accept();
        return;
    }
    // Non-Select tools: the second press of a double-click must behave like a
    // normal press so quick gizmo/box/click interactions are not swallowed.
    mousePressEvent(event);
}

void ViewportWidget::wheelEvent(QWheelEvent* event) {
    Impl& im = *impl_;
    if (im.input_.drag == DragKind::Gizmo || im.input_.drag == DragKind::BoxSelect ||
        im.input_.drag == DragKind::ClickPending) {
        event->accept();
        return;
    }
    float steps = 0.0f;
    const QPoint pixel = event->pixelDelta();
    const QPoint angle = event->angleDelta();
    if (pixel.y() != 0) {
        // Trackpads report smooth pixel deltas.
        steps = static_cast<float>(pixel.y()) / 60.0f;
    } else if (angle.y() != 0) {
        steps = static_cast<float>(angle.y()) / 120.0f;
    }
    if (steps != 0.0f) {
        if (im.isFpsNavigationActive()) {
            im.fpsController_.adjustSpeedByWheel(steps);
        } else {
            im.camera_.zoomSteps(steps);
            im.updateHover(this, im.input_.lastPos);
            update();
            emit cameraChanged();
        }
    }
    event->accept();
}

bool ViewportWidget::event(QEvent* event) {
    Impl& im = *impl_;
    if (event->type() == QEvent::ShortcutOverride && im.isFpsNavigationActive()) {
        event->accept();
        return true;
    }
    if (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::ApplicationDeactivate) {
        im.cancelFpsOnFocusLoss(this);
    }
    return QOpenGLWidget::event(event);
}

void ViewportWidget::keyPressEvent(QKeyEvent* event) {
    Impl& im = *impl_;
    const int key = event->key();
    if (im.isFpsNavigationActive()) {
        if (key == Qt::Key_Escape) {
            im.cancelInteractionInternal(this, true);
            im.setSnapModifiers(this, event->modifiers().testFlag(Qt::ControlModifier),
                                event->modifiers().testFlag(Qt::ShiftModifier));
            if (QWidget::mouseGrabber() == this) releaseMouse();
            im.hoverHandle_ = GizmoHandle::None;
            im.clearHoverPivot();
            im.applyCursor(this);
            update();
            emit interactionCanceled();
            event->accept();
            return;
        }
        im.fpsInput_.handleKeyPress(event);
        event->accept();
        return;
    }
    const Qt::KeyboardModifiers mods = event->modifiers();
    const bool ctrlKey = key == Qt::Key_Control;
    const bool shiftKey = key == Qt::Key_Shift;
    if (ctrlKey || shiftKey) {
        const bool ctrl = ctrlKey || mods.testFlag(Qt::ControlModifier);
        const bool shift = shiftKey || mods.testFlag(Qt::ShiftModifier);
        const bool changed = im.snapCtrl_ != ctrl || im.snapShift_ != shift;
        im.setSnapModifiers(this, ctrl, shift);
        if (changed && im.input_.drag == DragKind::Gizmo && im.input_.gizmo.active && im.model_) {
            const int vw = std::max(1, width());
            const int vh = std::max(1, height());
            if (im.updateGizmoDrag(*im.model_, im.pose_, im.input_.gizmo.lastMouse, vw, vh, true)) {
                const GizmoDragState& g = im.input_.gizmo;
                update();
                if (g.kind == GizmoTargetKind::Piece) {
                    if (g.mode == EditorTool::EditPivot) {
                        if (g.pieces.size() <= 1) emit pivotDragUpdated(g.piece, g.currentPivot);
                        else emit selectionPivotDragUpdated(g.currentPivotChanges);
                    } else {
                        if (g.pieces.size() <= 1) emit transformDragUpdated(g.piece, g.currentTransform);
                        else emit selectionTransformDragUpdated(g.currentChanges);
                    }
                } else if (g.kind == GizmoTargetKind::Collision) {
                    emit collisionDragUpdated(g.collisionTarget, g.piece, g.currentVolume);
                }
            }
        }
        event->accept();
        return;
    }
    if (key == Qt::Key_Escape) {
        const bool activeDrag = im.input_.drag == DragKind::Gizmo || im.input_.drag == DragKind::BoxSelect ||
                                im.input_.drag == DragKind::ClickPending || im.input_.drag == DragKind::Orbit ||
                                im.input_.drag == DragKind::Pan || im.input_.drag == DragKind::FreeLook;
        if (activeDrag) {
            im.cancelInteractionInternal(this, true);
            if (QWidget::mouseGrabber() == this) releaseMouse();
            im.hoverHandle_ = GizmoHandle::None;
            im.clearHoverPivot();
            im.applyCursor(this);
            update();
            emit interactionCanceled();
            event->accept();
            return;
        }
        // No active drag: discard any stale preview overrides and return to Select.
        const bool hadOverrides = im.overrides_.hasTransform || im.overrides_.hasPivot ||
                                  !im.overrides_.transformOverrides.empty() || !im.overrides_.pivotOverrides.empty();
        im.clearOverrides();
        if (hadOverrides) emit interactionCanceled();
        if (im.tools_) {
            if (im.tools_->activeTool() != EditorTool::Select) im.tools_->escape();
        } else if (im.fallbackTools_.activeTool() != EditorTool::Select) {
            im.fallbackTools_.escape();
        }
        update();
        event->accept();
        return;
    }
    if (key == Qt::Key_Home) {
        frameAll();
        event->accept();
        return;
    }
    if (key == Qt::Key_F) {
        focusOnSelection();
        event->accept();
        return;
    }
    // Fixed orthographic axis views: NumPad 1/3/7 (+Ctrl for negative axes).
    // Also accept the same keys without KeypadModifier when the viewport has focus.
    const bool ctrl = mods.testFlag(Qt::ControlModifier);
    const bool navAllowed = mods.testFlag(Qt::KeypadModifier) ||
                            (!mods.testFlag(Qt::AltModifier) && !mods.testFlag(Qt::MetaModifier));
    if (navAllowed) {
        if (key == Qt::Key_1) {
            setFixedView(ctrl ? FixedView::NegZ : FixedView::PosZ);
            event->accept();
            return;
        }
        if (key == Qt::Key_3) {
            setFixedView(ctrl ? FixedView::NegX : FixedView::PosX);
            event->accept();
            return;
        }
        if (key == Qt::Key_7) {
            setFixedView(ctrl ? FixedView::NegY : FixedView::PosY);
            event->accept();
            return;
        }
        if (key == Qt::Key_5 && !ctrl) {
            setProjectionOrthographic(!isOrthographic());
            event->accept();
            return;
        }
    }
    QOpenGLWidget::keyPressEvent(event);
}

void ViewportWidget::keyReleaseEvent(QKeyEvent* event) {
    Impl& im = *impl_;
    const int key = event->key();
    if (im.isFpsNavigationActive()) {
        im.fpsInput_.handleKeyRelease(event);
        event->accept();
        return;
    }
    const Qt::KeyboardModifiers mods = event->modifiers();
    if (key == Qt::Key_Control || key == Qt::Key_Shift) {
        const bool ctrl = key == Qt::Key_Control ? false : (im.snapCtrl_ || mods.testFlag(Qt::ControlModifier));
        const bool shift = key == Qt::Key_Shift ? false : (im.snapShift_ || mods.testFlag(Qt::ShiftModifier));
        const bool changed = im.snapCtrl_ != ctrl || im.snapShift_ != shift;
        im.setSnapModifiers(this, ctrl, shift);
        if (changed && im.input_.drag == DragKind::Gizmo && im.input_.gizmo.active && im.model_) {
            const int vw = std::max(1, width());
            const int vh = std::max(1, height());
            if (im.updateGizmoDrag(*im.model_, im.pose_, im.input_.gizmo.lastMouse, vw, vh, true)) {
                const GizmoDragState& g = im.input_.gizmo;
                update();
                if (g.kind == GizmoTargetKind::Piece) {
                    if (g.mode == EditorTool::EditPivot) {
                        if (g.pieces.size() <= 1) emit pivotDragUpdated(g.piece, g.currentPivot);
                        else emit selectionPivotDragUpdated(g.currentPivotChanges);
                    } else {
                        if (g.pieces.size() <= 1) emit transformDragUpdated(g.piece, g.currentTransform);
                        else emit selectionTransformDragUpdated(g.currentChanges);
                    }
                } else if (g.kind == GizmoTargetKind::Collision) {
                    emit collisionDragUpdated(g.collisionTarget, g.piece, g.currentVolume);
                }
            }
        }
        event->accept();
        return;
    }
    QOpenGLWidget::keyReleaseEvent(event);
}

void ViewportWidget::focusOutEvent(QFocusEvent* event) {
    Impl& im = *impl_;
    im.setSnapModifiers(this, false, false);
    im.hoveredOrientationView_.reset();
    if (im.input_.drag != DragKind::None || im.fpsInput_.isCapturing()) {
        if (im.cancelInteractionInternal(this, true)) {
            im.hoverHandle_ = GizmoHandle::None;
            im.clearHoverPivot();
            im.applyCursor(this);
            update();
            emit interactionCanceled();
        }
    }
    QOpenGLWidget::focusOutEvent(event);
}

void ViewportWidget::leaveEvent(QEvent* event) {
    Impl& im = *impl_;
    if (im.input_.drag == DragKind::None) {
        if (im.hoverHandle_ != GizmoHandle::None || im.hoveredPivot_ != kInvalidPiece ||
            im.hoveredOrientationView_.has_value()) {
            im.hoverHandle_ = GizmoHandle::None;
            im.clearHoverPivot();
            im.hoveredOrientationView_.reset();
            im.applyCursor(this);
            update();
        }
    }
    QOpenGLWidget::leaveEvent(event);
}

} // namespace rme::renderer