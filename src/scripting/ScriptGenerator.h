#pragma once

#include "core/Model.h"
#include "scripting/ScriptTypes.h"

#include <string>
#include <vector>

namespace rme {

struct GeneratedScript {
    ScriptFileKind kind = ScriptFileKind::Other;
    std::string path;
    std::string content;
    std::vector<Diagnostic> diagnostics;
};

/// Generates content for one category using default model-derived path.
/// For Other, returns a safe Lua module template with the default path.
GeneratedScript generateScriptContent(ScriptFileKind kind, const Model& model,
                                       const ScriptingState& scripting);

/// Generates the file content for a specific target path (kind known by
/// caller). For UnitDef uses visual config + collision fields; UnitScript uses
/// unit script generator; etc. This ignores ScriptFile.excludedFromGeneration.
GeneratedScript generateScriptContentForPath(ScriptFileKind kind, const std::string& path,
                                             const Model& model,
                                             const ScriptingState& scripting);

/// Generates all applicable categories from the current model. Does not skip
/// excluded workspace files (callers decide); includes UnitDef, UnitScript,
/// Collision (when collision data is relevant), Animations (when animations
/// exist), WeaponDefs (when unit can attack), FeatureDefs only when the model
/// has feature data/workspace? Here it includes FeatureDefs as an optional
/// default template only if requested? Documented: always returns UnitDef and
/// UnitScript; other categories when relevant (see implementation).
std::vector<GeneratedScript> generateAllScriptContents(const Model& model,
                                                       const ScriptingState& scripting);

/// Helper used by generators to preserve/wrap auto blocks. May be used by UI.
bool scriptKindHasApplicableData(ScriptFileKind kind, const Model& model,
                                 const ScriptingState& scripting);

} // namespace rme
