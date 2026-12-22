#pragma once

#include "core/Mesh.h"
#include "core/Types.h"
#include "core/Result.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace rme {

struct Model;

enum class AnimationChannel { Position, Rotation, Scale, Visibility };

struct Keyframe {
    double time = 0.0; // seconds
    Vec3 value{0.0f};  // Position/Rotation: additive delta (rotation in degrees), Scale: multiplier, Visibility: x > 0.5
};

struct AnimationTrack {
    PieceId piece = 0;
    AnimationChannel channel = AnimationChannel::Rotation;
    std::vector<Keyframe> keyframes; // kept sorted by time
};

struct Animation {
    std::string name = "animation";
    double duration = 2.0; // seconds
    bool loop = true;
    std::vector<AnimationTrack> tracks;
};

struct PiecePose {
    bool hasPosition = false;
    Vec3 positionDelta{0.0f};
    bool hasRotation = false;
    Vec3 rotationDeltaDegrees{0.0f};
    bool hasScale = false;
    Vec3 scaleMultiplier{1.0f};
    bool hasVisibility = false;
    bool visible = true;
};

struct AnimationPose {
    std::unordered_map<PieceId, PiecePose> pieces;
};

enum class AnimationTemplate {
    TurretRotation,
    WheelSpin,
    PropellerSpin,
    DoorOpen,
    DeployLegs,
    RadarRotation,
    Recoil,
    TrackMotion,
};

const char* animationChannelName(AnimationChannel channel);
const char* animationTemplateName(AnimationTemplate tmpl);
const char* animationTemplateLabel(AnimationTemplate tmpl);
std::vector<AnimationTemplate> allAnimationTemplates();

/// Samples additive animation deltas at timeSeconds. Linear interpolation for
/// position/rotation/scale, step interpolation for visibility. Values outside
/// the keyed range clamp to the first/last key.
AnimationPose evaluateAnimation(const Animation& animation, double timeSeconds);

/// Builds a ready-to-use animation template for targetPiece (a root or empty
/// target falls back to the first non-empty child when that makes sense).
Animation makeAnimationTemplate(AnimationTemplate tmpl, const Model& model, PieceId targetPiece,
                                double duration = 2.0);

/// Track/keyframe helpers. Time is clamped to [0, duration].
AnimationTrack* findTrack(Animation& animation, PieceId piece, AnimationChannel channel);
const AnimationTrack* findTrack(const Animation& animation, PieceId piece, AnimationChannel channel);
AnimationTrack& ensureTrack(Animation& animation, PieceId piece, AnimationChannel channel);
/// Inserts or replaces a keyframe at time (epsilon 1e-4). Returns the keyframe time.
double setKeyframe(Animation& animation, PieceId piece, AnimationChannel channel, double time, const Vec3& value);
bool removeKeyframe(Animation& animation, PieceId piece, AnimationChannel channel, double time, double epsilon = 1e-4);
void removeTrack(Animation& animation, PieceId piece, AnimationChannel channel);
void pruneEmptyTracks(Animation& animation);
/// Ensures all referenced pieces exist and tracks are sorted; returns number of dropped tracks.
size_t sanitizeAnimation(Animation& animation, const Model& model);

} // namespace rme
