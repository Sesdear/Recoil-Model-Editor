#pragma once

#include "core/Model.h"
#include "scripting/ScriptTypes.h"

#include <string>
#include <vector>

namespace rme {

/// Generates an animation-only Recoil unit script (piece declarations,
/// Run_/Play_/Stop_/script.Create/Activate/Deactivate for all model
/// animations, without per-piece collision setup).
std::string generateAnimationsConfigLua(const Model& model, const ScriptingState& scripting,
                                        std::vector<Diagnostic>* diagnostics = nullptr);

} // namespace rme
