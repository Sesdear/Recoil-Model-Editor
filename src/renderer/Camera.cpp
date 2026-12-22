#include "renderer/Camera.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace rme::renderer {

namespace {

constexpr float kOrbitSensitivity = 0.008f;   // radians per pixel
constexpr float kFreeLookSensitivity = 0.006f;
constexpr float kPitchLimit = 1.5620697f;     // 89.5 degrees (avoid pole flip)
constexpr float kMinDistance = 0.005f;
constexpr float kMaxDistance = 1.0e6f;
constexpr float kNaturalYaw = 0.6f;
constexpr float kNaturalPitch = 0.42f;
constexpr float kFramingMargin = 1.12f;
constexpr float kMinFrameRadius = 0.05f;
constexpr float kDefaultFovYDegrees = 45.0f;
constexpr float kMinFovYDegrees = 10.0f;
constexpr float kMaxFovYDegrees = 120.0f;
constexpr float kOrthoHalfFovTangent = 0.41421356f; // tan(45deg / 2)

bool isFiniteVec3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

float clampFinite(float v, float lo, float hi) {
    if (!std::isfinite(v)) return lo;
    return std::clamp(v, lo, hi);
}

Vec3 sanitizeOr(const Vec3& v, const Vec3& fallback) {
    return (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) ? v : fallback;
}

float normalizedYaw(float yaw) {
    if (!std::isfinite(yaw)) return 0.0f;
    constexpr float twoPi = 2.0f * kPi;
    yaw = std::fmod(yaw, twoPi);
    if (yaw > kPi) yaw -= twoPi;
    if (yaw < -kPi) yaw += twoPi;
    return yaw;
}

} // namespace

const char* fixedViewName(FixedView view) {
    switch (view) {
    case FixedView::PosX: return "+X";
    case FixedView::NegX: return "-X";
    case FixedView::PosY: return "+Y";
    case FixedView::NegY: return "-Y";
    case FixedView::PosZ: return "+Z";
    case FixedView::NegZ: return "-Z";
    }
    return "";
}

Vec3 fixedViewDirection(FixedView view) {
    switch (view) {
    case FixedView::PosX: return Vec3(1.0f, 0.0f, 0.0f);
    case FixedView::NegX: return Vec3(-1.0f, 0.0f, 0.0f);
    case FixedView::PosY: return Vec3(0.0f, 1.0f, 0.0f);
    case FixedView::NegY: return Vec3(0.0f, -1.0f, 0.0f);
    case FixedView::PosZ: return Vec3(0.0f, 0.0f, 1.0f);
    case FixedView::NegZ: return Vec3(0.0f, 0.0f, -1.0f);
    }
    return Vec3(0.0f, 0.0f, 1.0f);
}

Camera::Camera() = default;

void Camera::setTarget(const Vec3& target) {
    target_ = sanitizeOr(target, Vec3(0.0f));
}

void Camera::setDistance(float distance) {
    if (!std::isfinite(distance)) return;
    distance_ = std::clamp(distance, kMinDistance, kMaxDistance);
}

Vec3 Camera::eyeOffsetDirection() const {
    const float cp = std::cos(pitch_);
    return Vec3(std::sin(yaw_) * cp, std::sin(pitch_), std::cos(yaw_) * cp);
}

Vec3 Camera::upHint() const {
    // Near the poles the regular +Y hint degenerates. Use the continuous limit
    // of the lookAt up vector as pitch approaches +/-90deg for the current yaw
    // so free camera rotation never produces a roll discontinuity.
    const float halfPi = kPi * 0.5f;
    if (pitch_ >= halfPi) return Vec3(-std::sin(yaw_), 0.0f, -std::cos(yaw_));
    if (pitch_ <= -halfPi) return Vec3(std::sin(yaw_), 0.0f, std::cos(yaw_));
    return Vec3(0.0f, 1.0f, 0.0f);
}

Vec3 Camera::eye() const {
    return target_ + eyeOffsetDirection() * distance_;
}

Vec3 Camera::forward() const {
    return -eyeOffsetDirection();
}

Vec3 Camera::right() const {
    Vec3 r = glm::cross(forward(), upHint());
    const float len = glm::length(r);
    if (len < 1e-6f) return Vec3(1.0f, 0.0f, 0.0f);
    return r / len;
}

Vec3 Camera::up() const {
    return glm::normalize(glm::cross(right(), forward()));
}

float Camera::nearPlane() const {
    // Keep the near plane strictly in front of the eye but closer than the
    // target even at minimum zoom distance.
    return std::clamp(distance_ * 0.002f, 1.0e-4f, 50.0f);
}

float Camera::farPlane() const {
    return std::max(5000.0f, distance_ * 200.0f + 5000.0f);
}

Mat4 Camera::view() const {
    return glm::lookAt(eye(), target_, upHint());
}

Mat4 Camera::projection(float aspect) const {
    const float safeAspect = std::isfinite(aspect) && aspect > 1e-4f ? aspect : 1.0f;
    const float znear = nearPlane();
    const float zfar = farPlane();
    if (orthographic_) {
        // Use a positive near plane so geometry behind the camera eye maps
        // outside the depth range instead of winning the depth test over
        // geometry in front.
        const float halfH = distance_ * kOrthoHalfFovTangent;
        const float halfW = halfH * safeAspect;
        return glm::ortho(-halfW, halfW, -halfH, halfH, znear, zfar);
    }
    return glm::perspective(fovYRadians_, safeAspect, znear, zfar);
}

Mat4 Camera::viewProjection(float aspect) const {
    return projection(aspect) * view();
}

void Camera::setOrbit(const Vec3& target, float distance, float yaw, float pitch) {
    setTarget(target);
    if (std::isfinite(distance)) setDistance(distance);
    if (std::isfinite(yaw)) yaw_ = normalizedYaw(yaw);
    if (std::isfinite(pitch)) pitch_ = std::clamp(pitch, -kPitchLimit, kPitchLimit);
}

void Camera::setYawPitch(float yaw, float pitch) {
    if (std::isfinite(yaw)) yaw_ = normalizedYaw(yaw);
    // Presets may request exactly +/-90deg; interactive orbit clamps below.
    if (std::isfinite(pitch)) pitch_ = std::clamp(pitch, -1.5707964f, 1.5707964f);
}

void Camera::setNaturalThreeQuarterView() {
    yaw_ = normalizedYaw(kNaturalYaw);
    pitch_ = kNaturalPitch;
}

float Camera::fovYDegrees() const {
    return fovYRadians_ * (180.0f / kPi);
}

void Camera::setFovYDegrees(float degrees) {
    const float clamped = (std::isfinite(degrees) && degrees > 0.0f)
                              ? std::clamp(degrees, kMinFovYDegrees, kMaxFovYDegrees)
                              : kDefaultFovYDegrees;
    fovYRadians_ = clamped * (kPi / 180.0f);
}

void Camera::setFovYRadians(float radians) {
    if (!std::isfinite(radians) || radians <= 0.0f) {
        resetFov();
        return;
    }
    setFovYDegrees(radians * (180.0f / kPi));
}

void Camera::resetFov() {
    setFovYDegrees(kDefaultFovYDegrees);
}

void Camera::setFixedView(FixedView view) {
    const float halfPi = kPi * 0.5f;
    switch (view) {
    case FixedView::PosX: setYawPitch(halfPi, 0.0f); break;
    case FixedView::NegX: setYawPitch(-halfPi, 0.0f); break;
    case FixedView::PosY: setYawPitch(0.0f, halfPi); break;
    case FixedView::NegY: setYawPitch(0.0f, -halfPi); break;
    case FixedView::PosZ: setYawPitch(0.0f, 0.0f); break;
    case FixedView::NegZ: setYawPitch(kPi, 0.0f); break;
    }
}

void Camera::orbit(float dxPixels, float dyPixels) {
    if (!std::isfinite(dxPixels) || !std::isfinite(dyPixels)) return;
    yaw_ = normalizedYaw(yaw_ - dxPixels * kOrbitSensitivity);
    // Dragging right moves the camera left so the scene follows the cursor;
    // dragging down raises the camera so the top of the object tips forward.
    // Clamping also nudges the polar presets off the pole on the first drag.
    pitch_ = clampFinite(pitch_ + dyPixels * kOrbitSensitivity, -kPitchLimit, kPitchLimit);
}

void Camera::rotateInPlace(float yawDeltaRadians, float pitchDeltaRadians) {
    if (!std::isfinite(yawDeltaRadians) || !std::isfinite(pitchDeltaRadians)) return;
    if (yawDeltaRadians == 0.0f && pitchDeltaRadians == 0.0f) return;
    const Vec3 eyePos = eye();
    yaw_ = normalizedYaw(yaw_ + normalizedYaw(yawDeltaRadians));
    if (pitchDeltaRadians != 0.0f) {
        const double pitchSum =
            static_cast<double>(pitch_) + static_cast<double>(pitchDeltaRadians);
        pitch_ = static_cast<float>(
            std::clamp(pitchSum, -static_cast<double>(kPitchLimit), static_cast<double>(kPitchLimit)));
    }
    // Keep the eye in place and swing the look target around it:
    // eye() = target + offsetDir * distance = target - forward * distance.
    target_ = eyePos + forward() * distance_;
}

void Camera::freeLook(float dxPixels, float dyPixels) {
    if (!std::isfinite(dxPixels) || !std::isfinite(dyPixels)) return;
    // Mouse right turns the view right; mouse down pitches the view downward
    // (camera eye rises above the target, matching the orbit drag convention).
    rotateInPlace(-dxPixels * kFreeLookSensitivity, dyPixels * kFreeLookSensitivity);
}

void Camera::pan(float dxPixels, float dyPixels, int viewportHeight) {
    if (!std::isfinite(dxPixels) || !std::isfinite(dyPixels)) return;
    const float wpp = worldPerPixel(target_, std::max(1, viewportHeight));
    target_ -= right() * (dxPixels * wpp);
    target_ += up() * (dyPixels * wpp);
}

void Camera::zoomByFactor(float factor) {
    if (!std::isfinite(factor) || factor <= 0.0f) return;
    distance_ = clampFinite(distance_ * factor, kMinDistance, kMaxDistance);
}

void Camera::zoomSteps(float steps) {
    if (!std::isfinite(steps)) return;
    steps = std::clamp(steps, -30.0f, 30.0f);
    zoomByFactor(std::pow(0.87f, steps));
}

void Camera::fly(const Vec3& worldDelta) {
    if (!std::isfinite(worldDelta.x) || !std::isfinite(worldDelta.y) || !std::isfinite(worldDelta.z)) return;
    target_ += worldDelta;
}

void Camera::frameSphere(const Vec3& center, float radius, float aspect) {
    const Vec3 c = sanitizeOr(center, Vec3(0.0f));
    float r = std::isfinite(radius) ? radius : 1.0f;
    r = std::max(r, kMinFrameRadius);
    const float safeAspect = (std::isfinite(aspect) && aspect > 1e-4f) ? aspect : 1.0f;
    float distance = 0.0f;
    if (orthographic_) {
        const float narrowestHalfExtent = std::max(1e-4f, std::min(1.0f, safeAspect));
        distance = r * kFramingMargin / (kOrthoHalfFovTangent * narrowestHalfExtent);
    } else {
        const float halfFovY = fovYRadians_ * 0.5f;
        const float halfFovX = std::atan(std::tan(halfFovY) * safeAspect);
        const float halfAngle = std::max(1e-7f, std::min(halfFovY, halfFovX));
        distance = r / std::sin(halfAngle) * kFramingMargin;
    }
    target_ = c;
    distance_ = clampFinite(distance, kMinDistance, kMaxDistance);
}

void Camera::frameBounds(const BoundingBox& bounds, float aspect, float margin) {
    if (!bounds.valid || !isFiniteVec3(bounds.min) || !isFiniteVec3(bounds.max)) {
        frameSphere(Vec3(0.0f), 1.0f, aspect);
        return;
    }
    const Vec3 center = bounds.center();
    if (!isFiniteVec3(center)) {
        frameSphere(Vec3(0.0f), 1.0f, aspect);
        return;
    }
    const float safeAspect = (std::isfinite(aspect) && aspect > 1e-4f) ? aspect : 1.0f;
    const float safeMargin = (std::isfinite(margin) && margin > 0.0f)
                                 ? std::clamp(margin, 1.0f, 4.0f)
                                 : kFramingMargin;
    const float halfFovY = fovYRadians_ * 0.5f;
    const float tanY = orthographic_ ? kOrthoHalfFovTangent : std::tan(halfFovY);
    const float tanX = tanY * safeAspect;
    if (!std::isfinite(tanY) || !std::isfinite(tanX) || !(tanY > 0.0f) || !(tanX > 0.0f)) {
        target_ = center;
        distance_ = clampFinite(kMinFrameRadius / std::sin(0.05f) * safeMargin, kMinDistance,
                                kMaxDistance);
        return;
    }

    const Vec3 toEye = eyeOffsetDirection();
    const Vec3 rightDir = right();
    const Vec3 upDir = up();
    float maxA = -std::numeric_limits<float>::infinity();
    float perspNeed = 0.0f;
    float orthoNeed = 0.0f;
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner((i & 1) ? bounds.max.x : bounds.min.x,
                          (i & 2) ? bounds.max.y : bounds.min.y,
                          (i & 4) ? bounds.max.z : bounds.min.z);
        const Vec3 off = corner - center;
        const float a = glm::dot(off, toEye);
        const float extentX = std::fabs(glm::dot(off, rightDir)) / tanX;
        const float extentY = std::fabs(glm::dot(off, upDir)) / tanY;
        const float screenExtent = std::max(extentX, extentY);
        orthoNeed = std::max(orthoNeed, safeMargin * screenExtent);
        perspNeed = std::max(perspNeed, a + safeMargin * screenExtent);
        maxA = std::max(maxA, a);
    }
    if (!std::isfinite(maxA) || !std::isfinite(perspNeed) || !std::isfinite(orthoNeed)) {
        frameSphere(center, kMinFrameRadius, safeAspect);
        return;
    }

    const float halfFovX = std::atan(tanX);
    const float halfAngle = std::max(1e-7f, std::min(halfFovY, halfFovX));
    const float minDistance =
        orthographic_
            ? kMinFrameRadius * safeMargin /
                  (kOrthoHalfFovTangent * std::max(1e-4f, std::min(1.0f, safeAspect)))
            : kMinFrameRadius / std::sin(halfAngle) * safeMargin;
    float distance = orthographic_ ? orthoNeed : perspNeed;
    if (!orthographic_) {
        // Keep the nearest box corner comfortably in front of the eye and
        // beyond the near plane, even for a point/line aligned with the view.
        distance = std::max(distance, maxA + kMinFrameRadius);
        if (maxA > 0.0f) distance = std::max(distance, maxA / 0.98f);
    }
    distance = std::max(distance, minDistance);
    target_ = center;
    distance_ = clampFinite(distance, kMinDistance, kMaxDistance);
}

float Camera::worldPerPixel(const Vec3& atPoint, int viewportHeight) const {
    const float h = static_cast<float>(std::max(1, viewportHeight));
    if (orthographic_) {
        const float orthoHeight = 2.0f * distance_ * kOrthoHalfFovTangent;
        return orthoHeight / h;
    }
    const float halfFovTan = std::tan(fovYRadians_ * 0.5f);
    const float depth = std::max(glm::dot(atPoint - eye(), forward()), 1e-3f);
    return 2.0f * depth * halfFovTan / h;
}

Ray Camera::rayThroughPixel(float px, float py, int width, int height) const {
    const float w = static_cast<float>(std::max(1, width));
    const float h = static_cast<float>(std::max(1, height));
    const float aspect = w / h;
    const float ndcX = (px / w) * 2.0f - 1.0f;
    const float ndcY = 1.0f - (py / h) * 2.0f;
    const Mat4 vp = viewProjection(aspect);
    const Mat4 inv = glm::inverse(vp);
    Vec4 nearH = inv * Vec4(ndcX, ndcY, -1.0f, 1.0f);
    Vec4 farH = inv * Vec4(ndcX, ndcY, 1.0f, 1.0f);
    Ray ray;
    if (std::fabs(nearH.w) < 1e-8f || std::fabs(farH.w) < 1e-8f) return ray;
    const Vec3 pA = Vec3(nearH) / nearH.w;
    const Vec3 pB = Vec3(farH) / farH.w;
    // Choose the point closer to the eye along the view direction as the ray
    // origin and keep the direction pointing into the scene.
    const Vec3 eyePos = eye();
    const Vec3 viewForward = forward();
    const float depthA = glm::dot(pA - eyePos, viewForward);
    const float depthB = glm::dot(pB - eyePos, viewForward);
    const bool aIsNear = depthA <= depthB;
    ray.origin = aIsNear ? pA : pB;
    const Vec3 dir = (aIsNear ? pB : pA) - ray.origin;
    const float len = glm::length(dir);
    ray.direction = len > 1e-8f ? dir / len : Vec3(0.0f, 0.0f, -1.0f);
    return ray;
}

ScreenPoint Camera::project(const Vec3& world, int width, int height) const {
    ScreenPoint out;
    const float w = static_cast<float>(std::max(1, width));
    const float h = static_cast<float>(std::max(1, height));
    const Mat4 vp = viewProjection(w / h);
    const Vec4 clip = vp * Vec4(world, 1.0f);
    if (!std::isfinite(clip.x) || !std::isfinite(clip.y) || !std::isfinite(clip.z) || !std::isfinite(clip.w)) {
        return out;
    }
    if (clip.w <= 1e-6f) return out;
    const float invW = 1.0f / clip.w;
    const float ndcX = clip.x * invW;
    const float ndcY = clip.y * invW;
    const float ndcZ = clip.z * invW;
    if (!std::isfinite(ndcZ) || ndcZ < -1.0f || ndcZ > 1.0f) return out;
    out.x = (ndcX * 0.5f + 0.5f) * w;
    out.y = (0.5f - ndcY * 0.5f) * h;
    out.ndcZ = ndcZ;
    out.visible = true;
    return out;
}

bool intersectRayPlane(const Ray& ray, const Vec3& planePoint, const Vec3& planeNormal, Vec3* hit) {
    const float len = glm::length(planeNormal);
    if (len < 1e-8f || !std::isfinite(len)) return false;
    const Vec3 n = planeNormal / len;
    const float denom = glm::dot(ray.direction, n);
    if (std::fabs(denom) < 1e-6f) return false;
    const float t = glm::dot(planePoint - ray.origin, n) / denom;
    if (!std::isfinite(t)) return false;
    const Vec3 p = ray.origin + ray.direction * t;
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    if (hit) *hit = p;
    return true;
}

bool closestRayLineParam(const Ray& ray, const Vec3& lineOrigin, const Vec3& lineDir, float* tLine) {
    const float lineLen = glm::length(lineDir);
    if (lineLen < 1e-8f || !std::isfinite(lineLen)) return false;
    const Vec3 u = ray.direction; // normalized
    const Vec3 v = lineDir / lineLen;
    const Vec3 w0 = lineOrigin - ray.origin;
    const float b = glm::dot(u, v);
    const float denom = 1.0f - b * b;
    if (denom < 1e-5f) return false;
    const float d = glm::dot(u, w0);
    const float e = glm::dot(v, w0);
    // t is the signed world-space distance along the normalized line direction.
    const float t = (b * d - e) / denom;
    if (!std::isfinite(t)) return false;
    if (tLine) *tLine = t;
    return true;
}

} // namespace rme::renderer
