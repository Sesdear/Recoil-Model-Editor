#pragma once

#include "core/Model.h"
#include "scripting/ScriptTypes.h"

#include <string>
#include <vector>

namespace rme {

/// Result of statically parsing a UnitDef Lua file into the visual form values.
struct ParsedUnitDef {
    bool safeToEdit = false;
    bool foundUnitDefTable = false;
    std::string reason; // warning when !safeToEdit
    UnitConfig config;
    std::vector<Diagnostic> diagnostics;
};

/// Statically parses generated or user-edited UnitDef Lua source without
/// executing it. Supports "local <name> = { ... }" UnitDef tables and returns
/// values for the visual form fields. If the source cannot be safely converted
/// (invalid Lua, computed/modified UnitDef table, non-literal values for managed
/// fields, unsupported structure), safeToEdit is false, reason explains why,
/// and callers must keep the source untouched.
ParsedUnitDef parseUnitDefLuaForVisual(const std::string& code, const Model& model);

/// Updates only the specified UnitDef fields in existing Lua source, preserving
/// comments, custom fields, functions and all code outside managed values.
/// If the source is not safely editable, returns false, leaves outCode = code
/// (or unchanged) and fills diagnostics with a warning. Never deletes custom
/// fields. When code is empty/only whitespace, generates a fresh UnitDef with
/// the current model/config.
bool updateUnitDefLuaFields(const std::string& code, const UnitConfig& config,
                            const Model& model, std::string& outCode,
                            std::vector<Diagnostic>* diagnostics = nullptr);

} // namespace rme
