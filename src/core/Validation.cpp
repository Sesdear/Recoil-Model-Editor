#include "core/Validation.h"
#include "core/Geometry.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace rme {

namespace {

bool isFiniteMesh(const Mesh& mesh) {
    for (const auto& v : mesh.vertices) {
        if (!isFinite(v.position) || !isFinite(v.normal) || !std::isfinite(v.uv.x) || !std::isfinite(v.uv.y)) return false;
    }
    return true;
}

void add(std::vector<ValidationIssue>& out, Severity sev, std::string code, std::string msg, PieceId piece = kInvalidPiece) {
    out.push_back({sev, std::move(code), std::move(msg), piece});
}

} // namespace

std::vector<ValidationIssue> validateModel(const Model& model) {
    std::vector<ValidationIssue> issues;
    std::unordered_map<PieceId, const Piece*> byId;
    for (const auto& p : model.pieces) {
        if (p.id == kInvalidPiece) {
            add(issues, Severity::Error, "piece.invalid_id", "Piece with invalid id 0 at index " + std::to_string(byId.size()), p.id);
            continue;
        }
        if (!byId.emplace(p.id, &p).second) {
            add(issues, Severity::Error, "piece.duplicate_id", "Duplicate piece id " + std::to_string(p.id) + " (" + p.name + ")", p.id);
        }
        if (p.name.empty()) add(issues, Severity::Error, "piece.empty_name", "Piece " + std::to_string(p.id) + " has an empty name", p.id);
        if (p.name.find('\0') != std::string::npos) add(issues, Severity::Error, "piece.nul_name", "Piece name contains NUL byte", p.id);
        if (!isFinite(p.transform)) add(issues, Severity::Error, "piece.nan_transform", "Piece '" + p.name + "' has non-finite transform values", p.id);
        if (p.transform.scale.x == 0.0f || p.transform.scale.y == 0.0f || p.transform.scale.z == 0.0f) {
            add(issues, Severity::Error, "piece.zero_scale", "Piece '" + p.name + "' has a zero scale component", p.id);
        }
        if (!isFiniteMesh(p.mesh)) add(issues, Severity::Error, "mesh.nan", "Piece '" + p.name + "' has non-finite vertex data", p.id);
        if (p.mesh.indices.size() % 3 != 0) add(issues, Severity::Error, "mesh.index_count", "Piece '" + p.name + "' index count is not divisible by 3", p.id);
        for (uint32_t idx : p.mesh.indices) {
            if (idx >= p.mesh.vertices.size()) {
                add(issues, Severity::Error, "mesh.index_range", "Piece '" + p.name + "' has an out-of-range vertex index", p.id);
                break;
            }
        }
        if (p.material < -1 || p.material >= static_cast<int>(model.materials.size())) {
            add(issues, Severity::Error, "piece.material", "Piece '" + p.name + "' references a missing material", p.id);
        }
        if (p.marker && !p.mesh.empty()) add(issues, Severity::Warning, "piece.marker_mesh", "Marker piece '" + p.name + "' has non-empty geometry", p.id);
        if (!isFinite(p.editorColor)) {
            add(issues, Severity::Error, "piece.appearance", "Piece '" + p.name + "' has non-finite editor color values", p.id);
        }
        if (!std::isfinite(p.editorOpacity)) {
            add(issues, Severity::Error, "piece.appearance", "Piece '" + p.name + "' has a non-finite editor opacity", p.id);
        } else if (p.editorOpacity < 0.0f || p.editorOpacity > 1.0f) {
            add(issues, Severity::Error, "piece.appearance", "Piece '" + p.name + "' editor opacity " + std::to_string(p.editorOpacity) + " is outside the range [0, 1]", p.id);
        }
        if (p.excludedFromExport) {
            add(issues, Severity::Info, "piece.excluded", "Piece '" + p.name + "' is excluded from export", p.id);
        }
        if (!p.collision.isFinite()) add(issues, Severity::Error, "collision.nan", "Piece '" + p.name + "' collision volume has non-finite values", p.id);
        if (p.collision.enabled() && (p.collision.scales.x <= 0.0f || p.collision.scales.y <= 0.0f || p.collision.scales.z <= 0.0f)) {
            add(issues, Severity::Warning, "collision.scale", "Piece '" + p.name + "' collision scales should be positive", p.id);
        }
        if (p.mesh.triangleCount() == 0 && !p.marker) {
            // Empty non-marker pieces are legal structural nodes (e.g. S3O roots).
        }
    }

    if (!model.findPiece(kRootPieceId)) add(issues, Severity::Error, "model.no_root", "Model has no root piece (id 1)");
    for (const auto& p : model.pieces) {
        if (p.isRoot()) {
            if (p.id != kRootPieceId) add(issues, Severity::Error, "piece.multiple_roots", "Only piece 1 may have no parent; found '" + p.name + "'", p.id);
            continue;
        }
        const auto it = byId.find(p.parent);
        if (it == byId.end()) {
            add(issues, Severity::Error, "hierarchy.orphan", "Piece '" + p.name + "' references a missing parent", p.id);
            continue;
        }
        const auto& siblings = it->second->children;
        if (std::find(siblings.begin(), siblings.end(), p.id) == siblings.end()) {
            add(issues, Severity::Error, "hierarchy.missing_child_ref", "Parent of '" + p.name + "' does not list it as a child", p.id);
        }
    }
    for (const auto& p : model.pieces) {
        for (PieceId c : p.children) {
            if (c == p.id) {
                add(issues, Severity::Error, "hierarchy.self_cycle", "Piece '" + p.name + "' lists itself as a child", p.id);
                continue;
            }
            const auto it = byId.find(c);
            if (it == byId.end()) {
                add(issues, Severity::Error, "hierarchy.missing_child", "Piece '" + p.name + "' references missing child " + std::to_string(c), p.id);
                continue;
            }
            if (it->second->parent != p.id) {
                add(issues, Severity::Error, "hierarchy.child_parent_mismatch", "Child '" + it->second->name + "' does not point back to parent '" + p.name + "'", c);
            }
        }
    }
    // Cycle detection by walking parents from every piece.
    for (const auto& p : model.pieces) {
        std::unordered_set<PieceId> seen;
        const Piece* cur = &p;
        while (cur) {
            if (!seen.insert(cur->id).second) {
                add(issues, Severity::Error, "hierarchy.cycle", "Cyclic parent chain involving piece '" + cur->name + "'", cur->id);
                break;
            }
            if (cur->parent == kInvalidPiece) break;
            const auto it = byId.find(cur->parent);
            cur = it == byId.end() ? nullptr : it->second;
        }
    }

    // Names should be unique because Lua scripts and piece lookups rely on them.
    {
        std::unordered_map<std::string, PieceId> names;
        for (const auto& p : model.pieces) {
            if (p.name.empty()) continue;
            const auto [it, inserted] = names.emplace(p.name, p.id);
            if (!inserted) add(issues, Severity::Warning, "piece.duplicate_name", "Duplicate piece name '" + p.name + "' (Lua scripts resolve names case-insensitively)", p.id);
        }
    }

    for (size_t i = 0; i < model.materials.size(); ++i) {
        const auto& m = model.materials[i];
        if (m.name.empty()) add(issues, Severity::Error, "material.empty_name", "Material index " + std::to_string(i) + " has an empty name");
        for (size_t j = i + 1; j < model.materials.size(); ++j) {
            if (model.materials[j].name == m.name) add(issues, Severity::Error, "material.duplicate_name", "Duplicate material name '" + m.name + "'");
        }
    }

    // Non-finite or invalid S3O header values.
    if (!std::isfinite(model.s3o.radius) || !std::isfinite(model.s3o.height) || !isFinite(model.s3o.mid)) {
        add(issues, Severity::Error, "s3o.nan", "S3O metadata contains non-finite values");
    }
    if (model.s3o.manualBounds && !model.s3o.boundsOverride.valid) add(issues, Severity::Warning, "s3o.empty_manual_bounds", "Manual bounding box is enabled but invalid");
    if (!model.unitCollision.isFinite() || !model.selectionCollision.isFinite()) add(issues, Severity::Error, "collision.nan", "Unit or selection collision volume has non-finite values");

    for (const auto& anim : model.animations) {
        if (anim.duration <= 0.0 || !std::isfinite(anim.duration)) add(issues, Severity::Error, "animation.duration", "Animation '" + anim.name + "' has invalid duration");
        for (const auto& t : anim.tracks) {
            if (!model.findPiece(t.piece)) add(issues, Severity::Warning, "animation.missing_piece", "Animation '" + anim.name + "' references missing piece " + std::to_string(t.piece));
            for (size_t k = 0; k < t.keyframes.size(); ++k) {
                if (!std::isfinite(t.keyframes[k].time) || !isFinite(t.keyframes[k].value)) add(issues, Severity::Error, "animation.nan", "Animation '" + anim.name + "' has non-finite keyframe values");
                if (k > 0 && t.keyframes[k].time < t.keyframes[k - 1].time) add(issues, Severity::Error, "animation.unsorted", "Animation '" + anim.name + "' has unsorted keyframes");
            }
        }
    }

    const ModelStats st = computeStats(model);
    if (st.triangles == 0) add(issues, Severity::Info, "model.empty_geometry", "Model contains no triangles");
    if (model.materials.size() > 1) add(issues, Severity::Info, "s3o.materials", "S3O supports a single material with up to two textures; consider an atlas");
    return issues;
}

bool hasValidationErrors(const std::vector<ValidationIssue>& issues) {
    return std::any_of(issues.begin(), issues.end(), [](const ValidationIssue& i) { return i.severity == Severity::Error; });
}

std::string formatValidationIssues(const std::vector<ValidationIssue>& issues) {
    std::ostringstream os;
    for (const auto& i : issues) {
        const char* sev = i.severity == Severity::Error ? "ERROR" : (i.severity == Severity::Warning ? "WARN" : "INFO");
        os << '[' << sev << "] " << i.code << ": " << i.message;
        if (i.piece != kInvalidPiece) os << " (piece " << i.piece << ')';
        os << '\n';
    }
    return os.str();
}

} // namespace rme
