#pragma once

#include "core/Model.h"
#include "scripting/ScriptTypes.h"

#include <string>
#include <vector>

namespace rme {

/// Generates a Recoil WeaponDefs Lua file (`return { [name] = weaponDef }`)
/// using verified documented fields (name, weaponType, range, reloadTime,
/// damage, weaponVelocity, areaOfEffect, ...). Does not reference pieces or
/// external assets that are not present.
std::string generateWeaponDefsLua(const Model& model, const ScriptingState& scripting,
                                  std::vector<Diagnostic>* diagnostics = nullptr);

} // namespace rme
