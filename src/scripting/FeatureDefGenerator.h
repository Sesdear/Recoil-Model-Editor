#pragma once

#include "core/Model.h"
#include "scripting/ScriptTypes.h"

#include <string>
#include <vector>

namespace rme {

/// Generates a Recoil FeatureDefs Lua file (`return { [name] = featureDef }`)
/// using documented fields (object, description, metal, energy, health,
/// footprintX/Z, collisionVolumeType, ...). Derived from model data.
std::string generateFeatureDefsLua(const Model& model, const ScriptingState& scripting,
                                   std::vector<Diagnostic>* diagnostics = nullptr);

} // namespace rme
