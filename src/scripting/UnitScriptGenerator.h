#pragma once

#include "core/Model.h"
#include "scripting/ScriptTypes.h"

#include <string>
#include <vector>

namespace rme {

struct UnitScriptOptions {
    bool includeAnimations = true;
    bool includePieceCollision = true;
    bool declarePieces = true;
    bool includeRolesComment = true;
};

/// Generates the Recoil unit script for scripts/<unit>.lua. Declares every
/// existing reachable piece via local ... = piece("name") (never references
/// missing pieces), emits animation functions and (when enabled) per-piece
/// collision volume setup. Reuses the verified LuaUnitScript contract.
std::string generateUnitScriptLua(const Model& model, const ScriptingState& scripting,
                                  const UnitScriptOptions& options = {},
                                  std::vector<Diagnostic>* diagnostics = nullptr);

} // namespace rme
