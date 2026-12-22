#include <gtest/gtest.h>

#include "TestUtils.h"

#include "animation/Animation.h"
#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"
#include "core/Validation.h"
#include "exporters/LuaAnimation.h"
#include "formats/s3o/S3OFormat.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace rme {
namespace {

using namespace rme::test;

const PiecePose* findPose(const AnimationPose& pose, PieceId id) {
    const auto it = pose.pieces.find(id);
    return it == pose.pieces.end() ? nullptr : &it->second;
}

std::string stripLineComments(const std::string& code) {
    std::string out;
    out.reserve(code.size());
    size_t lineStart = 0;
    while (lineStart <= code.size()) {
        size_t lineEnd = code.find('\n', lineStart);
        if (lineEnd == std::string::npos) lineEnd = code.size();
        const size_t comment = code.find("--", lineStart);
        const size_t contentEnd =
            (comment != std::string::npos && comment < lineEnd) ? comment : lineEnd;
        out.append(code, lineStart, contentEnd - lineStart);
        if (lineEnd < code.size()) out.push_back('\n');
        if (lineEnd == code.size()) break;
        lineStart = lineEnd + 1;
    }
    return out;
}

std::string trimCopy(std::string s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string removeWhitespace(const std::string& text) {
    std::string out;
    for (char c : text) {
        if (!std::isspace(static_cast<unsigned char>(c))) out.push_back(c);
    }
    return out;
}

/// Finds all calls of the form `name(arg1, arg2, ...)` in code (comments removed).
std::vector<std::vector<std::string>> findFunctionCalls(const std::string& rawCode,
                                                        const std::string& name) {
    const std::string code = stripLineComments(rawCode);
    std::vector<std::vector<std::string>> calls;
    const std::string needle = name + "(";
    size_t pos = 0;
    while ((pos = code.find(needle, pos)) != std::string::npos) {
        // Match only whole identifiers (so "Turn(" does not match "WaitForTurn(").
        if (pos > 0) {
            const unsigned char prev = static_cast<unsigned char>(code[pos - 1]);
            if (std::isalnum(prev) || prev == '_') {
                pos += needle.size();
                continue;
            }
        }
        const size_t open = pos + needle.size() - 1;
        int depth = 0;
        size_t close = std::string::npos;
        for (size_t i = open; i < code.size(); ++i) {
            if (code[i] == '(') ++depth;
            else if (code[i] == ')') {
                --depth;
                if (depth == 0) {
                    close = i;
                    break;
                }
            }
        }
        if (close == std::string::npos) break;
        const std::string argsText = code.substr(open + 1, close - open - 1);
        std::vector<std::string> args;
        size_t start = 0;
        while (start <= argsText.size()) {
            const size_t comma = argsText.find(',', start);
            const std::string arg = comma == std::string::npos
                                        ? argsText.substr(start)
                                        : argsText.substr(start, comma - start);
            args.push_back(trimCopy(arg));
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        calls.push_back(std::move(args));
        pos = close + 1;
    }
    return calls;
}

bool scriptContainsPattern(const std::string& code, const std::string& pattern) {
    return removeWhitespace(stripLineComments(code)).find(pattern) != std::string::npos;
}

bool bytesContainPattern(const std::vector<uint8_t>& bytes, const std::string& pattern) {
    if (pattern.empty() || bytes.size() < pattern.size()) return false;
    const auto it = std::search(bytes.begin(), bytes.end(), pattern.begin(), pattern.end());
    return it != bytes.end();
}

// ---------------------------------------------------------------------------
// Evaluation
// ---------------------------------------------------------------------------

TEST(AnimationTest, EvaluatesChannelsWithInterpolationStepAndClamping) {
    Animation anim;
    anim.name = "test";
    anim.duration = 2.0;
    const PieceId p1 = 2;
    const PieceId p2 = 3;

    AnimationTrack position;
    position.piece = p1;
    position.channel = AnimationChannel::Position;
    position.keyframes = {{0.0, Vec3(0, 0, 0)}, {1.0, Vec3(10, 20, 30)}, {2.0, Vec3(10, 20, 30)}};
    anim.tracks.push_back(position);

    AnimationTrack rotation;
    rotation.piece = p1;
    rotation.channel = AnimationChannel::Rotation;
    rotation.keyframes = {{0.0, Vec3(0, 0, 0)}, {2.0, Vec3(180, 90, -45)}};
    anim.tracks.push_back(rotation);

    AnimationTrack scale;
    scale.piece = p1;
    scale.channel = AnimationChannel::Scale;
    scale.keyframes = {{0.0, Vec3(1, 1, 1)}, {2.0, Vec3(3, 5, 1)}};
    anim.tracks.push_back(scale);

    AnimationTrack visibility;
    visibility.piece = p1;
    visibility.channel = AnimationChannel::Visibility;
    visibility.keyframes = {{0.0, Vec3(1, 0, 0)}, {1.0, Vec3(0, 0, 0)}, {2.0, Vec3(1, 0, 0)}};
    anim.tracks.push_back(visibility);

    AnimationTrack other;
    other.piece = p2;
    other.channel = AnimationChannel::Position;
    other.keyframes = {{0.5, Vec3(-1, -2, -3)}};
    anim.tracks.push_back(other);

    // Middle of the first segment.
    {
        const AnimationPose pose = evaluateAnimation(anim, 0.5);
        const PiecePose* pp = findPose(pose, p1);
        ASSERT_NE(pp, nullptr);
        EXPECT_TRUE(pp->hasPosition);
        EXPECT_TRUE(pp->hasRotation);
        EXPECT_TRUE(pp->hasScale);
        EXPECT_TRUE(pp->hasVisibility);
        EXPECT_VEC3_NEAR(pp->positionDelta, Vec3(5, 10, 15), 1e-4f);
        EXPECT_VEC3_NEAR(pp->rotationDeltaDegrees, Vec3(45, 22.5f, -11.25f), 1e-3f);
        EXPECT_VEC3_NEAR(pp->scaleMultiplier, Vec3(1.5f, 2.0f, 1.0f), 1e-4f);
        EXPECT_TRUE(pp->visible); // visibility is step: holds key at t=0
    }
    // At t=1 position reaches its key, visibility switches off at the boundary.
    {
        const AnimationPose pose = evaluateAnimation(anim, 1.0);
        const PiecePose* pp = findPose(pose, p1);
        ASSERT_NE(pp, nullptr);
        EXPECT_VEC3_NEAR(pp->positionDelta, Vec3(10, 20, 30), 1e-4f);
        EXPECT_FALSE(pp->visible);
        EXPECT_VEC3_NEAR(pp->rotationDeltaDegrees, Vec3(90, 45, -22.5f), 1e-2f);
    }
    // Between visibility keys -> still hidden.
    {
        const AnimationPose pose = evaluateAnimation(anim, 1.5);
        const PiecePose* pp = findPose(pose, p1);
        ASSERT_NE(pp, nullptr);
        EXPECT_FALSE(pp->visible);
        EXPECT_VEC3_NEAR(pp->scaleMultiplier, Vec3(2.5f, 4.0f, 1.0f), 1e-4f);
        EXPECT_VEC3_NEAR(pp->positionDelta, Vec3(10, 20, 30), 1e-4f);
    }
    // Clamp before start / after end.
    {
        const AnimationPose pose = evaluateAnimation(anim, -5.0);
        const PiecePose* pp = findPose(pose, p1);
        ASSERT_NE(pp, nullptr);
        EXPECT_VEC3_NEAR(pp->positionDelta, Vec3(0), 1e-5f);
        EXPECT_VEC3_NEAR(pp->rotationDeltaDegrees, Vec3(0), 1e-5f);
        EXPECT_VEC3_NEAR(pp->scaleMultiplier, Vec3(1), 1e-5f);
        EXPECT_TRUE(pp->visible);
    }
    {
        const AnimationPose pose = evaluateAnimation(anim, 100.0);
        const PiecePose* pp = findPose(pose, p1);
        ASSERT_NE(pp, nullptr);
        EXPECT_VEC3_NEAR(pp->positionDelta, Vec3(10, 20, 30), 1e-4f);
        EXPECT_VEC3_NEAR(pp->rotationDeltaDegrees, Vec3(180, 90, -45), 1e-3f);
        EXPECT_VEC3_NEAR(pp->scaleMultiplier, Vec3(3, 5, 1), 1e-4f);
        EXPECT_TRUE(pp->visible);
    }

    // Second piece: single key clamps everywhere; absent keys yield default flags.
    {
        const AnimationPose pose = evaluateAnimation(anim, 0.0);
        const PiecePose* otherPose = findPose(pose, p2);
        ASSERT_NE(otherPose, nullptr);
        EXPECT_TRUE(otherPose->hasPosition);
        EXPECT_FALSE(otherPose->hasRotation);
        EXPECT_FALSE(otherPose->hasScale);
        EXPECT_FALSE(otherPose->hasVisibility);
        EXPECT_VEC3_NEAR(otherPose->positionDelta, Vec3(-1, -2, -3), 1e-5f);
        EXPECT_EQ(findPose(pose, 999), nullptr);
    }

    // Empty animation yields empty pose; empty tracks are ignored.
    {
        Animation empty;
        empty.tracks.push_back(AnimationTrack{});
        const AnimationPose pose = evaluateAnimation(empty, 1.0);
        EXPECT_TRUE(pose.pieces.empty());
    }

    // Unsorted keyframes are still evaluated in time order.
    {
        Animation unsorted;
        unsorted.duration = 2.0;
        AnimationTrack track;
        track.piece = 7;
        track.channel = AnimationChannel::Position;
        track.keyframes = {{1.0, Vec3(10, 0, 0)}, {0.0, Vec3(0, 0, 0)}, {2.0, Vec3(20, 0, 0)}};
        unsorted.tracks.push_back(track);
        const AnimationPose pose = evaluateAnimation(unsorted, 0.5);
        const PiecePose* pp = findPose(pose, 7);
        ASSERT_NE(pp, nullptr);
        EXPECT_NEAR(pp->positionDelta.x, 5.0f, 1e-4f);
    }
}

// ---------------------------------------------------------------------------
// Keyframe helpers and sanitization
// ---------------------------------------------------------------------------

TEST(AnimationTest, SetRemoveKeyframesTrackHelpersAndPrune) {
    Animation anim;
    anim.name = "keys";
    anim.duration = 2.0;
    const PieceId piece = 2;

    // New keyframe creates track and clamps time.
    double t = setKeyframe(anim, piece, AnimationChannel::Rotation, 0.5, Vec3(1, 2, 3));
    EXPECT_NEAR(t, 0.5, 1e-9);
    AnimationTrack* track = findTrack(anim, piece, AnimationChannel::Rotation);
    ASSERT_NE(track, nullptr);
    ASSERT_EQ(track->keyframes.size(), 1u);
    EXPECT_NEAR(track->keyframes[0].time, 0.5, 1e-9);
    EXPECT_VEC3_NEAR(track->keyframes[0].value, Vec3(1, 2, 3), 1e-6f);

    // Replacing within epsilon updates instead of appending.
    t = setKeyframe(anim, piece, AnimationChannel::Rotation, 0.50005, Vec3(9, 9, 9));
    EXPECT_NEAR(t, 0.50005, 1e-5);
    EXPECT_EQ(track->keyframes.size(), 1u);
    EXPECT_VEC3_NEAR(track->keyframes[0].value, Vec3(9, 9, 9), 1e-6f);
    setKeyframe(anim, piece, AnimationChannel::Rotation, 0.5, Vec3(4, 5, 6));
    EXPECT_EQ(track->keyframes.size(), 1u);
    EXPECT_VEC3_NEAR(track->keyframes[0].value, Vec3(4, 5, 6), 1e-6f);

    // Clamp to [0, duration], keep keys sorted.
    t = setKeyframe(anim, piece, AnimationChannel::Rotation, -10.0, Vec3(-1, 0, 0));
    EXPECT_NEAR(t, 0.0, 1e-9);
    t = setKeyframe(anim, piece, AnimationChannel::Rotation, 10.0, Vec3(2, 0, 0));
    EXPECT_NEAR(t, 2.0, 1e-9);
    track = findTrack(anim, piece, AnimationChannel::Rotation);
    ASSERT_NE(track, nullptr);
    ASSERT_EQ(track->keyframes.size(), 3u);
    EXPECT_LE(track->keyframes[0].time, track->keyframes[1].time);
    EXPECT_LE(track->keyframes[1].time, track->keyframes[2].time);
    EXPECT_NEAR(track->keyframes.front().time, 0.0, 1e-9);
    EXPECT_NEAR(track->keyframes.back().time, 2.0, 1e-9);

    // New channel creates separate track; ensureTrack returns the existing one.
    setKeyframe(anim, piece, AnimationChannel::Position, 1.4, Vec3(0, 1, 0));
    setKeyframe(anim, piece, AnimationChannel::Position, 0.2, Vec3(0, 2, 0));
    AnimationTrack& ensured = ensureTrack(anim, piece, AnimationChannel::Position);
    EXPECT_EQ(&ensured, findTrack(anim, piece, AnimationChannel::Position));
    const AnimationTrack* posTrack = findTrack(anim, piece, AnimationChannel::Position);
    ASSERT_NE(posTrack, nullptr);
    ASSERT_EQ(posTrack->keyframes.size(), 2u);
    EXPECT_NEAR(posTrack->keyframes[0].time, 0.2, 1e-9);
    EXPECT_NEAR(posTrack->keyframes[1].time, 1.4, 1e-9);
    // Const lookup.
    const Animation& constAnim = anim;
    EXPECT_NE(findTrack(constAnim, piece, AnimationChannel::Position), nullptr);
    EXPECT_EQ(findTrack(constAnim, piece, AnimationChannel::Scale), nullptr);

    // removeKeyframe: wrong args fail, epsilon behavior, clamping, track cleanup.
    EXPECT_FALSE(removeKeyframe(anim, 999, AnimationChannel::Position, 0.2));
    EXPECT_FALSE(removeKeyframe(anim, piece, AnimationChannel::Scale, 0.2));
    EXPECT_FALSE(removeKeyframe(anim, piece, AnimationChannel::Position, 0.25, 0.01));
    EXPECT_TRUE(removeKeyframe(anim, piece, AnimationChannel::Position, 0.25, 0.06));
    posTrack = findTrack(anim, piece, AnimationChannel::Position);
    ASSERT_NE(posTrack, nullptr);
    ASSERT_EQ(posTrack->keyframes.size(), 1u);
    EXPECT_NEAR(posTrack->keyframes[0].time, 1.4, 1e-9);
    // Clamped removal time: 99 clamps to duration (2.0), no key there yet.
    EXPECT_FALSE(removeKeyframe(anim, piece, AnimationChannel::Position, 99.0));
    EXPECT_NE(findTrack(anim, piece, AnimationChannel::Position), nullptr);
    setKeyframe(anim, piece, AnimationChannel::Position, 2.0, Vec3(0, 3, 0));
    EXPECT_TRUE(removeKeyframe(anim, piece, AnimationChannel::Position, 1.4));
    posTrack = findTrack(anim, piece, AnimationChannel::Position);
    ASSERT_NE(posTrack, nullptr);
    ASSERT_EQ(posTrack->keyframes.size(), 1u);
    EXPECT_TRUE(removeKeyframe(anim, piece, AnimationChannel::Position, 99.0)); // clamps to 2.0
    EXPECT_EQ(findTrack(anim, piece, AnimationChannel::Position), nullptr);

    // removeTrack removes only the matching channel.
    ensureTrack(anim, piece, AnimationChannel::Scale).keyframes.push_back({0.0, Vec3(1)});
    removeTrack(anim, piece, AnimationChannel::Scale);
    EXPECT_EQ(findTrack(anim, piece, AnimationChannel::Scale), nullptr);
    EXPECT_NE(findTrack(anim, piece, AnimationChannel::Rotation), nullptr);

    // pruneEmptyTracks.
    AnimationTrack emptyTrack;
    emptyTrack.piece = piece;
    emptyTrack.channel = AnimationChannel::Visibility;
    anim.tracks.push_back(emptyTrack);
    const size_t beforePrune = anim.tracks.size();
    pruneEmptyTracks(anim);
    EXPECT_EQ(anim.tracks.size(), beforePrune - 1);
    EXPECT_EQ(findTrack(anim, piece, AnimationChannel::Visibility), nullptr);
    EXPECT_NE(findTrack(anim, piece, AnimationChannel::Rotation), nullptr);
}

TEST(AnimationTest, SanitizeAnimationFixesKeysMergesAndDropsTracks) {
    Model model = Model::makeDefault("unit");
    PieceId a = addTestPiece(model, kRootPieceId, "a", makeTriangleMesh());
    PieceId b = addTestPiece(model, kRootPieceId, "b", makeTriangleMesh());

    Animation anim;
    anim.name = "messy";
    anim.duration = 2.0;

    // Valid piece, unsorted/clamped/NaN keys, duplicate track for same channel.
    AnimationTrack t1;
    t1.piece = a;
    t1.channel = AnimationChannel::Rotation;
    t1.keyframes = {{1.5, Vec3(150, 0, 0)},
                    {0.5, Vec3(50, 0, 0)},
                    {-1.0, Vec3(-1, 0, 0)},
                    {5.0, Vec3(500, 0, 0)},
                    {0.75, Vec3(std::numeric_limits<float>::quiet_NaN(), 0, 0)}};
    anim.tracks.push_back(t1);

    AnimationTrack missingPiece;
    missingPiece.piece = 9999;
    missingPiece.channel = AnimationChannel::Position;
    missingPiece.keyframes = {{0.0, Vec3(1)}};
    anim.tracks.push_back(missingPiece);

    AnimationTrack emptyKeyTrack;
    emptyKeyTrack.piece = b;
    emptyKeyTrack.channel = AnimationChannel::Scale;
    anim.tracks.push_back(emptyKeyTrack);

    AnimationTrack onlyNan;
    onlyNan.piece = b;
    onlyNan.channel = AnimationChannel::Position;
    onlyNan.keyframes = {{std::numeric_limits<double>::quiet_NaN(), Vec3(1)},
                         {0.5, Vec3(std::numeric_limits<float>::infinity(), 0, 0)}};
    anim.tracks.push_back(onlyNan);

    AnimationTrack duplicate;
    duplicate.piece = a;
    duplicate.channel = AnimationChannel::Rotation;
    duplicate.keyframes = {{1.50002, Vec3(151, 0, 0)}, {0.0, Vec3(0, 0, 0)}};
    anim.tracks.push_back(duplicate);

    AnimationTrack invalidChannel;
    invalidChannel.piece = a;
    invalidChannel.channel = static_cast<AnimationChannel>(99);
    invalidChannel.keyframes = {{0.0, Vec3(1)}};
    anim.tracks.push_back(invalidChannel);

    anim.tracks.push_back(AnimationTrack{}); // empty keyframes, invalid piece

    const size_t initialTracks = anim.tracks.size();
    const size_t dropped = sanitizeAnimation(anim, model);
    ASSERT_EQ(anim.tracks.size(), 1u);
    EXPECT_EQ(dropped, initialTracks - 1);
    const AnimationTrack& cleaned = anim.tracks[0];
    EXPECT_EQ(cleaned.piece, a);
    EXPECT_EQ(cleaned.channel, AnimationChannel::Rotation);
    for (size_t i = 1; i < cleaned.keyframes.size(); ++i) {
        EXPECT_LE(cleaned.keyframes[i - 1].time, cleaned.keyframes[i].time);
    }
    for (const Keyframe& k : cleaned.keyframes) {
        EXPECT_GE(k.time, 0.0);
        EXPECT_LE(k.time, anim.duration);
        EXPECT_TRUE(isFinite(k.value));
    }
    // Clamped keys: -1 -> 0 (value -1), duplicate 0 key later? duplicate had
    // 0.0 -> both at 0.0; dedup keeps later key. 150 and 150.002 near 1.5
    // dedup within epsilon keeps later (151). 500 clamps to 2.0.
    bool foundZero = false;
    bool foundHalf = false;
    bool foundEnd = false;
    for (const Keyframe& k : cleaned.keyframes) {
        if (std::fabs(k.time - 0.0) < 1e-6) {
            foundZero = true;
            EXPECT_TRUE(k.value.x == 0.0f || k.value.x == -1.0f);
        }
        if (std::fabs(k.time - 0.5) < 1e-6) {
            foundHalf = true;
            EXPECT_NEAR(k.value.x, 50.0f, 1e-4f);
        }
        if (std::fabs(k.time - anim.duration) < 1e-6) {
            foundEnd = true;
            EXPECT_NEAR(k.value.x, 500.0f, 1e-4f);
        }
    }
    EXPECT_TRUE(foundZero);
    EXPECT_TRUE(foundHalf);
    EXPECT_TRUE(foundEnd);
    // NaN-valued keyframe at 0.75 was dropped.
    for (const Keyframe& k : cleaned.keyframes) {
        EXPECT_GT(std::fabs(k.time - 0.75), 1e-6);
    }
    (void)b;
}

TEST(AnimationTest, SanitizeRepairsDurationAndDropsEverythingInvalid) {
    Model model = Model::makeDefault("unit");
    PieceId a = addTestPiece(model, kRootPieceId, "a", makeTriangleMesh());

    Animation anim;
    anim.name = "bad";
    anim.duration = -5.0;
    AnimationTrack track;
    track.piece = a;
    track.channel = AnimationChannel::Position;
    track.keyframes = {{4.0, Vec3(1, 2, 3)}};
    anim.tracks.push_back(track);
    sanitizeAnimation(anim, model);
    EXPECT_GT(anim.duration, 0.0);
    EXPECT_TRUE(std::isfinite(anim.duration));
    EXPECT_GE(anim.duration, 4.0);
    ASSERT_EQ(anim.tracks.size(), 1u);
    EXPECT_LE(anim.tracks[0].keyframes[0].time, anim.duration);

    Animation emptyAnim;
    emptyAnim.name = "empty";
    emptyAnim.duration = 1.0;
    AnimationTrack dangling;
    dangling.piece = 12345;
    dangling.channel = AnimationChannel::Rotation;
    dangling.keyframes = {{0.0, Vec3(0)}};
    emptyAnim.tracks.push_back(dangling);
    const size_t dropped = sanitizeAnimation(emptyAnim, model);
    EXPECT_EQ(dropped, 1u);
    EXPECT_TRUE(emptyAnim.tracks.empty());
}

// ---------------------------------------------------------------------------
// Templates
// ---------------------------------------------------------------------------

TEST(AnimationTest, AllTemplatesProduceValidNonEmptyAnimations) {
    Model model = Model::makeDefault("tpl_unit");
    model.root().name = "root";
    PieceId body = addTestPiece(model, kRootPieceId, "body", makeTriangleMesh());
    PieceId wheel = addTestPiece(model, kRootPieceId, "wheel_left", makeTriangleMesh());
    PieceId radar = addTestPiece(model, kRootPieceId, "radar", makeTriangleMesh());
    PieceId target = addTestPiece(model, body, "target", makeTriangleMesh());
    (void)wheel;

    const std::vector<AnimationTemplate> templates = allAnimationTemplates();
    ASSERT_GE(templates.size(), 8u);
    std::vector<std::string> names;
    for (AnimationTemplate tmpl : templates) {
        SCOPED_TRACE(static_cast<int>(tmpl));
        const char* name = animationTemplateName(tmpl);
        ASSERT_NE(name, nullptr);
        EXPECT_STRNE(name, "");
        EXPECT_FALSE(std::string(name).empty());
        names.emplace_back(name);
        EXPECT_STRNE(animationTemplateLabel(tmpl), "");
        EXPECT_NE(animationTemplateLabel(tmpl), nullptr);

        // Default/fallback target selection.
        Animation anim = makeAnimationTemplate(tmpl, model, kInvalidPiece, 2.0);
        EXPECT_EQ(anim.name, name);
        EXPECT_NEAR(anim.duration, 2.0, 1e-6);
        EXPECT_FALSE(anim.tracks.empty()) << "template has no tracks";
        bool anyValueChanges = false;
        for (const AnimationTrack& track : anim.tracks) {
            ASSERT_NE(model.findPiece(track.piece), nullptr)
                << "track targets invalid piece " << track.piece;
            EXPECT_GT(track.keyframes.size(), 0u);
            double firstTime = -1.0;
            for (const Keyframe& key : track.keyframes) {
                EXPECT_GE(key.time, 0.0);
                EXPECT_LE(key.time, anim.duration + 1e-9);
                EXPECT_GE(key.time, firstTime);
                firstTime = key.time;
                EXPECT_TRUE(isFinite(key.value));
            }
            if (track.keyframes.size() >= 2) {
                for (size_t k = 1; k < track.keyframes.size(); ++k) {
                    const Vec3 d = track.keyframes[k].value - track.keyframes.front().value;
                    if (glm::length(d) > 1e-5f) anyValueChanges = true;
                }
            }
        }
        EXPECT_TRUE(anyValueChanges) << "template animation has no motion";

        // Evaluates cleanly at start/mid/end.
        for (double t : {0.0, anim.duration * 0.5, anim.duration}) {
            const AnimationPose pose = evaluateAnimation(anim, t);
            for (const auto& [pieceId, pp] : pose.pieces) {
                EXPECT_NE(model.findPiece(pieceId), nullptr);
                if (pp.hasPosition) {
                    EXPECT_TRUE(isFinite(pp.positionDelta));
                }
                if (pp.hasRotation) {
                    EXPECT_TRUE(isFinite(pp.rotationDeltaDegrees));
                }
                if (pp.hasScale) {
                    EXPECT_TRUE(isFinite(pp.scaleMultiplier));
                }
            }
        }

        // Explicit target piece is used for all tracks.
        Animation explicitAnim = makeAnimationTemplate(tmpl, model, target, 1.5);
        EXPECT_NEAR(explicitAnim.duration, 1.5, 1e-6);
        ASSERT_FALSE(explicitAnim.tracks.empty());
        for (const AnimationTrack& track : explicitAnim.tracks) {
            EXPECT_EQ(track.piece, target);
        }

        // Keyword-based targets for wheel/radar templates pick matching names.
        if (tmpl == AnimationTemplate::WheelSpin) {
            Animation wheelAnim = makeAnimationTemplate(tmpl, model, kInvalidPiece, 2.0);
            ASSERT_FALSE(wheelAnim.tracks.empty());
            EXPECT_EQ(wheelAnim.tracks[0].piece, wheel);
        }
        if (tmpl == AnimationTemplate::RadarRotation) {
            Animation radarAnim = makeAnimationTemplate(tmpl, model, kInvalidPiece, 2.0);
            ASSERT_FALSE(radarAnim.tracks.empty());
            EXPECT_EQ(radarAnim.tracks[0].piece, radar);
        }
        // Invalid target falls back to a valid piece rather than producing invalid refs.
        Animation fallback = makeAnimationTemplate(tmpl, model, 99999, 2.0);
        ASSERT_FALSE(fallback.tracks.empty());
        EXPECT_NE(model.findPiece(fallback.tracks[0].piece), nullptr);
    }
    // Template names are distinct.
    std::sort(names.begin(), names.end());
    EXPECT_EQ(std::unique(names.begin(), names.end()), names.end());

    // Default/custom durations stay positive.
    Animation tiny = makeAnimationTemplate(AnimationTemplate::TurretRotation, model, body, 0.01);
    EXPECT_GT(tiny.duration, 0.0);
    EXPECT_TRUE(std::isfinite(tiny.duration));
}

// ---------------------------------------------------------------------------
// Generated Lua unit script
// ---------------------------------------------------------------------------

struct ScriptFixture {
    Model model;
    PieceId body = 0;
    PieceId barrel = 0;
    PieceId turret = 0;
    PieceId sensor = 0;
};

ScriptFixture makeScriptFixture() {
    ScriptFixture f;
    f.model = Model::makeDefault("script_unit");
    f.model.root().name = "root";
    f.body = addTestPiece(f.model, kRootPieceId, "body", makeTriangleMesh());
    f.barrel = addTestPiece(f.model, f.body, "barrel", makeTriangleMesh());
    f.turret = addTestPiece(f.model, kRootPieceId, "turret", makeTriangleMesh());
    f.sensor = addTestPiece(f.model, f.turret, "sensor", makeTriangleMesh());
    // Preorder: root(1), body(2), barrel(3), turret(4), sensor(5).
    return f;
}

TEST(AnimationTest, GeneratesValidUnitScriptWithExpectedApiCallsAndPieceIndices) {
    ScriptFixture f = makeScriptFixture();
    Model& model = f.model;
    ASSERT_EQ(pieceLuaIndex(model, kRootPieceId), 1u);
    ASSERT_EQ(pieceLuaIndex(model, f.body), 2u);
    ASSERT_EQ(pieceLuaIndex(model, f.barrel), 3u);
    ASSERT_EQ(pieceLuaIndex(model, f.turret), 4u);
    ASSERT_EQ(pieceLuaIndex(model, f.sensor), 5u);

    // Looping animation exercising position/rotation/scale/visibility tracks.
    Animation spin;
    spin.name = "turret spin";
    spin.duration = 2.0;
    spin.loop = true;
    setKeyframe(spin, f.turret, AnimationChannel::Rotation, 0.0, Vec3(0, 0, 0));
    setKeyframe(spin, f.turret, AnimationChannel::Rotation, 2.0, Vec3(0, 360, 0));
    setKeyframe(spin, f.body, AnimationChannel::Position, 0.0, Vec3(0, 0, 0));
    setKeyframe(spin, f.body, AnimationChannel::Position, 1.0, Vec3(0, 0.5f, 0));
    setKeyframe(spin, f.body, AnimationChannel::Position, 2.0, Vec3(0, 0, 0));
    setKeyframe(spin, f.barrel, AnimationChannel::Scale, 0.0, Vec3(1));
    setKeyframe(spin, f.barrel, AnimationChannel::Scale, 2.0, Vec3(2));
    setKeyframe(spin, f.sensor, AnimationChannel::Visibility, 0.0, Vec3(1, 0, 0));
    setKeyframe(spin, f.sensor, AnimationChannel::Visibility, 1.0, Vec3(0, 0, 0));
    setKeyframe(spin, f.sensor, AnimationChannel::Visibility, 2.0, Vec3(1, 0, 0));
    model.animations.push_back(spin);

    // Non-looping animation with rotation track on barrel.
    Animation door;
    door.name = "door_open";
    door.duration = 1.0;
    door.loop = false;
    setKeyframe(door, f.barrel, AnimationChannel::Rotation, 0.0, Vec3(0, 0, 0));
    setKeyframe(door, f.barrel, AnimationChannel::Rotation, 1.0, Vec3(0, 0, 90));
    model.animations.push_back(door);

    std::vector<Diagnostic> diags;
    const std::string script =
        generateAnimationUnitScriptLua(model, "script_unit", &diags);
    ASSERT_FALSE(script.empty());

    // Lua syntax must be valid.
    const LuaCheckResult syntax = checkLuaSyntax(script);
    if (!syntax.available) {
        GTEST_SKIP() << "luac not available";
    }
    EXPECT_TRUE(syntax.ok) << syntax.output << "\n--- script ---\n" << script;

    const std::string code = stripLineComments(script);
    auto hasCallFor = [&](const std::string& fn, const std::string& firstArg,
                          size_t minArgs = 1) {
        for (const auto& args : findFunctionCalls(script, fn)) {
            if (!args.empty() && args[0] == firstArg && args.size() >= minArgs) return true;
        }
        return false;
    };

    // Framework functions / callins.
    EXPECT_TRUE(scriptContainsPattern(script, "functionRun_turret_spin("));
    EXPECT_TRUE(scriptContainsPattern(script, "functionPlay_turret_spin("));
    EXPECT_TRUE(scriptContainsPattern(script, "functionStop_turret_spin("));
    EXPECT_TRUE(scriptContainsPattern(script, "functionscript.Create()"));
    EXPECT_TRUE(scriptContainsPattern(script, "functionscript.Activate()"));
    EXPECT_TRUE(scriptContainsPattern(script, "functionscript.Deactivate()"));
    EXPECT_TRUE(scriptContainsPattern(script, "SetSignalMask("));
    EXPECT_TRUE(scriptContainsPattern(script, "Signal("));
    EXPECT_TRUE(scriptContainsPattern(script, "StartThread("));
    EXPECT_TRUE(scriptContainsPattern(script, "Play_turret_spin()"));
    EXPECT_NE(code.find("while true do"), std::string::npos);

    // Expected API calls keyed by preorder piece indices.
    EXPECT_TRUE(hasCallFor("Turn", "4", 3)) << "turret should be piece 4";
    EXPECT_FALSE(hasCallFor("Turn", "2")) << "body only has a position track";
    EXPECT_TRUE(hasCallFor("Turn", "3", 3)) << "door_open rotates barrel (piece 3)";
    EXPECT_TRUE(hasCallFor("Move", "2", 3)) << "body should be piece 2";
    EXPECT_TRUE(hasCallFor("Scale", "3", 2)) << "barrel should be piece 3";
    EXPECT_TRUE(hasCallFor("WaitForTurn", "4", 2));
    EXPECT_TRUE(hasCallFor("WaitForMove", "2", 2));
    EXPECT_TRUE(hasCallFor("WaitForScale", "3", 1));
    EXPECT_TRUE(hasCallFor("Show", "5"));
    EXPECT_TRUE(hasCallFor("Hide", "5"));
    EXPECT_TRUE(scriptContainsPattern(script, "Run_turret_spin"));
    // Rotation uses radians in Turn calls: 360 degrees -> 2*pi (~6.283).
    bool sawTurnRadians = false;
    for (const auto& args : findFunctionCalls(script, "Turn")) {
        if (args.size() >= 3 && args[0] == "4" && args[2] != "0") {
            const float dest = std::stof(args[2]);
            if (std::fabs(dest) > 6.0f) sawTurnRadians = true;
        }
    }
    EXPECT_TRUE(sawTurnRadians);

    // Non-looping animation is exposed via Play_/Stop_ and warned about.
    EXPECT_TRUE(scriptContainsPattern(script, "functionRun_door_open("));
    EXPECT_TRUE(scriptContainsPattern(script, "functionPlay_door_open("));
    EXPECT_TRUE(scriptContainsPattern(script, "functionStop_door_open("));
    bool nonLoopWarning = false;
    for (const Diagnostic& d : diags) {
        if (d.severity == Severity::Warning && d.message.find("door_open") != std::string::npos &&
            (d.message.find("non-looping") != std::string::npos ||
             d.message.find("loop") != std::string::npos ||
             d.message.find("trigger") != std::string::npos)) {
            nonLoopWarning = true;
        }
    }
    EXPECT_TRUE(nonLoopWarning) << joinDiagnostics(diags);
    // Create() starts looping animations but not non-looping ones.
    const std::string normalized = removeWhitespace(code);
    const size_t createPos = normalized.find("functionscript.Create()");
    ASSERT_NE(createPos, std::string::npos);
    const std::string createBody = normalized.substr(createPos, normalized.find("end", createPos) - createPos);
    EXPECT_NE(createBody.find("Play_turret_spin()"), std::string::npos);
    EXPECT_EQ(createBody.find("Play_door_open()"), std::string::npos);

    // Piece collision calls are absent unless explicitly enabled.
    EXPECT_EQ(script.find("SetUnitPieceCollisionVolumeData"), std::string::npos);

    // Animations are not embedded in the binary S3O model.
    auto exported = s3o::exportModel(model);
    ASSERT_TRUE(exported.ok()) << joinDiagnostics(exported.diagnostics);
    EXPECT_FALSE(bytesContainPattern(*exported, "turret spin"));
    EXPECT_FALSE(bytesContainPattern(*exported, "Run_turret_spin"));
    EXPECT_FALSE(bytesContainPattern(*exported, "SetSignalMask"));
    EXPECT_FALSE(bytesContainPattern(*exported, "while true do"));
    auto imported = s3o::importModel(*exported, "script_unit");
    ASSERT_TRUE(imported.ok());
    EXPECT_TRUE(imported->model.animations.empty());
    EXPECT_EQ(stripLineComments(script).find("Spring.SetUnitPieceCollisionVolumeData("),
              std::string::npos);

    // Diagnostics for duplicates/invalid tracks: empty animation is skipped with warning.
    Model modelWithEmpty = model;
    Animation emptyAnim;
    emptyAnim.name = "empty_anim";
    emptyAnim.duration = 1.0;
    modelWithEmpty.animations.push_back(emptyAnim);
    std::vector<Diagnostic> emptyDiags;
    const std::string emptyScript =
        generateAnimationUnitScriptLua(modelWithEmpty, "script_unit", &emptyDiags);
    EXPECT_EQ(emptyScript.find("empty_anim"), std::string::npos);
    EXPECT_TRUE(hasWarning(emptyDiags)) << joinDiagnostics(emptyDiags);
    bool emptyWarning = false;
    for (const Diagnostic& d : emptyDiags) {
        if (d.severity == Severity::Warning && d.message.find("empty_anim") != std::string::npos &&
            (d.message.find("skipped") != std::string::npos || d.message.find("no valid") != std::string::npos)) {
            emptyWarning = true;
        }
    }
    EXPECT_TRUE(emptyWarning) << joinDiagnostics(emptyDiags);
}

TEST(AnimationTest, PieceCollisionSetupCallsMatchVolumesAndPreorder) {
    ScriptFixture f = makeScriptFixture();
    Model& model = f.model;

    // Enable distinct volumes per piece. Order: root(1, disabled), body(2),
    // barrel(3), turret(4, disabled), sensor(5).
    model.usePieceCollisionVolumes = true;
    model.findPiece(kRootPieceId)->collision.type = CollisionType::Disabled;
    {
        CollisionVolume v = model.findPiece(f.body)->collision;
        v.type = CollisionType::Cylinder;
        v.axis = Axis::Z;
        v.scales = Vec3(2.0f, 4.0f, 6.0f);
        v.offsets = Vec3(0.1f, 0.2f, 0.3f);
        model.findPiece(f.body)->collision = v;
    }
    {
        CollisionVolume v = model.findPiece(f.barrel)->collision;
        v.type = CollisionType::Sphere;
        v.axis = Axis::X; // ignored for sphere display/code except axis code emitted
        v.scales = Vec3(1.5f, 2.5f, 3.5f);
        v.offsets = Vec3(-0.25f, 0.5f, -0.75f);
        model.findPiece(f.barrel)->collision = v;
    }
    model.findPiece(f.turret)->collision.type = CollisionType::Disabled;
    {
        CollisionVolume v = model.findPiece(f.sensor)->collision;
        v.type = CollisionType::Box;
        v.axis = Axis::Y;
        v.scales = Vec3(0.4f, 0.5f, 0.6f);
        v.offsets = Vec3(0.0f, 1.0f, 2.0f);
        model.findPiece(f.sensor)->collision = v;
    }
    // Simple animation so script is not only collision setup.
    Animation anim;
    anim.name = "idle";
    anim.duration = 1.5123456789;
    anim.loop = true;
    setKeyframe(anim, f.body, AnimationChannel::Rotation, 1.5123456789, Vec3(0, 10, 12));
    model.animations.push_back(anim);

    std::vector<Diagnostic> diags;
    const std::string script =
        generateAnimationUnitScriptLua(model, "collision_unit", &diags);
    const LuaCheckResult syntax = checkLuaSyntax(script);
    if (!syntax.available) {
        GTEST_SKIP() << "luac not available";
    }
    EXPECT_TRUE(syntax.ok) << syntax.output << "\n--- script ---\n" << script;
    EXPECT_TRUE(scriptContainsPattern(script, "SetupPieceCollisionVolumes()"));

    const auto calls = findFunctionCalls(script, "Spring.SetUnitPieceCollisionVolumeData");
    const auto order = preorderPieces(model);
    ASSERT_EQ(order.size(), 5u);
    ASSERT_EQ(calls.size(), order.size()) << "expected one call per preorder piece";
    for (size_t i = 0; i < calls.size(); ++i) {
        SCOPED_TRACE("call " + std::to_string(i));
        const auto& args = calls[i];
        ASSERT_EQ(args.size(), 11u);
        EXPECT_EQ(args[0], "unitID");
        EXPECT_EQ(args[1], std::to_string(i + 1)); // 1-based preorder piece index
        const Piece* piece = model.findPiece(order[i]);
        ASSERT_NE(piece, nullptr);
        const CollisionVolume& vol = piece->collision;
        if (vol.enabled() && vol.isFinite()) {
            EXPECT_EQ(args[2], "true");
            EXPECT_NEAR(std::stof(args[3]), vol.scales.x, 1e-3f);
            EXPECT_NEAR(std::stof(args[4]), vol.scales.y, 1e-3f);
            EXPECT_NEAR(std::stof(args[5]), vol.scales.z, 1e-3f);
            EXPECT_NEAR(std::stof(args[6]), vol.offsets.x, 1e-3f);
            EXPECT_NEAR(std::stof(args[7]), vol.offsets.y, 1e-3f);
            EXPECT_NEAR(std::stof(args[8]), vol.offsets.z, 1e-3f);
            EXPECT_EQ(std::stoi(args[9]), collisionTypeCode(vol));
            EXPECT_EQ(std::stoi(args[10]), collisionAxisCode(vol));
        } else {
            EXPECT_EQ(args[2], "false");
            // Disabled/invalid volumes are emitted with valid numeric values.
            for (size_t k = 3; k < args.size(); ++k) {
                EXPECT_NO_THROW((void)std::stof(args[k]));
            }
        }
    }
    // Spot-check concrete expected values for body and sensor.
    EXPECT_EQ(calls[1][1], "2");
    EXPECT_EQ(calls[1][2], "true");
    EXPECT_NEAR(std::stof(calls[1][9]), 1.0f, 1e-6f);  // Cylinder code 1
    EXPECT_NEAR(std::stof(calls[1][10]), 2.0f, 1e-6f); // Axis Z code 2
    EXPECT_EQ(calls[2][2], "true");
    EXPECT_NEAR(std::stof(calls[2][9]), 3.0f, 1e-6f);  // Sphere code 3
    EXPECT_EQ(calls[0][2], "false");
    EXPECT_EQ(calls[3][2], "false");
    EXPECT_EQ(calls[4][2], "true");
    EXPECT_NEAR(std::stof(calls[4][9]), 2.0f, 1e-6f);  // Box code 2
    EXPECT_NEAR(std::stof(calls[4][10]), 1.0f, 1e-6f); // Axis Y code 1

    // Disabling the option removes all per-piece collision calls.
    model.usePieceCollisionVolumes = false;
    std::vector<Diagnostic> diags2;
    const std::string plainScript =
        generateAnimationUnitScriptLua(model, "collision_unit", &diags2);
    EXPECT_EQ(plainScript.find("SetUnitPieceCollisionVolumeData"), std::string::npos);
    EXPECT_EQ(plainScript.find("SetupPieceCollisionVolumes"), std::string::npos);
    const LuaCheckResult plainSyntax = checkLuaSyntax(plainScript);
    EXPECT_TRUE(plainSyntax.ok) << plainSyntax.output;

    // Collision data is not embedded in S3O either.
    auto exported = s3o::exportModel(model);
    ASSERT_TRUE(exported.ok());
    EXPECT_FALSE(bytesContainPattern(*exported, "SetUnitPieceCollisionVolumeData"));
    EXPECT_FALSE(bytesContainPattern(*exported, "SetupPieceCollisionVolumes"));
}

} // namespace
} // namespace rme
