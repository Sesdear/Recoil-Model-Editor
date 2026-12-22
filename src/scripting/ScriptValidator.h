#pragma once

#include "core/Model.h"
#include "core/Result.h"
#include "scripting/ScriptTypes.h"

#include <string>
#include <vector>

namespace rme {

/// Static validation of generated/edited Lua configurations. Never executes
/// user Lua. Diagnostics related to a file include "path:line:" in message
/// when a line can be determined.
/// If gameProjectDirectory is non-empty, files/movement classes/loaders in the
/// target project are checked as well (when available).
std::vector<Diagnostic> validateScriptConfiguration(const Model& model,
                                                    const ScriptingState& scripting,
                                                    const std::string& gameProjectDirectory = {});

/// Validates only a single Lua buffer (syntax + piece references + UnitDef /
/// WeaponDef / FeatureDef compatibility where recognized).
std::vector<Diagnostic> validateLuaBuffer(const Model& model, const ScriptingState& scripting,
                                          const std::string& path, const std::string& content);

} // namespace rme
