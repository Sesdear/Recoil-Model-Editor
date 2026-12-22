#pragma once

#include "core/Model.h"

#include <string>
#include <vector>

namespace rme {

/// Generates the Lua unit script (`scripts/<unit>.lua`) for Recoil Engine's
/// unit_script.lua framework: animation functions and callins for every
/// Animation in the model, plus Spring.SetUnitPieceCollisionVolumeData calls
/// for per-piece collision volumes when usePieceCollisionVolumes is enabled.
/// Does not embed S3O or collision data in the binary model.
std::string generateAnimationUnitScriptLua(const Model& model, const std::string& unitName = {},
                                           std::vector<Diagnostic>* diagnostics = nullptr);

/// Extended unit-script generator used by scripting::generateUnitScriptLua.
/// Allows callers to disable animations, per-piece collision setup, piece
/// declarations or role metadata while reusing the verified LuaUnitScript
/// generation pipeline.
std::string generateUnitScriptLuaForState(const Model& model, const ScriptingState& scripting,
                                          bool includeAnimations,
                                          bool includePieceCollision,
                                          bool declarePieces,
                                          bool includeRolesComment,
                                          std::vector<Diagnostic>* diagnostics = nullptr);

} // namespace rme
