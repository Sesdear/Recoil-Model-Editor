#pragma once

#include "core/Model.h"
#include "scripting/ScriptTypes.h"

#include <cstddef>
#include <string>
#include <vector>

namespace rme {

struct LuaCompletionItem {
    std::string label;
    std::string detail;
    std::string kind; // "function", "field", "piece", "keyword", "variable"
};

/// Builds context-aware completion items for the Lua editor: Recoil engine
/// unit-script / Spring API functions, UnitDef parameter names, and names of
/// pieces in the current model. Does not execute Lua.
std::vector<LuaCompletionItem> buildLuaCompletions(const Model& model,
                                                   const ScriptingState& scripting,
                                                   const std::string& sourceText,
                                                   size_t cursorOffset);

} // namespace rme
