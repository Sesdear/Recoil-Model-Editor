# Совместимость и проверенные ограничения

Сводка технических фактов, проверенных по исходникам редактора и Recoil Engine. Подробные
таблицы и математика — в [S3O_AND_RECOIL.md](S3O_AND_RECOIL.md), [PROJECT_FORMAT.md](PROJECT_FORMAT.md)
и [ARCHITECTURE.md](ARCHITECTURE.md). Результаты проверок и известные ограничения фиксируются в
[VERIFICATION.md](VERIFICATION.md).

## Проверенные версии и источники

| Компонент | Версия / источник |
| --- | --- |
| Recoil Engine (бинарный, headless) | `spring-headless version 2026.11.11 (Headless)` |
| Исходники Recoil Engine | <https://github.com/beyond-all-reason/RecoilEngine>, `master`, коммит `84a7ad2d6dc1867f1b3df5d7acc4cde2a2c1eb6c` (2026-12-17): `rts/Rendering/Models/s3o.h`, `S3OParser.cpp`, `3DModel.cpp`, `SolidObjectDef.cpp`, `Sim/Misc/CollisionVolume.{h,cpp}`, `LuaSyncedCtrl.cpp`, `LuaUnitScript.cpp`, gadget `unit_script.lua`, `gamedata/unit_script_header.lua` |
| Документация Lua API Recoil | <https://recoilengine.org/> (версия на момент сверки): `UnitDef`, `Spring.SetUnitPieceCollisionVolumeData`, `Spring.SetUnitCollisionVolumeData`, `UnitScript` (`Move`, `Turn`, `Scale`, `WaitFor*`) |
| Редактор | `CMakeLists.txt` (версия проекта 0.1.0), исходники `src/`, `docs/` |
| Проверенная среда сборки | Fedora Linux 44, GCC 16.2.1, CMake 4.3, Ninja 1.13, Qt 6.11 (фактически проверенная конфигурация) |

## S3O: подтверждённая совместимость

- Заголовок 52 байта (`magic = "Spring unit\0"`, `version = 0`, `radius`, `height`, `mid`,
  `rootPiece`, `collisionData = 0`, `texture1/2`), часть 52 байта, вершина 32 байта, индекс 4 байта;
  little-endian.
- Секции с нулевым счётчиком не разыменовывают смещение (устаревшие смещения в чужих файлах
  игнорируются); writer редактора пишет для них `0`.
- Примитивы: `0` треугольники, `1` strips (скользящие окна по 3, окна с `-1` пропускаются,
  чередование намотки не применяется), `2` quads (`0,1,2` + `0,2,3`). Экспорт всегда пишет
  треугольники (`primitiveType = 0`).
- В S3O нет поворотов/масштабов частей: редактор запекает rotation/scale (включая предков,
  зеркалирование и отрицательный масштаб) в позиции, нормали и намотку; иерархия и rest-пивоты
  сохраняются через `offset`.
- `radius/height/mid`: при `autoFit` пересчитываются из геометрии (центр AABB, максимальное
  расстояние от центра, размер по Y); при `autoFit = false` используются сохранённые значения.
  Движок при `radius <= 0.01`/`height <= 0.01` использует собственные `CalcDrawRadius/Height`.
- S3O поддерживает один материал и максимум две текстуры (`texture1`, `texture2`). Материалы по
  частям не сохраняются; при нескольких материалах экспорт выдаёт предупреждение. Атлас объединяет
  материалы, переписывает UV и сохраняет исходные текстуры встроенными в `.rmodel`.
- PBR-материалы (normal map, roughness/metallic и т. п.) не являются нативными для S3O. В `.rmodel`
  сохраняется представимая структура `Material` (цвета, diffuse/specular/shininess/opacity,
  ссылки на текстуры), а не представимое в S3O отбрасывается с диагностиками; atlas сохраняет
  исходные текстуры.
- Скрытые части с геометрией экспортируются (в S3O нет флага видимости) с предупреждением.
  `marker`-части экспортируются как части без геометрии.
- Ручной Bounding Box (`manualBounds`/`boundsOverride`) хранится только в `.rmodel` и не пишется
  в S3O; он влияет на авто-генерацию коллизий.
- LOD-файлы сохраняются отдельно (`optimize --lod`, `makeSimplifiedCopy`, диалог оптимизации);
  автоматическая загрузка LOD в Recoil не заявляется.

## Recoil Lua: подтверждённые факты и ограничения

- UnitDef плоские ключи: `collisionVolumeType`, `collisionVolumeScales`, `collisionVolumeOffsets`,
  `usePieceCollisionVolumes`, `selectionVolumeType`, `selectionVolumeScales`,
  `selectionVolumeOffsets`, `usePieceSelectionVolumes`. В движке также есть вложенные таблицы
  `collisionVolume`/`selectionVolume` (они имеют приоритет), но редактор их не генерирует.
- Тип объёма в UnitDef: первый символ `E/e` Ellipsoid, `C/c` Cylinder, `B/b` Box, `S/s` Sphere;
  для Cylinder последний символ `X/Y/Z` — ось. Строка `"Disabled"` невалидна и трактуется движком
  как Sphere (fallback). `selectionVolumeType` при отсутствии наследует `collisionVolumeType`;
  отсутствующие `selectionVolumeScales/Offsets` наследуют `collisionVolumeScales/Offsets`.
- `usePieceCollisionVolumes` заставляет основную коллизию юнита уступать дереву частей
  (`DefaultToPieceTree`, `SetIgnoreHits`).
- `Spring.SetUnitPieceCollisionVolumeData(unitID, pieceIndex, enable, sx, sy, sz, ox, oy, oz
  [, volumeType [, primaryAxis]])`: `volumeType` `0` ellipsoid, `1` cylinder, `2` box, `3` sphere;
  `primaryAxis` `0` X, `1` Y, `2` Z; `pieceIndex` — 1-based preorder-индекс (корень = 1).
- `Spring.SetUnitPieceSelectionVolumeData` в Lua API Recoil не найден: **per-piece selection
  volumes не экспортируются**. Флаг `usePieceSelectionVolumes` записывается в UnitDef с
  предупреждением; движок использует свои selection-объёмы частей по умолчанию.
- Отключённая общая коллизия юнита не может быть выражена валидным типом UnitDef: ключи
  `collisionVolume*` опускаются + предупреждение (рекомендуется `usePieceCollisionVolumes` и
  отключение частей через Lua). Отключённый selection volume: ключи `selectionVolume*`
  опускаются + предупреждение (движок использует fallback).
- Масштабы UnitDef-объёмов < 1: движок клампит к 1 (все ≤ 1 — поведение по умолчанию); редактор
  предупреждает.
- Файлы `units/*.lua` должны возвращать карту `{ unitName = unitDef }`; поле `script` задаётся
  относительно `scripts/` (движок добавляет префикс `scripts/`); `objectname` — простое
  `<name>.s3o` (движок добавляет `objects3d/`).
- Unit script `scripts/<unit>.lua` загружается gadget'ом `unit_script.lua` с заголовком
  `unit_script_header.lua`; скрипт определяет `script.Create()`, `script.Activate()`,
  `script.Deactivate()`. Циклические анимации запускаются в `Create()`/`Activate()` и
  останавливаются в `Deactivate()`; нециклические доступны как `Play_<name>()`/`Stop_<name>()` и
  требуют игрового триггера (предупреждение). `UnitScript.Scale()` поддерживает только
  равномерный масштаб: для неравномерных ключей берётся X и выдаётся предупреждение.
- Пакетный экспорт **не перезаписывает существующие Lua-файлы** без явного подтверждения
  (`--force-scripts` в CLI или чекбокс в `ExportDialog`); `exportSettings.useExistingScripts = true`
  запрещает перезапись Lua даже при переданном флаге. Модель/текстуры требуют `--overwrite`.
- `texture2`/team color во вьюпорте — предпросмотр; соглашения каналов/второй текстуры S3O не
  проверяются движком жёстко и не навязываются редактором.

## Ограничения редактора и формата

- `.rmodel` — ZIP (store/deflate), `formatVersion = 1`, только ZIP32 (ZIP64 не поддерживается),
  лимиты описаны в [PROJECT_FORMAT.md](PROJECT_FORMAT.md); внешние текстуры встраиваются в архив,
  `originalPath` — только метаданные.
- Анимации из импортируемых форматов (FBX/glTF/DAE и т. д.) не импортируются; импортируются
  геометрия, иерархия, материалы и текстуры. Анимации создаются и редактируются в редакторе
  (ключи, шаблоны) и экспортируются в unit script.
- `rme_core` не зависит от Qt/OpenGL; GUI и CLI используют его совместно.
- Вьюпорт требует OpenGL 3.3 Core. Автоматические GUI-тесты в headless-среде могут быть
  ограничены (см. [TESTING.md](TESTING.md) и [VERIFICATION.md](VERIFICATION.md)).
- Данные о производительности/бенчмарках в документации не приводятся, так как не измерялись.
