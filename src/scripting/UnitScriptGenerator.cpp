#include "scripting/UnitScriptGenerator.h"

#include "exporters/LuaAnimation.h"

namespace rme {

std::string generateUnitScriptLua(const Model& model, const ScriptingState& scripting,
                                  const UnitScriptOptions& options,
                                  std::vector<Diagnostic>* diagnostics) {
    return generateUnitScriptLuaForState(model, scripting, options.includeAnimations,
                                         options.includePieceCollision, options.declarePieces,
                                         options.includeRolesComment, diagnostics);
}

} // namespace rme
