#include "scripting/LuaCompletion.h"

#include "core/Geometry.h"
#include "scripting/LuaSyntax.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace rme {
namespace {

struct StaticCompletion {
    const char* label;
    const char* detail;
    const char* kind;
};

std::string lowerAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        if (c >= 'A' && c <= 'Z') out.push_back(static_cast<char>(c - 'A' + 'a'));
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        const unsigned char a = static_cast<unsigned char>(text[i]);
        const unsigned char b = static_cast<unsigned char>(prefix[i]);
        const unsigned char la = (a >= 'A' && a <= 'Z') ? static_cast<unsigned char>(a - 'A' + 'a') : a;
        const unsigned char lb = (b >= 'A' && b <= 'Z') ? static_cast<unsigned char>(b - 'A' + 'a') : b;
        if (la != lb) return false;
    }
    return true;
}

bool isIdentifierChar(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c >= 0x80;
}

const StaticCompletion kFrameworkGlobals[] = {
    {"unitID", "unit ID (localized by unit_script_header.lua)", "variable"},
    {"unitDefID", "unit definition ID", "variable"},
    {"UnitDef", "UnitDef table for this unit", "variable"},
    {"UnitScript", "Spring.UnitScript API table", "variable"},
    {"EmitSfx", "EmitSfx(piece, sfxType) emit piece effect", "function"},
    {"Explode", "Explode(piece, pos) explode piece", "function"},
    {"GetUnitValue", "GetUnitValue(value, [piece, ...]) read COB value", "function"},
    {"SetUnitValue", "SetUnitValue(value, [piece, ...], value) write COB value", "function"},
    {"Hide", "Hide(piece) hide model piece", "function"},
    {"Show", "Show(piece) show model piece", "function"},
    {"Move", "Move(piece, axis, destination, speed) move piece", "function"},
    {"Turn", "Turn(piece, axis, destination, speed) rotate piece", "function"},
    {"Spin", "Spin(piece, axis, speed, [accel]) spin piece", "function"},
    {"StopSpin", "StopSpin(piece, axis, [decel]) stop spinning piece", "function"},
    {"Scale", "Scale(piece, destination, speed) scale piece", "function"},
    {"MultiSetPieceVisibility",
     "MultiSetPieceVisibility(pieces, visible) show/hide several pieces", "function"},
    {"MultiMove", "MultiMove(pieces, axis, destination, speed) move several pieces", "function"},
    {"MultiTurn", "MultiTurn(pieces, axis, destination, speed) turn several pieces", "function"},
    {"MultiSpin", "MultiSpin(pieces, axis, speed, [accel]) spin several pieces", "function"},
    {"MultiStopSpin", "MultiStopSpin(pieces, axis, [decel]) stop several pieces", "function"},
    {"MultiScale", "MultiScale(pieces, destination, speed) scale several pieces", "function"},
    {"MultiExplode", "MultiExplode(pieces, pos) explode several pieces", "function"},
    {"StartThread", "StartThread(fn, ...) start cooperative script thread", "function"},
    {"Signal", "Signal(mask) signal thread mask", "function"},
    {"SetSignalMask", "SetSignalMask(mask) set current thread signal mask", "function"},
    {"Sleep", "Sleep(milliseconds) yield script thread", "function"},
    {"WaitForMove", "WaitForMove(piece, axis) wait for move completion", "function"},
    {"WaitForTurn", "WaitForTurn(piece, axis) wait for turn completion", "function"},
    {"WaitForScale", "WaitForScale(piece, axis) wait for scale completion", "function"},
    {"x_axis", "X axis constant (1)", "variable"},
    {"y_axis", "Y axis constant (2)", "variable"},
    {"z_axis", "Z axis constant (3)", "variable"},
    {"piece", "piece(name) resolve model piece name to 1-based index", "function"},
    {"include", "include(file) include Lua script relative to scripts/", "function"},
    {"script", "unit script call-in table", "variable"},
};

const StaticCompletion kScriptCallins[] = {
    {"Create", "script.Create() unit script call-in", "function"},
    {"Activate", "script.Activate() unit script call-in", "function"},
    {"Deactivate", "script.Deactivate() unit script call-in", "function"},
    {"Killed", "script.Killed(recentDamage, maxHealth) call-in", "function"},
    {"Damage", "script.Damage(amount) call-in", "function"},
    {"AimWeapon", "script.AimWeapon(weaponNum, heading, pitch) call-in", "function"},
    {"AimShield", "script.AimShield(weaponNum) call-in", "function"},
    {"FireWeapon", "script.FireWeapon(weaponNum) call-in", "function"},
    {"EndBurst", "script.EndBurst(weaponNum) call-in", "function"},
    {"BeginBurst", "script.BeginBurst(weaponNum) call-in", "function"},
    {"Shot", "script.Shot(weaponNum) call-in", "function"},
    {"RockUnit", "script.RockUnit(dirX, dirY, dirZ) call-in", "function"},
    {"HitByWeapon", "script.HitByWeapon(x, z, dir, weaponDefID) call-in", "function"},
    {"MoveRate", "script.MoveRate(rate) call-in", "function"},
    {"SetDirection", "script.SetDirection(heading, pitch) call-in", "function"},
    {"SetSpeed", "script.SetSpeed(speed) call-in", "function"},
    {"SetUnitValue", "script.SetUnitValue(value, piece, ...) call-in", "function"},
    {"GetUnitValue", "script.GetUnitValue(value, piece, ...) call-in", "function"},
    {"WindChanged", "script.WindChanged(factor) call-in", "function"},
    {"WaterChanged", "script.WaterChanged(waterLevel) call-in", "function"},
    {"StartMoving", "script.StartMoving() call-in", "function"},
    {"StopMoving", "script.StopMoving() call-in", "function"},
    {"TransportPickup", "script.TransportPickup(unitID) call-in", "function"},
    {"TransportDrop", "script.TransportDrop(unitID, x, y, z) call-in", "function"},
};

const StaticCompletion kSpringApis[] = {
    {"SetUnitPieceCollisionVolumeData",
     "Spring.SetUnitPieceCollisionVolumeData(unitID, pieceIndex, enable, sx, sy, sz, ox, oy, oz[, type[, axis]])",
     "function"},
    {"GetUnitPieceMap", "Spring.GetUnitPieceMap(unitID) -> name to 1-based index map", "function"},
    {"GetUnitPosition", "Spring.GetUnitPosition(unitID) -> x, y, z", "function"},
    {"SetUnitNoDraw", "Spring.SetUnitNoDraw(unitID, noDraw)", "function"},
    {"SetUnitNoSelect", "Spring.SetUnitNoSelect(unitID, noSelect)", "function"},
    {"SetUnitCollisionVolumeData",
     "Spring.SetUnitCollisionVolumeData(unitID, sx, sy, sz, ox, oy, oz, type, axis)", "function"},
    {"SetUnitHealth", "Spring.SetUnitHealth(unitID, health)", "function"},
    {"GetUnitHealth", "Spring.GetUnitHealth(unitID) -> health, maxHealth, ...", "function"},
    {"GetUnitVelocity", "Spring.GetUnitVelocity(unitID) -> vx, vy, vz", "function"},
    {"GetUnitHeading", "Spring.GetUnitHeading(unitID) -> heading", "function"},
    {"GetUnitTransformMatrix",
     "Spring.GetUnitTransformMatrix(unitID) -> 12 matrix values", "function"},
    {"GetUnitWeaponState", "Spring.GetUnitWeaponState(unitID, weaponNum, state)", "function"},
    {"SetUnitWeaponState", "Spring.SetUnitWeaponState(unitID, weaponNum, state, value)", "function"},
    {"SetUnitShieldState", "Spring.SetUnitShieldState(unitID, weaponNum, enabled)", "function"},
    {"Echo", "Spring.Echo(...) log message", "function"},
    {"Log", "Spring.Log(section, level, ...) log message", "function"},
    {"GetGameFrame", "Spring.GetGameFrame() -> frame", "function"},
    {"GetUnitDefID", "Spring.GetUnitDefID(unitID) -> unitDefID", "function"},
    {"SpawnCEG", "Spring.SpawnCEG(cegName, x, y, z, ...)", "function"},
    {"PlaySoundFile", "Spring.PlaySoundFile(soundFile, volume, ...)", "function"},
    {"GetUnitRulesParam", "Spring.GetUnitRulesParam(unitID, paramName)", "function"},
    {"SetUnitRulesParam", "Spring.SetUnitRulesParam(unitID, paramName, value)", "function"},
};

const StaticCompletion kUnitScriptApis[] = {
    {"Move", "UnitScript.Move(piece, axis, destination, speed)", "function"},
    {"Turn", "UnitScript.Turn(piece, axis, destination, speed)", "function"},
    {"Scale", "UnitScript.Scale(piece, destination, speed)", "function"},
    {"Show", "UnitScript.Show(piece)", "function"},
    {"Hide", "UnitScript.Hide(piece)", "function"},
    {"Sleep", "UnitScript.Sleep(milliseconds)", "function"},
    {"Signal", "UnitScript.Signal(mask)", "function"},
    {"SetSignalMask", "UnitScript.SetSignalMask(mask)", "function"},
    {"StartThread", "UnitScript.StartThread(fn, ...)", "function"},
    {"WaitForMove", "UnitScript.WaitForMove(piece, axis)", "function"},
    {"WaitForTurn", "UnitScript.WaitForTurn(piece, axis)", "function"},
    {"WaitForScale", "UnitScript.WaitForScale(piece, axis)", "function"},
    {"GetScriptEnv", "UnitScript.GetScriptEnv(unitID) -> environment", "function"},
    {"CallAsUnit", "UnitScript.CallAsUnit(unitID, fn, ...)", "function"},
    {"SetPieceVisibility", "UnitScript.SetPieceVisibility(piece, visible)", "function"},
    {"Spin", "UnitScript.Spin(piece, axis, speed, accel)", "function"},
    {"StopSpin", "UnitScript.StopSpin(piece, axis, decel)", "function"},
    {"MultiSetPieceVisibility", "UnitScript.MultiSetPieceVisibility(pieces, visible)", "function"},
    {"MultiMove", "UnitScript.MultiMove(pieces, axis, destination, speed)", "function"},
    {"MultiTurn", "UnitScript.MultiTurn(pieces, axis, destination, speed)", "function"},
    {"MultiSpin", "UnitScript.MultiSpin(pieces, axis, speed, accel)", "function"},
    {"MultiStopSpin", "UnitScript.MultiStopSpin(pieces, axis, decel)", "function"},
    {"MultiScale", "UnitScript.MultiScale(pieces, destination, speed)", "function"},
    {"MultiExplode", "UnitScript.MultiExplode(pieces, pos)", "function"},
    {"IsInMove", "UnitScript.IsInMove(piece, axis)", "function"},
    {"IsInTurn", "UnitScript.IsInTurn(piece, axis)", "function"},
    {"IsInSpin", "UnitScript.IsInSpin(piece, axis)", "function"},
    {"IsInScale", "UnitScript.IsInScale(piece, axis)", "function"},
    {"SetDeathScriptFinished", "UnitScript.SetDeathScriptFinished(wreckLevel)", "function"},
    {"GetUnitValue", "UnitScript.GetUnitValue(value, ...)", "function"},
    {"SetUnitValue", "UnitScript.SetUnitValue(value, ...)", "function"},
    {"GetActiveUnitID", "UnitScript.GetActiveUnitID()", "function"},
    {"CreateScript", "UnitScript.CreateScript(unitID, callIns)", "function"},
    {"UpdateCallIn", "UnitScript.UpdateCallIn(unitID, callin, func)", "function"},
};

const StaticCompletion kUnitDefFields[] = {
    {"name", "UnitDef internal name", "field"},
    {"humanName", "UnitDef display name", "field"},
    {"description", "UnitDef description", "field"},
    {"objectname", "UnitDef 3D model file (base .s3o name)", "field"},
    {"objectName", "UnitDef 3D model alias (engine tag is objectname)", "field"},
    {"script", "UnitDef unit script path relative to scripts/", "field"},
    {"buildPic", "UnitDef build picture", "field"},
    {"category", "UnitDef category", "field"},
    {"health", "UnitDef hit points", "field"},
    {"metalCost", "UnitDef metal cost", "field"},
    {"energyCost", "UnitDef energy cost", "field"},
    {"buildTime", "UnitDef build time", "field"},
    {"footprintX", "UnitDef footprint width in squares", "field"},
    {"footprintZ", "UnitDef footprint depth in squares", "field"},
    {"sightDistance", "UnitDef sight range", "field"},
    {"canMove", "UnitDef can move", "field"},
    {"movementClass", "UnitDef movement class name", "field"},
    {"speed", "UnitDef movement speed", "field"},
    {"rSpeed", "UnitDef turn rate/speed", "field"},
    {"maxAcc", "UnitDef acceleration", "field"},
    {"maxDec", "UnitDef deceleration", "field"},
    {"turnRate", "UnitDef turn rate", "field"},
    {"turnInPlace", "UnitDef can turn in place", "field"},
    {"canAttack", "UnitDef can attack", "field"},
    {"canGuard", "UnitDef can guard", "field"},
    {"canPatrol", "UnitDef can patrol", "field"},
    {"builder", "UnitDef is a builder", "field"},
    {"reclaimable", "UnitDef can be reclaimed", "field"},
    {"repairable", "UnitDef can be repaired", "field"},
    {"side", "UnitDef side", "field"},
    {"collisionVolumeType", "UnitDef collision volume type", "field"},
    {"collisionVolumeScales", "UnitDef collision volume full extents", "field"},
    {"collisionVolumeOffsets", "UnitDef collision volume offsets", "field"},
    {"selectionVolumeType", "UnitDef selection volume type", "field"},
    {"selectionVolumeScales", "UnitDef selection volume full extents", "field"},
    {"selectionVolumeOffsets", "UnitDef selection volume offsets", "field"},
    {"usePieceCollisionVolumes", "UnitDef use per-piece collision volumes", "field"},
    {"usePieceSelectionVolumes", "UnitDef use per-piece selection volumes", "field"},
    {"weapons", "UnitDef weapon slots", "field"},
    {"weaponType", "WeaponDef type", "field"},
    {"range", "WeaponDef range", "field"},
    {"reloadTime", "WeaponDef reload time", "field"},
    {"weaponVelocity", "WeaponDef projectile velocity", "field"},
    {"damage", "WeaponDef damage table", "field"},
    {"areaOfEffect", "WeaponDef area of effect", "field"},
    {"customParams", "UnitDef/WeaponDef custom parameter table", "field"},
};

const StaticCompletion kStdlibFunctions[] = {
    {"pairs", "pairs(table) iterate key/value pairs", "function"},
    {"ipairs", "ipairs(table) iterate array elements", "function"},
    {"next", "next(table[, index])", "function"},
    {"print", "print(...)", "function"},
    {"tostring", "tostring(value)", "function"},
    {"tonumber", "tonumber(value[, base])", "function"},
    {"type", "type(value)", "function"},
    {"assert", "assert(value[, message])", "function"},
    {"error", "error(message[, level])", "function"},
    {"pcall", "pcall(fn, ...)", "function"},
    {"xpcall", "xpcall(fn, errorHandler, ...)", "function"},
    {"select", "select(index, ...)", "function"},
    {"unpack", "unpack(table[, i[, j]])", "function"},
    {"rawget", "rawget(table, key)", "function"},
    {"rawset", "rawset(table, key, value)", "function"},
    {"setmetatable", "setmetatable(table, metatable)", "function"},
    {"getmetatable", "getmetatable(object)", "function"},
    {"require", "require(moduleName)", "function"},
};

const StaticCompletion kStdlibTables[] = {
    {"table", "Lua table library", "variable"},
    {"math", "Lua math library", "variable"},
    {"string", "Lua string library", "variable"},
    {"os", "Lua os library", "variable"},
    {"io", "Lua io library", "variable"},
    {"coroutine", "Lua coroutine library", "variable"},
    {"debug", "Lua debug library", "variable"},
};

const StaticCompletion kLuaKeywords[] = {
    {"and", "Lua keyword", "keyword"},
    {"break", "Lua keyword", "keyword"},
    {"do", "Lua keyword", "keyword"},
    {"else", "Lua keyword", "keyword"},
    {"elseif", "Lua keyword", "keyword"},
    {"end", "Lua keyword", "keyword"},
    {"false", "Lua keyword", "keyword"},
    {"for", "Lua keyword", "keyword"},
    {"function", "Lua keyword", "keyword"},
    {"goto", "Lua keyword", "keyword"},
    {"if", "Lua keyword", "keyword"},
    {"in", "Lua keyword", "keyword"},
    {"local", "Lua keyword", "keyword"},
    {"nil", "Lua keyword", "keyword"},
    {"not", "Lua keyword", "keyword"},
    {"or", "Lua keyword", "keyword"},
    {"repeat", "Lua keyword", "keyword"},
    {"return", "Lua keyword", "keyword"},
    {"then", "Lua keyword", "keyword"},
    {"true", "Lua keyword", "keyword"},
    {"until", "Lua keyword", "keyword"},
    {"while", "Lua keyword", "keyword"},
};

void appendUnique(std::vector<LuaCompletionItem>& out, std::unordered_set<std::string>& seen,
                  const std::string& label, const std::string& detail, const std::string& kind) {
    if (label.empty() || !seen.insert(label).second) return;
    out.push_back({label, detail, kind});
}

void appendStatic(std::vector<LuaCompletionItem>& out, std::unordered_set<std::string>& seen,
                  const StaticCompletion* items, size_t count, const std::string& prefix = {}) {
    for (size_t i = 0; i < count; ++i) {
        appendUnique(out, seen, prefix + items[i].label, items[i].detail, items[i].kind);
    }
}

template <size_t N>
void appendStatic(std::vector<LuaCompletionItem>& out, std::unordered_set<std::string>& seen,
                  const StaticCompletion (&items)[N], const std::string& prefix = {}) {
    appendStatic(out, seen, items, N, prefix);
}

std::vector<LuaCompletionItem> buildPieceItems(const Model& model) {
    std::vector<LuaCompletionItem> items;
    std::unordered_set<std::string> seen;
    const std::vector<PieceId> preorder = preorderPieces(model);
    for (size_t i = 0; i < preorder.size(); ++i) {
        const Piece* piece = model.findPiece(preorder[i]);
        if (piece == nullptr || piece->name.empty()) continue;
        appendUnique(items, seen, piece->name, "model piece #" + std::to_string(i + 1), "piece");
    }
    return items;
}

std::vector<LuaCompletionItem> buildSpringItems() {
    std::vector<LuaCompletionItem> items;
    std::unordered_set<std::string> seen;
    for (const StaticCompletion& api : kSpringApis) {
        appendUnique(items, seen, api.label, std::string("Spring.") + api.label + " - " + api.detail,
                     api.kind);
    }
    appendUnique(items, seen, "UnitScript", "Spring.UnitScript API table", "variable");
    return items;
}

std::vector<LuaCompletionItem> buildUnitScriptItems() {
    std::vector<LuaCompletionItem> items;
    std::unordered_set<std::string> seen;
    for (const StaticCompletion& api : kUnitScriptApis) {
        appendUnique(items, seen, api.label, api.detail, api.kind);
    }
    return items;
}

std::vector<LuaCompletionItem> buildUnitDefItems() {
    std::vector<LuaCompletionItem> items;
    std::unordered_set<std::string> seen;
    appendStatic(items, seen, kUnitDefFields);
    return items;
}

std::vector<LuaCompletionItem> buildScriptCallinItems() {
    std::vector<LuaCompletionItem> items;
    std::unordered_set<std::string> seen;
    for (const StaticCompletion& callin : kScriptCallins) {
        appendUnique(items, seen, callin.label, callin.detail, callin.kind);
    }
    return items;
}

std::vector<LuaCompletionItem> buildGeneralItems(const Model& model) {
    std::vector<LuaCompletionItem> items;
    std::unordered_set<std::string> seen;

    appendStatic(items, seen, kFrameworkGlobals);
    for (const StaticCompletion& callin : kScriptCallins) {
        appendUnique(items, seen, std::string("script.") + callin.label,
                     std::string("unit script call-in script.") + callin.label + "()", callin.kind);
    }
    appendUnique(items, seen, "Spring", "Spring Lua API namespace", "variable");
    for (const StaticCompletion& api : kSpringApis) {
        appendUnique(items, seen, std::string("Spring.") + api.label, api.detail, api.kind);
    }
    appendUnique(items, seen, "Spring.UnitScript", "Spring.UnitScript API table", "variable");
    for (const StaticCompletion& api : kUnitScriptApis) {
        appendUnique(items, seen, std::string("Spring.UnitScript.") + api.label, api.detail,
                     api.kind);
    }
    appendStatic(items, seen, kUnitDefFields);
    appendStatic(items, seen, kStdlibFunctions);
    appendStatic(items, seen, kStdlibTables);
    appendStatic(items, seen, kLuaKeywords);

    const std::vector<PieceId> preorder = preorderPieces(model);
    for (size_t i = 0; i < preorder.size(); ++i) {
        const Piece* piece = model.findPiece(preorder[i]);
        if (piece == nullptr || piece->name.empty()) continue;
        appendUnique(items, seen, piece->name, "model piece #" + std::to_string(i + 1), "piece");
    }
    return items;
}

std::vector<LuaCompletionItem> filterByPrefix(const std::vector<LuaCompletionItem>& items,
                                              const std::string& prefix) {
    if (prefix.empty()) return items;
    std::vector<LuaCompletionItem> filtered;
    filtered.reserve(items.size());
    for (const LuaCompletionItem& item : items) {
        if (startsWithIgnoreCase(item.label, prefix)) filtered.push_back(item);
    }
    return filtered;
}

bool insidePieceStringContext(const std::string& source, size_t cursor, std::string& typed) {
    const std::vector<LuaToken> tokens = tokenizeLua(source);
    for (size_t i = 0; i < tokens.size(); ++i) {
        const LuaToken& token = tokens[i];
        if (token.kind != LuaTokenKind::String) continue;
        if (token.text.empty()) continue;
        const char first = token.text.front();
        if (first != '"' && first != '\'') continue;
        const bool closed = !token.malformed && token.text.size() >= 2 &&
                            token.text.back() == first;
        const size_t contentStart = token.offset + 1;
        const size_t contentEnd = closed ? token.offset + token.text.size() - 1
                                         : token.offset + token.text.size();
        if (cursor < contentStart) continue;
        if (closed) {
            if (cursor > contentEnd) continue;
        } else if (cursor > contentEnd) {
            continue;
        }
        if (i < 2) continue;
        if (tokens[i - 1].text != "(") continue;
        if (tokens[i - 2].kind != LuaTokenKind::Identifier || tokens[i - 2].text != "piece") {
            continue;
        }
        if (i >= 3 && (tokens[i - 3].text == "." || tokens[i - 3].text == ":")) continue;
        typed = source.substr(contentStart, cursor - contentStart);
        return true;
    }
    return false;
}

std::vector<std::string> qualifierChainBefore(const std::string& source, size_t wordStart) {
    std::vector<std::string> chainReverse;
    size_t cursor = wordStart;
    while (cursor > 0) {
        size_t p = cursor;
        while (p > 0 && (source[p - 1] == ' ' || source[p - 1] == '\t')) --p;
        if (p == 0 || source[p - 1] != '.') break;
        --p; // consume '.'
        while (p > 0 && (source[p - 1] == ' ' || source[p - 1] == '\t')) --p;
        const size_t end = p;
        while (p > 0 && isIdentifierChar(static_cast<unsigned char>(source[p - 1]))) --p;
        if (p == end) break;
        chainReverse.push_back(source.substr(p, end - p));
        cursor = p;
    }
    std::reverse(chainReverse.begin(), chainReverse.end());
    return chainReverse;
}

} // namespace

std::vector<LuaCompletionItem> buildLuaCompletions(const Model& model,
                                                   const ScriptingState& scripting,
                                                   const std::string& sourceText,
                                                   size_t cursorOffset) {
    (void)scripting;
    const size_t cursor = std::min(cursorOffset, sourceText.size());

    std::string pieceTyped;
    if (insidePieceStringContext(sourceText, cursor, pieceTyped)) {
        std::vector<LuaCompletionItem> items = buildPieceItems(model);
        const std::string lowered = lowerAscii(pieceTyped);
        // If the user is typing inside a string literal, ditch any accidental
        // characters after the quote; simple names filter by case-insensitive
        // prefix, matching Recoil piece lookup semantics.
        return filterByPrefix(items, lowered);
    }

    size_t wordStart = cursor;
    while (wordStart > 0 &&
           isIdentifierChar(static_cast<unsigned char>(sourceText[wordStart - 1]))) {
        --wordStart;
    }
    const std::string prefix = sourceText.substr(wordStart, cursor - wordStart);
    const std::vector<std::string> chain = qualifierChainBefore(sourceText, wordStart);

    if (!chain.empty()) {
        const std::string& last = chain.back();
        if (last == "Spring") {
            return filterByPrefix(buildSpringItems(), prefix);
        }
        if (last == "UnitScript" &&
            (chain.size() == 1 ||
             (chain.size() >= 2 && chain[chain.size() - 2] == "Spring"))) {
            return filterByPrefix(buildUnitScriptItems(), prefix);
        }
        if (last == "unitDef" || last == "UnitDef") {
            return filterByPrefix(buildUnitDefItems(), prefix);
        }
        if (last == "script") {
            return filterByPrefix(buildScriptCallinItems(), prefix);
        }
    }

    return filterByPrefix(buildGeneralItems(model), prefix);
}

} // namespace rme
