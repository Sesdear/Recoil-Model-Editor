#include "exporters/LuaAnimation.h"

#include "animation/Animation.h"
#include "collision/CollisionVolumes.h"
#include "core/Geometry.h"
#include "exporters/ExportUtils.h"
#include "exporters/LuaExport.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rme {

namespace {

constexpr double kPiD = 3.14159265358979323846;
constexpr double kDegToRadD = kPiD / 180.0;
constexpr double kRotationSubStepDegrees = 60.0;
constexpr int kMaxRotationSubSteps = 720;
constexpr size_t kUniqueSignalMasks = 24;

bool isAsciiAlnum(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

std::string sanitizeIdentifier(std::string_view text, std::string_view fallback) {
    std::string result;
    result.reserve(text.size());
    for (unsigned char c : text) {
        if (isAsciiAlnum(c)) {
            result.push_back(static_cast<char>(c));
        } else if (result.empty() || result.back() != '_') {
            result.push_back('_');
        }
    }
    while (!result.empty() && result.back() == '_') result.pop_back();
    if (result.empty()) result.assign(fallback);
    return result;
}

std::string uniqueIdentifier(const std::string& base, std::unordered_set<std::string>& used) {
    std::string candidate = base;
    int suffix = 2;
    while (!used.insert(candidate).second) {
        candidate = base + "_" + std::to_string(suffix++);
    }
    return candidate;
}

bool isLuaReservedIdentifier(const std::string& identifier) {
    static const std::unordered_set<std::string> reserved = {
        "and", "break", "do", "else", "elseif", "end", "false", "for",
        "function", "goto", "if", "in", "local", "nil", "not", "or",
        "repeat", "return", "then", "true", "until", "while",
        "piece", "script", "unitid", "spring", "setuppiececollisionvolumes",
    };
    return reserved.find(export_detail::asciiLower(identifier)) != reserved.end();
}

std::string uniquePieceIdentifier(const std::string& pieceName,
                                  std::unordered_set<std::string>& usedLower) {
    const std::string sanitized = sanitizeIdentifier(pieceName, "piece");
    const std::string base = "piece_" + sanitized;
    std::string candidate = base;
    int suffix = 2;
    for (;;) {
        const std::string lower = export_detail::asciiLower(candidate);
        if (!isLuaReservedIdentifier(candidate) && usedLower.insert(lower).second) {
            return candidate;
        }
        candidate = base + "_" + std::to_string(suffix++);
    }
}

struct PieceDeclarationInfo {
    PieceId id = kInvalidPiece;
    std::string name;
    std::string identifier;
};

void emitPieceDeclarations(std::ostringstream& out, const Model& model,
                           const std::vector<PieceId>& preorder,
                           const std::map<PieceId, PieceRole>* pieceRoles,
                           bool includeRolesComment) {
    std::vector<PieceDeclarationInfo> declarations;
    declarations.reserve(preorder.size());
    std::unordered_set<std::string> usedLower;
    for (PieceId id : preorder) {
        const Piece* piece = model.findPiece(id);
        if (piece == nullptr) continue;
        PieceDeclarationInfo info;
        info.id = id;
        info.name = piece->name;
        info.identifier = uniquePieceIdentifier(piece->name, usedLower);
        declarations.push_back(std::move(info));
    }
    if (declarations.empty()) return;

    out << "-- Piece declarations (existing S3O/preorder pieces only; 1-based indices used by "
           "engine calls below).\n";
    for (const PieceDeclarationInfo& decl : declarations) {
        const Piece* piece = model.findPiece(decl.id);
        const Vec3 pivot = piece != nullptr ? worldPivot(model, decl.id) : Vec3(0.0f);
        out << "local " << decl.identifier << " = piece(" << luaQuote(decl.name)
            << ") -- pivot=(" << luaNumber(pivot.x) << ", " << luaNumber(pivot.y) << ", "
            << luaNumber(pivot.z) << ")\n";
    }
    out << "\n";

    if (!includeRolesComment || pieceRoles == nullptr || pieceRoles->empty()) return;

    struct RoleEntry {
        std::string key;
        std::string pieceIdentifier;
    };
    std::vector<RoleEntry> entries;
    for (const PieceDeclarationInfo& decl : declarations) {
        const auto it = pieceRoles->find(decl.id);
        if (it == pieceRoles->end() || it->second == PieceRole::None) continue;
        const std::string key = pieceRoleKey(it->second);
        if (key.empty()) continue;
        entries.push_back({key, decl.identifier});
    }
    if (entries.empty()) return;

    out << "-- Roles: ";
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) out << "; ";
        out << entries[i].key << " = " << entries[i].pieceIdentifier;
    }
    out << "\n";
    std::unordered_set<std::string> emittedRoleLocals;
    for (const RoleEntry& entry : entries) {
        if (!emittedRoleLocals.insert(entry.key).second) continue;
        out << "local role_" << sanitizeIdentifier(entry.key, "role") << " = "
            << entry.pieceIdentifier << "\n";
    }
    out << "\n";
}

std::string luaFloat(double value) {
    if (std::isnan(value)) value = 0.0;
    if (std::isinf(value)) value = std::signbit(value) ? -1.0e30 : 1.0e30;
    value = std::clamp(value, -3.0e38, 3.0e38);
    float formatted = static_cast<float>(value);
    if (formatted == 0.0f && value != 0.0) {
        formatted = value > 0.0 ? 1.0e-30f : -1.0e-30f;
    }
    if (formatted == 0.0f) formatted = 0.0f;
    return luaNumber(formatted);
}

std::string commentSafe(std::string text) {
    for (char& c : text) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) c = ' ';
    }
    return text;
}

void addWarning(std::vector<Diagnostic>* diagnostics, std::string message) {
    if (diagnostics != nullptr) {
        diagnostics->push_back(Diagnostic::warning(std::move(message)));
    }
}

bool finiteLinear(const Mat3& m) {
    for (glm::length_t c = 0; c < 3; ++c) {
        for (glm::length_t r = 0; r < 3; ++r) {
            if (!std::isfinite(m[c][r])) return false;
        }
    }
    return true;
}

bool identityLinear(const Mat3& m, float epsilon = 1e-5f) {
    for (glm::length_t c = 0; c < 3; ++c) {
        for (glm::length_t r = 0; r < 3; ++r) {
            const float expected = c == r ? 1.0f : 0.0f;
            if (std::fabs(m[c][r] - expected) > epsilon) return false;
        }
    }
    return true;
}

/// True for A = s * I (including uniform negative scale / mirroring).
bool scalarLinear(const Mat3& m, float epsilon = 1e-5f) {
    const float s = m[0][0];
    if (!std::isfinite(s)) return false;
    const float tolerance = epsilon * std::max(1.0f, std::fabs(s));
    for (glm::length_t c = 0; c < 3; ++c) {
        for (glm::length_t r = 0; r < 3; ++r) {
            const float expected = c == r ? s : 0.0f;
            if (std::fabs(m[c][r] - expected) > tolerance) return false;
        }
    }
    return true;
}

PiecePose poseFor(const AnimationPose& pose, PieceId piece) {
    const auto it = pose.pieces.find(piece);
    return it != pose.pieces.end() ? it->second : PiecePose{};
}

void emitVisibility(std::ostringstream& out, const std::string& indent, uint32_t luaIndex, bool visible) {
    out << indent << (visible ? "Show(" : "Hide(") << luaIndex << ")\n";
}

struct CompiledAnimation {
    Animation animation;
    std::string safeName;
    bool looping = false;
    std::string maskExpression;
    std::string runName;
    std::string playName;
    std::string stopName;
};

struct PieceChannels {
    PieceId piece = kInvalidPiece;
    uint32_t luaIndex = 0;
    bool hasPosition = false;
    bool hasRotation = false;
    bool hasScale = false;
    bool hasVisibility = false;
};

void emitTimeline(std::ostringstream& out, const CompiledAnimation& compiled,
                  const std::unordered_map<PieceId, uint32_t>& pieceIndices,
                  std::vector<Diagnostic>* diagnostics) {
    const Animation& anim = compiled.animation;
    const double duration = anim.duration;

    std::vector<PieceChannels> pieces;
    for (const AnimationTrack& track : anim.tracks) {
        const auto indexIt = pieceIndices.find(track.piece);
        if (indexIt == pieceIndices.end()) continue;

        auto it = std::find_if(pieces.begin(), pieces.end(), [&](const PieceChannels& info) {
            return info.piece == track.piece;
        });
        if (it == pieces.end()) {
            PieceChannels info;
            info.piece = track.piece;
            info.luaIndex = indexIt->second;
            pieces.push_back(info);
            it = std::prev(pieces.end());
        }
        switch (track.channel) {
            case AnimationChannel::Position: it->hasPosition = true; break;
            case AnimationChannel::Rotation: it->hasRotation = true; break;
            case AnimationChannel::Scale: it->hasScale = true; break;
            case AnimationChannel::Visibility: it->hasVisibility = true; break;
        }
    }
    std::sort(pieces.begin(), pieces.end(), [](const PieceChannels& a, const PieceChannels& b) {
        return a.luaIndex < b.luaIndex;
    });

    bool hasRotationTracks = false;
    bool warnedNonUniformScale = false;
    for (const AnimationTrack& track : anim.tracks) {
        if (track.channel == AnimationChannel::Rotation) hasRotationTracks = true;
        if (track.channel == AnimationChannel::Scale && !warnedNonUniformScale) {
            for (const Keyframe& key : track.keyframes) {
                if (std::fabs(key.value.x - key.value.y) > 1e-4f ||
                    std::fabs(key.value.x - key.value.z) > 1e-4f) {
                    addWarning(diagnostics,
                               "Animation '" + anim.name +
                                   "': UnitScript.Scale() only supports uniform scale; using the X "
                                   "multiplier for non-uniform scale keys.");
                    warnedNonUniformScale = true;
                    break;
                }
            }
        }
    }

    // Collect all keyframe times, then subdivide rotation intervals so every
    // angular step stays well below 180 degrees (Turn chooses the shortest arc).
    std::vector<double> baseTimes;
    baseTimes.reserve(2 + anim.tracks.size() * 4);
    baseTimes.push_back(0.0);
    baseTimes.push_back(duration);
    for (const AnimationTrack& track : anim.tracks) {
        for (const Keyframe& key : track.keyframes) {
            baseTimes.push_back(std::clamp(key.time, 0.0, duration));
        }
    }
    std::sort(baseTimes.begin(), baseTimes.end());
    {
        std::vector<double> unique;
        unique.reserve(baseTimes.size());
        for (double t : baseTimes) {
            if (unique.empty() || t - unique.back() > 1e-7) unique.push_back(t);
        }
        if (unique.empty() || unique.front() > 0.0) unique.insert(unique.begin(), 0.0);
        if (unique.back() < duration) unique.push_back(duration);
        if (unique.size() < 2) unique = {0.0, duration};
        unique.front() = 0.0;
        unique.back() = duration;
        baseTimes = std::move(unique);
    }

    std::vector<double> times;
    times.reserve(baseTimes.size() * 2);
    for (size_t i = 0; i + 1 < baseTimes.size(); ++i) {
        const double a = baseTimes[i];
        const double b = baseTimes[i + 1];
        times.push_back(a);
        if (b <= a) continue;

        int subSteps = 1;
        if (hasRotationTracks) {
            const AnimationPose poseA = evaluateAnimation(anim, a);
            const AnimationPose poseB = evaluateAnimation(anim, b);
            double maxDelta = 0.0;
            for (const PieceChannels& info : pieces) {
                if (!info.hasRotation) continue;
                const PiecePose pa = poseFor(poseA, info.piece);
                const PiecePose pb = poseFor(poseB, info.piece);
                const Vec3 va = pa.hasRotation ? pa.rotationDeltaDegrees : Vec3(0.0f);
                const Vec3 vb = pb.hasRotation ? pb.rotationDeltaDegrees : Vec3(0.0f);
                const Vec3 delta = vb - va;
                maxDelta = std::max(maxDelta, std::max({std::fabs(static_cast<double>(delta.x)),
                                                        std::fabs(static_cast<double>(delta.y)),
                                                        std::fabs(static_cast<double>(delta.z))}));
            }
            if (maxDelta > kRotationSubStepDegrees) {
                const double needed = std::ceil(maxDelta / kRotationSubStepDegrees - 1e-9);
                subSteps = std::clamp(static_cast<int>(needed), 1, kMaxRotationSubSteps);
                if (needed > kMaxRotationSubSteps) {
                    addWarning(diagnostics,
                               "Animation '" + anim.name +
                                   "': very large rotation delta; rotation subdivision was capped.");
                }
            }
        }
        for (int k = 1; k < subSteps; ++k) {
            times.push_back(a + (b - a) * (static_cast<double>(k) / static_cast<double>(subSteps)));
        }
    }
    times.push_back(baseTimes.back());
    std::sort(times.begin(), times.end());
    {
        std::vector<double> unique;
        unique.reserve(times.size());
        for (double t : times) {
            if (unique.empty() || t - unique.back() > 1e-9) unique.push_back(t);
        }
        if (unique.size() < 2) unique = {0.0, duration};
        unique.front() = 0.0;
        unique.back() = duration;
        times = std::move(unique);
    }

    std::vector<AnimationPose> poses;
    poses.reserve(times.size());
    for (double t : times) poses.push_back(evaluateAnimation(anim, t));

    out << "local function " << compiled.runName << "()\n";
    out << "    SetSignalMask(" << compiled.maskExpression << ")\n";
    if (compiled.looping) out << "    while true do\n";
    const std::string indent = compiled.looping ? "        " : "    ";

    // Snap every animated channel to its t=0 value at the start of each run
    // (and of every loop iteration) so relative Move/Turn/Scale calls reset
    // correctly when a loop is not a multiple of a full revolution.
    std::unordered_map<PieceId, bool> currentVisibility;
    for (const PieceChannels& info : pieces) {
        const PiecePose pose = poseFor(poses.front(), info.piece);
        if (info.hasPosition) {
            const Vec3 value = pose.hasPosition ? pose.positionDelta : Vec3(0.0f);
            for (int axis = 0; axis < 3; ++axis) {
                out << indent << "Move(" << info.luaIndex << ", " << (axis + 1) << ", "
                    << luaFloat(static_cast<double>(value[axis])) << ")\n";
            }
        }
        if (info.hasRotation) {
            const Vec3 value = pose.hasRotation ? pose.rotationDeltaDegrees : Vec3(0.0f);
            for (int axis = 0; axis < 3; ++axis) {
                const double radians = static_cast<double>(value[axis]) * kDegToRadD;
                out << indent << "Turn(" << info.luaIndex << ", " << (axis + 1) << ", "
                    << luaFloat(radians) << ")\n";
            }
        }
        if (info.hasScale) {
            const double value = pose.hasScale ? static_cast<double>(pose.scaleMultiplier.x) : 1.0;
            out << indent << "Scale(" << info.luaIndex << ", " << luaFloat(value) << ")\n";
        }
        if (info.hasVisibility) {
            const bool visible = pose.hasVisibility ? pose.visible : true;
            emitVisibility(out, indent, info.luaIndex, visible);
            currentVisibility[info.piece] = visible;
        }
    }

    for (size_t i = 0; i + 1 < times.size(); ++i) {
        const double t0 = times[i];
        const double t1 = times[i + 1];
        const double dt = t1 - t0;
        if (dt <= 0.0) continue;

        // Visibility is a step channel: apply changes when the boundary is reached.
        if (i > 0) {
            for (const PieceChannels& info : pieces) {
                if (!info.hasVisibility) continue;
                const PiecePose pose = poseFor(poses[i], info.piece);
                const bool visible = pose.hasVisibility ? pose.visible : true;
                auto& previous = currentVisibility[info.piece];
                if (visible != previous) {
                    emitVisibility(out, indent, info.luaIndex, visible);
                    previous = visible;
                }
            }
        }

        std::vector<std::string> calls;
        std::vector<std::string> waits;
        for (const PieceChannels& info : pieces) {
            const PiecePose pa = poseFor(poses[i], info.piece);
            const PiecePose pb = poseFor(poses[i + 1], info.piece);

            if (info.hasPosition) {
                const Vec3 va = pa.hasPosition ? pa.positionDelta : Vec3(0.0f);
                const Vec3 vb = pb.hasPosition ? pb.positionDelta : Vec3(0.0f);
                for (int axis = 0; axis < 3; ++axis) {
                    const double delta = static_cast<double>(vb[axis] - va[axis]);
                    if (std::fabs(delta) <= 1e-6) continue;
                    const double speed = std::fabs(delta) / dt;
                    calls.push_back("Move(" + std::to_string(info.luaIndex) + ", " + std::to_string(axis + 1) +
                                    ", " + luaFloat(static_cast<double>(vb[axis])) + ", " + luaFloat(speed) + ")");
                    waits.push_back("WaitForMove(" + std::to_string(info.luaIndex) + ", " +
                                    std::to_string(axis + 1) + ")");
                }
            }
            if (info.hasRotation) {
                const Vec3 va = pa.hasRotation ? pa.rotationDeltaDegrees : Vec3(0.0f);
                const Vec3 vb = pb.hasRotation ? pb.rotationDeltaDegrees : Vec3(0.0f);
                for (int axis = 0; axis < 3; ++axis) {
                    const double deltaDeg = static_cast<double>(vb[axis] - va[axis]);
                    if (std::fabs(deltaDeg) <= 1e-4) continue;
                    const double destination = static_cast<double>(vb[axis]) * kDegToRadD;
                    const double speed = std::fabs(deltaDeg) * kDegToRadD / dt;
                    calls.push_back("Turn(" + std::to_string(info.luaIndex) + ", " + std::to_string(axis + 1) +
                                    ", " + luaFloat(destination) + ", " + luaFloat(speed) + ")");
                    waits.push_back("WaitForTurn(" + std::to_string(info.luaIndex) + ", " +
                                    std::to_string(axis + 1) + ")");
                }
            }
            if (info.hasScale) {
                const double va = pa.hasScale ? static_cast<double>(pa.scaleMultiplier.x) : 1.0;
                const double vb = pb.hasScale ? static_cast<double>(pb.scaleMultiplier.x) : 1.0;
                const double delta = vb - va;
                if (std::fabs(delta) <= 1e-6) continue;
                const double speed = std::fabs(delta) / dt;
                calls.push_back("Scale(" + std::to_string(info.luaIndex) + ", " + luaFloat(vb) + ", " +
                                luaFloat(speed) + ")");
                waits.push_back("WaitForScale(" + std::to_string(info.luaIndex) + ")");
            }
        }

        if (!calls.empty()) {
            for (const std::string& call : calls) out << indent << call << "\n";
            for (const std::string& wait : waits) out << indent << wait << "\n";
        } else {
            double milliseconds = dt * 1000.0;
            if (!(milliseconds >= 1.0)) milliseconds = 1.0;
            if (milliseconds > 2.0e9) milliseconds = 2.0e9;
            out << indent << "Sleep(" << luaFloat(milliseconds) << ")\n";
        }
    }

    // Apply visibility keyframes that land exactly at the animation end.
    for (const PieceChannels& info : pieces) {
        if (!info.hasVisibility) continue;
        const PiecePose pose = poseFor(poses.back(), info.piece);
        const bool visible = pose.hasVisibility ? pose.visible : true;
        auto& previous = currentVisibility[info.piece];
        if (visible != previous) {
            emitVisibility(out, indent, info.luaIndex, visible);
            previous = visible;
        }
    }

    if (compiled.looping) out << "    end\n";
    out << "end\n\n";

    out << "function " << compiled.stopName << "()\n";
    out << "    Signal(" << compiled.maskExpression << ")\n";
    out << "end\n\n";

    out << "function " << compiled.playName << "()\n";
    out << "    " << compiled.stopName << "()\n";
    out << "    StartThread(" << compiled.runName << ")\n";
    out << "end\n\n";
}

struct ScriptGenerationParams {
    std::string unitLabel;
    const std::map<PieceId, PieceRole>* pieceRoles = nullptr;
    bool includeAnimations = true;
    bool includePieceCollision = true;
    bool declarePieces = true;
    bool includeRolesComment = true;
};

std::string generateUnitScriptLuaCore(const Model& model, const ScriptGenerationParams& params,
                                      std::vector<Diagnostic>* diagnostics) {
    const std::string unitLabel = sanitizeIdentifier(params.unitLabel, "unit");

    std::ostringstream out;
    out << "-- >>> RME AUTO-GENERATED BEGIN (unit_script_" << unitLabel << ")\n";
    out << "-- Generated by Recoil Model Editor for unit '" << unitLabel << "'.\n";
    out << "-- Recoil Lua unit script (Spring.UnitScript / unit_script.lua framework).\n";
    out << "-- Model data: name='" << commentSafe(model.name) << "', modelRadius="
        << luaFloat(static_cast<double>(model.s3o.radius)) << ", modelHeight="
        << luaFloat(static_cast<double>(model.s3o.height)) << ", mid=("
        << luaFloat(static_cast<double>(model.s3o.mid.x)) << ", "
        << luaFloat(static_cast<double>(model.s3o.mid.y)) << ", "
        << luaFloat(static_cast<double>(model.s3o.mid.z)) << ").\n";
    {
        const BoundingBox bounds = effectiveBounds(model);
        if (bounds.valid) {
            out << "-- Model bounds: min=(" << luaFloat(static_cast<double>(bounds.min.x)) << ", "
                << luaFloat(static_cast<double>(bounds.min.y)) << ", "
                << luaFloat(static_cast<double>(bounds.min.z)) << "), max=("
                << luaFloat(static_cast<double>(bounds.max.x)) << ", "
                << luaFloat(static_cast<double>(bounds.max.y)) << ", "
                << luaFloat(static_cast<double>(bounds.max.z)) << ").\n";
        }
    }
    out << "-- Textures: texture1=" << luaQuote(model.texture1)
        << ", texture2=" << luaQuote(model.texture2) << ".\n";
    if (params.includeAnimations && !model.animations.empty()) {
        out << "--\n";
        out << "-- Timing and coordinate conventions verified against Recoil's\n";
        out << "-- LuaUnitScript / UnitScript implementation:\n";
        out << "--   Move(piece, axis, destination, speed)  destination in elmos, speed elmos/second\n";
        out << "--   Turn(piece, axis, destination, speed)  destination in radians, speed radians/second\n";
        out << "--   Scale(piece, destination, speed)       uniform multiplier, speed 1/second\n";
        out << "--   Show/Hide(piece) change piece visibility; Sleep(ms) has 33 ms granularity\n";
        out << "--   piece indices are 1-based in S3O/engine pre-order\n";
        out << "--\n";
        out << "-- Looping animations start automatically in Create() and stop in Deactivate();\n";
        out << "-- Activate() restarts them. Non-looping animations are exposed as global\n";
        out << "-- Play_<name>() / Stop_<name>() functions and require a game-side trigger:\n";
        out << "--   local env = Spring.UnitScript.GetScriptEnv(unitID)\n";
        out << "--   Spring.UnitScript.CallAsUnit(unitID, env.Play_<name>)\n";
    }
    out << "\n";

    const std::vector<PieceId> preorder = preorderPieces(model);
    std::unordered_map<PieceId, uint32_t> pieceIndices;
    pieceIndices.reserve(preorder.size());
    for (size_t i = 0; i < preorder.size(); ++i) {
        pieceIndices.emplace(preorder[i], static_cast<uint32_t>(i + 1));
    }

    if (params.declarePieces) {
        emitPieceDeclarations(out, model, preorder, params.pieceRoles,
                              params.includeRolesComment);
    }

    const bool emitPieceCollisionSetup =
        params.includePieceCollision && model.usePieceCollisionVolumes && !preorder.empty();
    if (emitPieceCollisionSetup) {
        out << "local function SetupPieceCollisionVolumes()\n";
        for (size_t i = 0; i < preorder.size(); ++i) {
            const Piece* piece = model.findPiece(preorder[i]);
            if (piece == nullptr) continue;
            const uint32_t luaIndex = static_cast<uint32_t>(i + 1);
            const CollisionVolume& volume = piece->collision;
            if (volume.enabled() && volume.isFinite()) {
                out << "    Spring.SetUnitPieceCollisionVolumeData(unitID, " << luaIndex
                    << ", true, " << luaFloat(static_cast<double>(volume.scales.x)) << ", "
                    << luaFloat(static_cast<double>(volume.scales.y)) << ", "
                    << luaFloat(static_cast<double>(volume.scales.z)) << ", "
                    << luaFloat(static_cast<double>(volume.offsets.x)) << ", "
                    << luaFloat(static_cast<double>(volume.offsets.y)) << ", "
                    << luaFloat(static_cast<double>(volume.offsets.z)) << ", "
                    << collisionTypeCode(volume) << ", " << collisionAxisCode(volume) << ")\n";
            } else {
                if (volume.enabled() && !volume.isFinite()) {
                    addWarning(diagnostics,
                               "Piece '" + piece->name +
                                   "' has a non-finite collision volume; exported as disabled.");
                }
                // Invalid volumes cannot be passed to InitShape; pass a valid Box
                // shape while keeping the volume disabled via the enable flag.
                out << "    Spring.SetUnitPieceCollisionVolumeData(unitID, " << luaIndex
                    << ", false, 1, 1, 1, 0, 0, 0, 2, 1)\n";
            }
        }
        out << "end\n\n";
    }

    std::vector<CompiledAnimation> compiled;
    if (params.includeAnimations) {
        compiled.reserve(model.animations.size());
        std::unordered_set<std::string> usedIdentifiers;

        for (const Animation& source : model.animations) {
            CompiledAnimation info;
            info.animation = source;
            const std::string displayName =
                source.name.empty() ? std::string("animation") : source.name;

            const size_t dropped = sanitizeAnimation(info.animation, model);
            if (dropped > 0) {
                addWarning(diagnostics,
                           "Animation '" + displayName + "': dropped or merged " +
                               std::to_string(dropped) + " invalid or duplicate track(s).");
            }

            size_t unreachableTracks = 0;
            info.animation.tracks.erase(
                std::remove_if(info.animation.tracks.begin(), info.animation.tracks.end(),
                               [&](const AnimationTrack& track) {
                                   if (pieceIndices.find(track.piece) != pieceIndices.end())
                                       return false;
                                   ++unreachableTracks;
                                   return true;
                               }),
                info.animation.tracks.end());
            if (unreachableTracks > 0) {
                addWarning(diagnostics,
                           "Animation '" + displayName + "': dropped " +
                               std::to_string(unreachableTracks) +
                               " track(s) referencing pieces not reachable from the model root.");
            }

            if (info.animation.tracks.empty()) {
                addWarning(diagnostics,
                           "Animation '" + displayName +
                               "' has no valid keyframed tracks and was skipped.");
                continue;
            }

            // S3O bakes every piece's rest rotation/scale into its vertices and
            // offsets. Position deltas authored in the original local frame still
            // map exactly to the baked world-aligned frame via the ancestor linear
            // transform; rotations cannot generally be represented after a
            // non-uniform/mirrored or rotated ancestor bake, so diagnose them.
            std::unordered_set<PieceId> warnedAncestorRotation;
            for (AnimationTrack& track : info.animation.tracks) {
                if (track.channel != AnimationChannel::Position &&
                    track.channel != AnimationChannel::Rotation) {
                    continue;
                }
                const Piece* piece = model.findPiece(track.piece);
                if (piece == nullptr) continue;
                const Mat3 ancestorLinear(parentWorldMatrix(model, track.piece));
                if (!finiteLinear(ancestorLinear)) continue;
                if (track.channel == AnimationChannel::Position) {
                    if (!identityLinear(ancestorLinear)) {
                        for (Keyframe& key : track.keyframes) {
                            const Vec3 transformed = ancestorLinear * key.value;
                            if (isFinite(transformed)) key.value = transformed;
                        }
                    }
                } else if (!scalarLinear(ancestorLinear) &&
                           warnedAncestorRotation.insert(track.piece).second) {
                    addWarning(diagnostics,
                               "Animation '" + displayName + "': rotation track on piece '" +
                                   piece->name +
                                   "' is authored under an ancestor with a non-identity rest "
                                   "transform (rotation or non-uniform/mirrored scale). S3O bakes "
                                   "that ancestor into geometry, so exported UnitScript Turn() "
                                   "rotates in the baked frame and may differ from the editor "
                                   "preview; bake ancestor transforms before export for exact "
                                   "rotation matching.");
                }
            }

            info.safeName =
                uniqueIdentifier(sanitizeIdentifier(info.animation.name, "animation"),
                                 usedIdentifiers);
            info.looping = info.animation.loop;
            info.maskExpression =
                compiled.size() < kUniqueSignalMasks
                    ? std::to_string(1u << compiled.size())
                    : luaQuote("rme_anim_" + std::to_string(compiled.size()));
            info.runName = "Run_" + info.safeName;
            info.playName = "Play_" + info.safeName;
            info.stopName = "Stop_" + info.safeName;

            if (!info.looping) {
                addWarning(diagnostics,
                           "Animation '" + displayName + "' is non-looping; exported as " +
                               info.playName + "()/" + info.stopName +
                               "() and requires a game-specific script trigger.");
            }
            compiled.push_back(std::move(info));
        }

        for (const CompiledAnimation& info : compiled) {
            emitTimeline(out, info, pieceIndices, diagnostics);
        }
    }

    out << "function script.Create()\n";
    bool createHasBody = false;
    if (emitPieceCollisionSetup) {
        out << "    SetupPieceCollisionVolumes()\n";
        createHasBody = true;
    }
    for (const CompiledAnimation& info : compiled) {
        if (!info.looping) continue;
        out << "    " << info.playName << "()\n";
        createHasBody = true;
    }
    if (!createHasBody) {
        if (!params.includeAnimations) {
            out << "    -- No initialization steps.\n";
        } else if (!emitPieceCollisionSetup) {
            out << "    -- No looping animations to initialize.\n";
        } else {
            out << "    -- No per-piece collision volumes or looping animations to initialize.\n";
        }
    }
    out << "end\n";

    const bool anyLooping = std::any_of(compiled.begin(), compiled.end(),
                                        [](const CompiledAnimation& info) { return info.looping; });
    if (anyLooping) {
        out << "\nfunction script.Activate()\n";
        for (const CompiledAnimation& info : compiled) {
            if (info.looping) out << "    " << info.playName << "()\n";
        }
        out << "end\n";

        out << "\nfunction script.Deactivate()\n";
        for (const CompiledAnimation& info : compiled) {
            if (info.looping) out << "    " << info.stopName << "()\n";
        }
        out << "end\n";
    }

    out << "-- <<< RME AUTO-GENERATED END\n";
    return out.str();
}

} // namespace

std::string generateAnimationUnitScriptLua(const Model& model, const std::string& unitName,
                                           std::vector<Diagnostic>* diagnostics) {
    std::string rawUnitName;
    if (!unitName.empty()) {
        rawUnitName = unitName;
    } else if (!model.exportSettings.unitName.empty()) {
        rawUnitName = model.exportSettings.unitName;
    } else if (!model.name.empty()) {
        rawUnitName = model.name;
    } else {
        rawUnitName = "unit";
    }
    ScriptGenerationParams params;
    params.unitLabel = sanitizeIdentifier(rawUnitName, "unit");
    params.pieceRoles = model.scripting.initialized ? &model.scripting.pieceRoles : nullptr;
    return generateUnitScriptLuaCore(model, params, diagnostics);
}

std::string generateUnitScriptLuaForState(const Model& model, const ScriptingState& scripting,
                                          bool includeAnimations, bool includePieceCollision,
                                          bool declarePieces, bool includeRolesComment,
                                          std::vector<Diagnostic>* diagnostics) {
    std::string unitId;
    if (scripting.initialized) {
        const std::string internal = export_detail::trimCopy(scripting.unit.internalName);
        if (!internal.empty()) unitId = export_detail::sanitizeIdentifier(internal, "unit");
    }
    if (unitId.empty()) unitId = effectiveUnitId(model);

    ScriptGenerationParams params;
    params.unitLabel = unitId;
    if (!scripting.pieceRoles.empty()) {
        params.pieceRoles = &scripting.pieceRoles;
    } else if (model.scripting.initialized && !model.scripting.pieceRoles.empty()) {
        params.pieceRoles = &model.scripting.pieceRoles;
    }
    params.includeAnimations = includeAnimations;
    params.includePieceCollision = includePieceCollision;
    params.declarePieces = declarePieces;
    params.includeRolesComment = includeRolesComment;
    return generateUnitScriptLuaCore(model, params, diagnostics);
}

} // namespace rme
