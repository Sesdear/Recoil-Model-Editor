#include "animation/Animation.h"

#include "core/Model.h"
#include "core/Transform.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string_view>
#include <utility>

namespace rme {

namespace {

constexpr double kKeyTimeEpsilon = 1e-4;
constexpr double kMinTemplateDuration = 0.1;

bool isValidChannel(AnimationChannel channel) {
    switch (channel) {
        case AnimationChannel::Position:
        case AnimationChannel::Rotation:
        case AnimationChannel::Scale:
        case AnimationChannel::Visibility:
            return true;
    }
    return false;
}

bool isFiniteNumber(double value) {
    return std::isfinite(value);
}

double effectiveDuration(const Animation& animation) {
    return (isFiniteNumber(animation.duration) && animation.duration > 0.0) ? animation.duration : 0.0;
}

double clampToDuration(double time, double duration) {
    if (std::isnan(time)) return 0.0;
    if (time <= 0.0) return 0.0;
    if (time >= duration) return duration;
    return time;
}

std::vector<Keyframe> sortedValidKeys(const std::vector<Keyframe>& keyframes) {
    std::vector<Keyframe> keys;
    keys.reserve(keyframes.size());
    for (const Keyframe& key : keyframes) {
        if (!isFiniteNumber(key.time) || !isFinite(key.value)) continue;
        keys.push_back(key);
    }
    std::stable_sort(keys.begin(), keys.end(), [](const Keyframe& a, const Keyframe& b) {
        return a.time < b.time;
    });
    return keys;
}

void sortAndDedupeKeys(std::vector<Keyframe>& keys) {
    std::stable_sort(keys.begin(), keys.end(), [](const Keyframe& a, const Keyframe& b) {
        return a.time < b.time;
    });
    std::vector<Keyframe> result;
    result.reserve(keys.size());
    for (const Keyframe& key : keys) {
        if (!result.empty() && std::fabs(key.time - result.back().time) <= kKeyTimeEpsilon) {
            result.back() = key; // later key wins
        } else {
            result.push_back(key);
        }
    }
    keys = std::move(result);
}

bool nameContainsCaseInsensitive(const std::string& name, std::string_view needle) {
    if (needle.empty() || needle.size() > name.size()) return false;
    auto lower = [](char c) {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    for (size_t i = 0; i + needle.size() <= name.size(); ++i) {
        bool matches = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (lower(name[i + j]) != lower(needle[j])) {
                matches = false;
                break;
            }
        }
        if (matches) return true;
    }
    return false;
}

const char* templateTargetKeyword(AnimationTemplate tmpl) {
    switch (tmpl) {
        case AnimationTemplate::WheelSpin: return "wheel";
        case AnimationTemplate::RadarRotation: return "radar";
        case AnimationTemplate::TrackMotion: return "track";
        default: return nullptr;
    }
}

PieceId resolveTemplateTarget(const Model& model, PieceId requested, AnimationTemplate tmpl) {
    if (requested != kInvalidPiece && model.findPiece(requested) != nullptr) {
        return requested;
    }

    std::vector<const Piece*> nonRoot;
    nonRoot.reserve(model.pieces.size());
    for (const Piece& piece : model.pieces) {
        if (piece.id != kRootPieceId) nonRoot.push_back(&piece);
    }

    const char* keyword = templateTargetKeyword(tmpl);
    if (keyword != nullptr) {
        for (const Piece* piece : nonRoot) {
            if (!piece->mesh.empty() && nameContainsCaseInsensitive(piece->name, keyword)) {
                return piece->id;
            }
        }
        for (const Piece* piece : nonRoot) {
            if (nameContainsCaseInsensitive(piece->name, keyword)) {
                return piece->id;
            }
        }
    }

    for (const Piece* piece : nonRoot) {
        if (!piece->mesh.empty()) return piece->id;
    }
    if (!nonRoot.empty()) return nonRoot.front()->id;

    if (model.findPiece(kRootPieceId) != nullptr) return kRootPieceId;
    for (const Piece& piece : model.pieces) {
        if (piece.parent == kInvalidPiece) return piece.id;
    }
    if (!model.pieces.empty()) return model.pieces.front().id;
    return kInvalidPiece;
}

} // namespace

const char* animationChannelName(AnimationChannel channel) {
    switch (channel) {
        case AnimationChannel::Position: return "position";
        case AnimationChannel::Rotation: return "rotation";
        case AnimationChannel::Scale: return "scale";
        case AnimationChannel::Visibility: return "visibility";
    }
    return "unknown";
}

const char* animationTemplateName(AnimationTemplate tmpl) {
    switch (tmpl) {
        case AnimationTemplate::TurretRotation: return "turret_rotate";
        case AnimationTemplate::WheelSpin: return "wheel_spin";
        case AnimationTemplate::PropellerSpin: return "propeller_spin";
        case AnimationTemplate::DoorOpen: return "door_open";
        case AnimationTemplate::DeployLegs: return "deploy_legs";
        case AnimationTemplate::RadarRotation: return "radar_rotate";
        case AnimationTemplate::Recoil: return "recoil";
        case AnimationTemplate::TrackMotion: return "track_motion";
    }
    return "animation";
}

const char* animationTemplateLabel(AnimationTemplate tmpl) {
    switch (tmpl) {
        case AnimationTemplate::TurretRotation: return "Turret rotation";
        case AnimationTemplate::WheelSpin: return "Wheel motion";
        case AnimationTemplate::PropellerSpin: return "Propeller rotation";
        case AnimationTemplate::DoorOpen: return "Door opening";
        case AnimationTemplate::DeployLegs: return "Deploy legs";
        case AnimationTemplate::RadarRotation: return "Radar rotation";
        case AnimationTemplate::Recoil: return "Recoil";
        case AnimationTemplate::TrackMotion: return "Track motion";
    }
    return "Animation";
}

std::vector<AnimationTemplate> allAnimationTemplates() {
    return {
        AnimationTemplate::TurretRotation,
        AnimationTemplate::WheelSpin,
        AnimationTemplate::PropellerSpin,
        AnimationTemplate::DoorOpen,
        AnimationTemplate::DeployLegs,
        AnimationTemplate::RadarRotation,
        AnimationTemplate::Recoil,
        AnimationTemplate::TrackMotion,
    };
}

AnimationPose evaluateAnimation(const Animation& animation, double timeSeconds) {
    AnimationPose pose;

    for (const AnimationTrack& track : animation.tracks) {
        if (track.piece == kInvalidPiece || track.keyframes.empty()) continue;
        if (!isValidChannel(track.channel)) continue;

        const std::vector<Keyframe> keys = sortedValidKeys(track.keyframes);
        if (keys.empty()) continue;

        double sampleTime = isFiniteNumber(timeSeconds) ? timeSeconds : keys.front().time;
        if (sampleTime < keys.front().time) sampleTime = keys.front().time;
        if (sampleTime > keys.back().time) sampleTime = keys.back().time;

        Vec3 value(0.0f);
        if (track.channel == AnimationChannel::Visibility) {
            const auto it = std::upper_bound(keys.begin(), keys.end(), sampleTime,
                                             [](double time, const Keyframe& key) { return time < key.time; });
            if (it == keys.begin()) {
                value = keys.front().value;
            } else {
                value = std::prev(it)->value;
            }
        } else {
            const auto it = std::upper_bound(keys.begin(), keys.end(), sampleTime,
                                             [](double time, const Keyframe& key) { return time < key.time; });
            if (it == keys.begin()) {
                value = keys.front().value;
            } else if (it == keys.end()) {
                value = keys.back().value;
            } else {
                const Keyframe& next = *it;
                const Keyframe& prev = *std::prev(it);
                const double span = next.time - prev.time;
                if (span <= 0.0) {
                    value = next.value;
                } else {
                    double alpha = (sampleTime - prev.time) / span;
                    alpha = std::clamp(alpha, 0.0, 1.0);
                    value = prev.value + (next.value - prev.value) * static_cast<float>(alpha);
                }
            }
        }

        if (!isFinite(value)) continue;

        PiecePose& piecePose = pose.pieces[track.piece];
        switch (track.channel) {
            case AnimationChannel::Position:
                piecePose.hasPosition = true;
                piecePose.positionDelta = value;
                break;
            case AnimationChannel::Rotation:
                piecePose.hasRotation = true;
                piecePose.rotationDeltaDegrees = value;
                break;
            case AnimationChannel::Scale:
                piecePose.hasScale = true;
                piecePose.scaleMultiplier = value;
                break;
            case AnimationChannel::Visibility:
                piecePose.hasVisibility = true;
                piecePose.visible = value.x > 0.5f;
                break;
        }
    }

    return pose;
}

Animation makeAnimationTemplate(AnimationTemplate tmpl, const Model& model, PieceId targetPiece, double duration) {
    Animation animation;
    animation.name = animationTemplateName(tmpl);
    animation.duration = (isFiniteNumber(duration) && duration > kMinTemplateDuration)
                             ? duration
                             : kMinTemplateDuration;
    switch (tmpl) {
        case AnimationTemplate::DoorOpen:
        case AnimationTemplate::DeployLegs:
        case AnimationTemplate::Recoil:
            animation.loop = false;
            break;
        default:
            animation.loop = true;
            break;
    }

    const PieceId target = resolveTemplateTarget(model, targetPiece, tmpl);
    if (target == kInvalidPiece) return animation;

    const double d = animation.duration;
    auto setTrack = [&](AnimationChannel channel, std::initializer_list<Keyframe> keys) {
        AnimationTrack& track = ensureTrack(animation, target, channel);
        track.keyframes.assign(keys);
    };

    switch (tmpl) {
        case AnimationTemplate::TurretRotation:
            setTrack(AnimationChannel::Rotation, {
                {0.0, Vec3(0.0f, 0.0f, 0.0f)},
                {d * 0.5, Vec3(0.0f, 180.0f, 0.0f)},
                {d, Vec3(0.0f, 360.0f, 0.0f)},
            });
            break;
        case AnimationTemplate::WheelSpin:
            setTrack(AnimationChannel::Rotation, {
                {0.0, Vec3(0.0f)},
                {d, Vec3(360.0f, 0.0f, 0.0f)},
            });
            break;
        case AnimationTemplate::PropellerSpin:
            setTrack(AnimationChannel::Rotation, {
                {0.0, Vec3(0.0f)},
                {d, Vec3(0.0f, 360.0f, 0.0f)},
            });
            break;
        case AnimationTemplate::DoorOpen:
            setTrack(AnimationChannel::Rotation, {
                {0.0, Vec3(0.0f)},
                {d, Vec3(0.0f, 0.0f, 90.0f)},
            });
            break;
        case AnimationTemplate::DeployLegs:
            setTrack(AnimationChannel::Rotation, {
                {0.0, Vec3(0.0f)},
                {d, Vec3(45.0f, 0.0f, 0.0f)},
            });
            setTrack(AnimationChannel::Position, {
                {0.0, Vec3(0.0f)},
                {d, Vec3(0.0f, -0.1f, 0.0f)},
            });
            break;
        case AnimationTemplate::RadarRotation:
            setTrack(AnimationChannel::Rotation, {
                {0.0, Vec3(0.0f)},
                {d, Vec3(0.0f, 360.0f, 0.0f)},
            });
            break;
        case AnimationTemplate::Recoil:
            setTrack(AnimationChannel::Position, {
                {0.0, Vec3(0.0f)},
                {d * 0.20, Vec3(0.0f, 0.0f, -0.4f)},
                {d * 0.35, Vec3(0.0f, 0.0f, -0.4f)},
                {d, Vec3(0.0f)},
            });
            break;
        case AnimationTemplate::TrackMotion:
            setTrack(AnimationChannel::Rotation, {
                {0.0, Vec3(0.0f)},
                {d, Vec3(360.0f, 0.0f, 0.0f)},
            });
            break;
    }

    return animation;
}

AnimationTrack* findTrack(Animation& animation, PieceId piece, AnimationChannel channel) {
    for (AnimationTrack& track : animation.tracks) {
        if (track.piece == piece && track.channel == channel) return &track;
    }
    return nullptr;
}

const AnimationTrack* findTrack(const Animation& animation, PieceId piece, AnimationChannel channel) {
    for (const AnimationTrack& track : animation.tracks) {
        if (track.piece == piece && track.channel == channel) return &track;
    }
    return nullptr;
}

AnimationTrack& ensureTrack(Animation& animation, PieceId piece, AnimationChannel channel) {
    if (AnimationTrack* existing = findTrack(animation, piece, channel)) return *existing;
    AnimationTrack track;
    track.piece = piece;
    track.channel = channel;
    animation.tracks.push_back(std::move(track));
    return animation.tracks.back();
}

double setKeyframe(Animation& animation, PieceId piece, AnimationChannel channel, double time, const Vec3& value) {
    AnimationTrack& track = ensureTrack(animation, piece, channel);
    const double actualTime = clampToDuration(time, effectiveDuration(animation));

    for (Keyframe& key : track.keyframes) {
        if (std::fabs(key.time - actualTime) <= kKeyTimeEpsilon) {
            key.time = actualTime;
            key.value = value;
            std::stable_sort(track.keyframes.begin(), track.keyframes.end(),
                             [](const Keyframe& a, const Keyframe& b) { return a.time < b.time; });
            return actualTime;
        }
    }

    track.keyframes.push_back(Keyframe{actualTime, value});
    std::stable_sort(track.keyframes.begin(), track.keyframes.end(),
                     [](const Keyframe& a, const Keyframe& b) { return a.time < b.time; });
    return actualTime;
}

bool removeKeyframe(Animation& animation, PieceId piece, AnimationChannel channel, double time, double epsilon) {
    const double actualTime = clampToDuration(time, effectiveDuration(animation));
    const double tol = std::fabs(epsilon);

    for (size_t ti = 0; ti < animation.tracks.size(); ++ti) {
        AnimationTrack& track = animation.tracks[ti];
        if (track.piece != piece || track.channel != channel) continue;

        for (size_t ki = 0; ki < track.keyframes.size(); ++ki) {
            if (std::fabs(track.keyframes[ki].time - actualTime) <= tol) {
                track.keyframes.erase(track.keyframes.begin() + static_cast<std::ptrdiff_t>(ki));
                if (track.keyframes.empty()) {
                    animation.tracks.erase(animation.tracks.begin() + static_cast<std::ptrdiff_t>(ti));
                }
                return true;
            }
        }
    }
    return false;
}

void removeTrack(Animation& animation, PieceId piece, AnimationChannel channel) {
    animation.tracks.erase(
        std::remove_if(animation.tracks.begin(), animation.tracks.end(),
                       [&](const AnimationTrack& track) {
                           return track.piece == piece && track.channel == channel;
                       }),
        animation.tracks.end());
}

void pruneEmptyTracks(Animation& animation) {
    animation.tracks.erase(
        std::remove_if(animation.tracks.begin(), animation.tracks.end(),
                       [](const AnimationTrack& track) { return track.keyframes.empty(); }),
        animation.tracks.end());
}

size_t sanitizeAnimation(Animation& animation, const Model& model) {
    const size_t initialTrackCount = animation.tracks.size();

    std::vector<AnimationTrack> eligible;
    eligible.reserve(animation.tracks.size());
    double maxKeyTime = 0.0;

    for (AnimationTrack& track : animation.tracks) {
        if (!isValidChannel(track.channel)) continue;
        if (track.piece == kInvalidPiece || model.findPiece(track.piece) == nullptr) continue;

        double trackMaxTime = 0.0;
        for (const Keyframe& key : track.keyframes) {
            if (!isFiniteNumber(key.time) || !isFinite(key.value)) continue;
            trackMaxTime = std::max(trackMaxTime, std::max(0.0, key.time));
        }
        maxKeyTime = std::max(maxKeyTime, trackMaxTime);
        eligible.push_back(std::move(track));
    }

    if (!isFiniteNumber(animation.duration) || animation.duration <= 0.0) {
        animation.duration = std::max(1.0, maxKeyTime);
        if (!isFiniteNumber(animation.duration) || animation.duration <= 0.0) animation.duration = 1.0;
    }

    std::vector<AnimationTrack> cleaned;
    cleaned.reserve(eligible.size());

    for (AnimationTrack& track : eligible) {
        std::vector<Keyframe> keys;
        keys.reserve(track.keyframes.size());
        for (const Keyframe& key : track.keyframes) {
            if (!isFiniteNumber(key.time) || !isFinite(key.value)) continue;
            keys.push_back(key);
        }
        // Sort by the original key time first so clamping to [0, duration]
        // preserves chronological order; near-identical clamped times then
        // keep the later key.
        std::stable_sort(keys.begin(), keys.end(), [](const Keyframe& a, const Keyframe& b) {
            return a.time < b.time;
        });
        for (Keyframe& key : keys) {
            key.time = std::clamp(key.time, 0.0, animation.duration);
        }
        sortAndDedupeKeys(keys);
        if (keys.empty()) continue;

        auto existing = std::find_if(cleaned.begin(), cleaned.end(), [&](const AnimationTrack& other) {
            return other.piece == track.piece && other.channel == track.channel;
        });
        if (existing != cleaned.end()) {
            existing->keyframes.insert(existing->keyframes.end(), keys.begin(), keys.end());
            sortAndDedupeKeys(existing->keyframes);
        } else {
            AnimationTrack merged;
            merged.piece = track.piece;
            merged.channel = track.channel;
            merged.keyframes = std::move(keys);
            cleaned.push_back(std::move(merged));
        }
    }

    animation.tracks = std::move(cleaned);
    return initialTrackCount - animation.tracks.size();
}

} // namespace rme
