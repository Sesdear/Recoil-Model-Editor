#pragma once

#include "scripting/ScriptTypes.h"

#include <string>
#include <vector>

namespace rme {

const char* unitModeKey(UnitMode mode);
const char* unitModeDisplayName(UnitMode mode);
const char* unitModeLabelRu(UnitMode mode);
const char* unitModeDescriptionRu(UnitMode mode);
const char* unitModeDescriptionEn(UnitMode mode);
const char* unitModeUnsupportedNoteRu(UnitMode mode);
bool parseUnitModeKey(const std::string& key, UnitMode& out);
std::vector<UnitMode> allUnitModes();

/// Which UnitDef fields are relevant for a mode in the visual editor and
/// generated UnitDef. Fields outside the visibility set stay in UnitConfig and
/// are never deleted from existing Lua source.
struct UnitModeVisibility {
    bool movementDetails = true; // movementClass, speed, rSpeed, maxAcc, maxDec, turnRate, turnInPlace
    bool canAttack = true;
    bool canGuard = true;
    bool canPatrol = true;
    bool builder = true;
    bool reclaimable = true;
    bool repairable = true;
    bool weapons = false;
};

UnitModeVisibility unitModeVisibility(UnitMode mode);

/// Applies only safe mode defaults to the supplied config, preserving user
/// identity/stat values. Custom mode changes only config.mode.
UnitConfig applyUnitModeDefaults(const UnitConfig& current, UnitMode mode);

/// True when the config contains user data beyond fresh UnitConfig defaults
/// (auto-derived identity fields are ignored).
bool unitConfigHasUserData(const UnitConfig& config);

/// True when changing from config.mode to targetMode should ask the user
/// whether to apply mode defaults, keep current values, or cancel.
bool unitModeChangeNeedsConfirmation(const UnitConfig& config, UnitMode targetMode);

} // namespace rme
