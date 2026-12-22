#pragma once

#include "core/Model.h"
#include "scripting/ScriptTypes.h"

#include <string>
#include <vector>

namespace rme {

/// Generates collision configuration Lua for scripts/generated/<unit>_collision.lua.
/// Returns a documented UnitDef collision/selection fragment plus a local table
/// of per-piece collision volumes (name, 1-based index, enabled, type, axis,
/// scales, offsets) matching the collision editor and unit script setup.
std::string generateCollisionConfigLua(const Model& model, const ScriptingState& scripting,
                                       std::vector<Diagnostic>* diagnostics = nullptr);

} // namespace rme
