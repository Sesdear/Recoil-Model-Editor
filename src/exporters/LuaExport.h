#pragma once

#include "core/Model.h"
#include "core/Result.h"

#include <string>
#include <vector>

namespace rme {

/// Lua string literal with safe escaping.
std::string luaQuote(const std::string& text);
/// Formats a float for Lua without unnecessary trailing zeroes (finite values only).
std::string luaNumber(float value);

/// UnitDef Lua (`units/<unitName>.lua`) with collision/selection fields inline.
/// Fills missing objectName/scriptName/unitName from model.exportSettings and
/// model.name. Appends warnings when additional game-specific configuration is
/// required for full in-game use.
std::string generateUnitDefLua(const Model& model, std::vector<Diagnostic>* diagnostics = nullptr);

/// Configuration fragment (`scripts/generated/<unit>_collision.lua`) that
/// returns a Lua table with UnitDef collision/selection keys and per-piece
/// collision data (Spring.SetUnitPieceCollisionVolumeData calls are generated
/// by the unit script). Only documented fields are emitted.
std::string generateCollisionFragmentLua(const Model& model, std::vector<Diagnostic>* diagnostics = nullptr);

} // namespace rme
