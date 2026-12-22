#include "scripting/UnitModes.h"

#include "scripting/UnitModes.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace rme {
namespace {

std::string normalizedModeKey(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        if (c == ' ' || c == '-') {
            out.push_back('_');
        } else if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

bool sameConfigValuesIgnoringMode(const UnitConfig& a, const UnitConfig& b) {
    return a.internalName == b.internalName && a.displayName == b.displayName &&
           a.description == b.description && a.modelName == b.modelName &&
           a.scriptName == b.scriptName && a.icon == b.icon && a.category == b.category &&
           a.health == b.health && a.metalCost == b.metalCost && a.energyCost == b.energyCost &&
           a.buildTime == b.buildTime && a.footprintX == b.footprintX &&
           a.footprintZ == b.footprintZ && a.sightDistance == b.sightDistance &&
           a.canMove == b.canMove && a.movementClass == b.movementClass && a.speed == b.speed &&
           a.rSpeed == b.rSpeed && a.maxAcc == b.maxAcc && a.maxDec == b.maxDec &&
           a.turnRate == b.turnRate && a.turnInPlace == b.turnInPlace &&
           a.canAttack == b.canAttack && a.canGuard == b.canGuard && a.canPatrol == b.canPatrol &&
           a.builder == b.builder && a.reclaimable == b.reclaimable && a.repairable == b.repairable;
}

} // namespace

const char* unitModeKey(UnitMode mode) {
    switch (mode) {
        case UnitMode::Building: return "building";
        case UnitMode::CombatUnit: return "combat_unit";
        case UnitMode::NonCombatUnit: return "non_combat_unit";
        case UnitMode::Builder: return "builder";
        case UnitMode::Aircraft: return "aircraft";
        case UnitMode::NavalUnit: return "naval_unit";
        case UnitMode::Custom: return "custom";
    }
    return "custom";
}

const char* unitModeDisplayName(UnitMode mode) {
    switch (mode) {
        case UnitMode::Building: return "Building";
        case UnitMode::CombatUnit: return "Combat Unit";
        case UnitMode::NonCombatUnit: return "Non-Combat Unit";
        case UnitMode::Builder: return "Builder";
        case UnitMode::Aircraft: return "Aircraft";
        case UnitMode::NavalUnit: return "Naval Unit";
        case UnitMode::Custom: return "Custom";
    }
    return "Custom";
}

const char* unitModeLabelRu(UnitMode mode) {
    switch (mode) {
        case UnitMode::Building: return "здание";
        case UnitMode::CombatUnit: return "боевая единица";
        case UnitMode::NonCombatUnit: return "небоевой юнит";
        case UnitMode::Builder: return "строитель / ремонтная единица";
        case UnitMode::Aircraft: return "летательный аппарат";
        case UnitMode::NavalUnit: return "морская единица";
        case UnitMode::Custom: return "пользовательский режим";
    }
    return "пользовательский режим";
}

const char* unitModeDescriptionRu(UnitMode mode) {
    switch (mode) {
        case UnitMode::Building:
            return "Неподвижное здание; движение и атака по умолчанию отключены.";
        case UnitMode::CombatUnit:
            return "Юнит с возможностью атаки; WeaponDef автоматически не создаётся.";
        case UnitMode::NonCombatUnit:
            return "Небоевой юнит без автоматического оружия; атака по умолчанию отключена.";
        case UnitMode::Builder:
            return "Строитель или ремонтная единица; доступны поддерживаемые флаги строительства и ремонта.";
        case UnitMode::Aircraft:
            return "Летательный аппарат; специфические поля полёта пока не поддерживаются.";
        case UnitMode::NavalUnit:
            return "Морская единица; специфические водные параметры пока не поддерживаются.";
        case UnitMode::Custom:
            return "Ручная настройка параметров без автоматического изменения значений.";
    }
    return "";
}

const char* unitModeDescriptionEn(UnitMode mode) {
    switch (mode) {
        case UnitMode::Building:
            return "Immobile building; movement and attack are disabled by default.";
        case UnitMode::CombatUnit:
            return "Unit with attack capability; no WeaponDef is created automatically.";
        case UnitMode::NonCombatUnit:
            return "Non-combat unit without automatic weapons; attack is disabled by default.";
        case UnitMode::Builder:
            return "Builder or repair unit; supported construction and repair flags are available.";
        case UnitMode::Aircraft:
            return "Aircraft; aircraft-specific flight fields are not supported yet.";
        case UnitMode::NavalUnit:
            return "Naval unit; naval-specific water fields are not supported yet.";
        case UnitMode::Custom:
            return "Manual configuration without automatic value changes.";
    }
    return "";
}

const char* unitModeUnsupportedNoteRu(UnitMode mode) {
    switch (mode) {
        case UnitMode::Building:
            return "yardMap не поддерживается текущим визуальным редактором и не генерируется.";
        case UnitMode::CombatUnit:
            return "Список оружия показывает существующие WeaponDefs; выбор режима не создаёт и не назначает оружие.";
        case UnitMode::NonCombatUnit:
            return "Отдельные поля разведки и транспорта в текущей модели не поддерживаются; доступны общие возможности.";
        case UnitMode::Builder:
            return "buildDistance, buildSpeed и workertime не входят в поддерживаемый UnitConfig и не генерируются.";
        case UnitMode::Aircraft:
            return "Специфические параметры Aircraft (canFly, высота, посадочные площадки) не поддерживаются и отложены.";
        case UnitMode::NavalUnit:
            return "Специфические параметры Naval Unit (floater, waterline, глубина воды) не поддерживаются и отложены.";
        case UnitMode::Custom:
            return "";
    }
    return "";
}

bool parseUnitModeKey(const std::string& key, UnitMode& out) {
    const std::string lower = normalizedModeKey(key);
    if (lower == "building") { out = UnitMode::Building; return true; }
    if (lower == "combat_unit" || lower == "combat" || lower == "combatunit") {
        out = UnitMode::CombatUnit;
        return true;
    }
    if (lower == "non_combat_unit" || lower == "noncombat_unit" || lower == "noncombat" ||
        lower == "non_combat") {
        out = UnitMode::NonCombatUnit;
        return true;
    }
    if (lower == "builder") { out = UnitMode::Builder; return true; }
    if (lower == "aircraft" || lower == "air") { out = UnitMode::Aircraft; return true; }
    if (lower == "naval_unit" || lower == "naval" || lower == "navalunit") {
        out = UnitMode::NavalUnit;
        return true;
    }
    if (lower == "custom" || lower.empty()) { out = UnitMode::Custom; return true; }
    return false;
}

std::vector<UnitMode> allUnitModes() {
    return {UnitMode::Building, UnitMode::CombatUnit, UnitMode::NonCombatUnit, UnitMode::Builder,
            UnitMode::Aircraft, UnitMode::NavalUnit, UnitMode::Custom};
}

UnitModeVisibility unitModeVisibility(UnitMode mode) {
    UnitModeVisibility visibility;
    switch (mode) {
        case UnitMode::Building:
            visibility.movementDetails = false;
            visibility.weapons = false;
            break;
        case UnitMode::CombatUnit:
            visibility.builder = false;
            visibility.weapons = true;
            break;
        case UnitMode::NonCombatUnit:
            visibility.canGuard = false;
            visibility.canPatrol = false;
            break;
        case UnitMode::Builder:
            visibility.canAttack = false;
            visibility.canGuard = false;
            visibility.canPatrol = false;
            break;
        case UnitMode::Aircraft:
        case UnitMode::NavalUnit:
            break;
        case UnitMode::Custom:
            break;
    }
    return visibility;
}

UnitConfig applyUnitModeDefaults(const UnitConfig& current, UnitMode mode) {
    UnitConfig result = current;
    result.mode = mode;
    switch (mode) {
        case UnitMode::Building:
            result.canMove = false;
            result.canAttack = false;
            result.canGuard = false;
            result.canPatrol = false;
            result.builder = false;
            break;
        case UnitMode::CombatUnit:
            result.canMove = true;
            result.canAttack = true;
            result.canGuard = true;
            result.canPatrol = true;
            result.builder = false;
            break;
        case UnitMode::NonCombatUnit:
            result.canMove = true;
            result.canAttack = false;
            result.canGuard = false;
            result.canPatrol = false;
            result.builder = false;
            break;
        case UnitMode::Builder:
            result.canMove = true;
            result.canAttack = false;
            result.canGuard = false;
            result.canPatrol = false;
            result.builder = true;
            result.reclaimable = true;
            result.repairable = true;
            break;
        case UnitMode::Aircraft:
        case UnitMode::NavalUnit:
            result.canMove = true;
            result.canAttack = false;
            result.canGuard = false;
            result.canPatrol = false;
            result.builder = false;
            break;
        case UnitMode::Custom:
            break;
    }
    return result;
}

bool unitConfigHasUserData(const UnitConfig& config) {
    const UnitConfig defaults;
    return !config.description.empty() || !config.icon.empty() || !config.category.empty() ||
           config.health != defaults.health || config.metalCost != defaults.metalCost ||
           config.energyCost != defaults.energyCost || config.buildTime != defaults.buildTime ||
           config.footprintX != defaults.footprintX || config.footprintZ != defaults.footprintZ ||
           config.sightDistance != defaults.sightDistance || config.canMove != defaults.canMove ||
           config.movementClass != defaults.movementClass || config.speed != defaults.speed ||
           config.rSpeed != defaults.rSpeed || config.maxAcc != defaults.maxAcc ||
           config.maxDec != defaults.maxDec || config.turnRate != defaults.turnRate ||
           config.turnInPlace != defaults.turnInPlace || config.canAttack != defaults.canAttack ||
           config.canGuard != defaults.canGuard || config.canPatrol != defaults.canPatrol ||
           config.builder != defaults.builder || config.reclaimable != defaults.reclaimable ||
           config.repairable != defaults.repairable;
}

bool unitModeChangeNeedsConfirmation(const UnitConfig& config, UnitMode targetMode) {
    if (config.mode == targetMode) return false;
    if (!unitConfigHasUserData(config)) return false;
    UnitConfig baseline = config;
    baseline.mode = targetMode;
    const UnitConfig applied = applyUnitModeDefaults(config, targetMode);
    return !sameConfigValuesIgnoringMode(applied, baseline);
}

} // namespace rme
