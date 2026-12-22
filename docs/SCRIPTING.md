# Скрипты, генераторы Lua и экспорт в проект игры

Документ описывает вкладку **«Скрипты»** (`src/app/ScriptsPanel.*`), генераторы `src/scripting/*`,
визуальный редактор UnitDef (`src/app/UnitVisualForm.*`), редактор кода (`src/app/LuaCodeEditor.*`),
защиту ручных правок, валидацию, сохранение в `.rmodel` и экспорт пакета в структуру проекта Recoil
(`src/scripting/GameProject.*`). Контракт формата `.rmodel` с примером JSON —
в [PROJECT_FORMAT.md](PROJECT_FORMAT.md), раздел 2.10; совместимость Lua/S3O с движком —
в [S3O_AND_RECOIL.md](S3O_AND_RECOIL.md).

## 1. Вкладка «Скрипты» и режимы работы

Вкладка находится в док-панели **«Скрипты»** (`rmeDockScripts`) и содержит:

- выбор категории генератора (`rmeScriptCategoryCombo`) — 7 категорий из `allScriptFileKinds()`
  (`src/scripting/ScriptTypes.h`): `unit_def`, `unit_script`, `weapon_defs`, `collision`,
  `animations`, `feature_defs`, `other`;
- кнопки «Создать файл», «Открыть файл», «Сгенерировать», «Сгенерировать всё», «Обновить из
  модели», «Сохранить», «Сохранить как», «Экспортировать в игру», «Сгенерировать юнита»,
  «Проверить конфигурацию»;
- выбор файла рабочего пространства (`rmeScriptFileCombo`), вкладки файлов и режимы **Code** /
  **Visual**;
- редактор Lua (`LuaCodeEditor`) и визуальную форму UnitDef (`UnitVisualForm`) в общем стеке;
- таблицу ролей деталей (`rmePieceRolesTable`: деталь, подсказка, роль);
- уведомление об устаревании (`rmeScriptStaleNotice`), если сгенерированные файлы отстали от модели;
- кнопку «Развернуть» (`rmeScriptExpandButton`): рабочее пространство скриптов занимает окно,
  остальные док-панели и панели инструментов временно скрываются; повторное нажатие/Esc возвращает
  сохранённую раскладку (`MainWindow::setScriptWorkspaceExpanded`).

При изменении модели состояние «устарел» вычисляется через `computeModelFingerprint` и
`scriptFileIsStale`/`hasStaleScriptFiles` (`src/scripting/ScriptTypes.cpp`): отпечаток учитывает
иерархию, пивоты/трансформации, меши/материалы/текстуры, коллизии, анимации, настройки экспорта,
`UnitConfig` и роли деталей, но **не** содержимое файлов скриптов и выбранные UI-элементы.

### 1.1 Редактор кода

`src/app/LuaCodeEditor.*` и `src/app/LuaHighlighter.*` предоставляют:

- подсветку синтаксиса Lua (строки, длинные строки/комментарии, числа, ключевые слова);
- нумерацию строк и сворачивание блоков (клик по желобу/`toggleFoldAtLine`);
- автодополнение (`buildLuaCompletions`, `src/scripting/LuaCompletion.*`): функции Recoil
  UnitScript/Spring API, параметры UnitDef, имена деталей текущей модели, `script.*` call-in;
- поиск/замену (Ctrl+F / Ctrl+H, `showFindPanel`, `findNext`, `replaceAll`);
- подсветку первой синтаксической ошибки (`parseLuaSyntax`), статус в строке состояния;
- масштабирование шрифта Ctrl+колесо (`setFontPointSizeClamped`), автоотступы, закрытие скобок,
  undo/redo; Ctrl+S отправляет `saveRequested()` и сохраняет буфер в проект.

Редактор не выполняет Lua-код: разбор и проверки статические.

## 2. Категории и генераторы

Все генераторы возвращают валидный Lua и не ссылаются на отсутствующие детали/ассеты. В начале
авто-генерируемых файлов/блоков используются маркеры защиты (см. раздел 4).

| Категория | Генератор | Назначение и основные поля |
| --- | --- | --- |
| `unit_def` | `generateUnitDefLua` (`src/exporters/LuaExport.*`) | `local unitDef = { ... }` и `return { <unit> = unitDef }`. Поля из `UnitConfig` (`model.scripting.unit`): `name`, `humanName`, `description`, `side`, `objectname`, `script`, `buildPic`, `category`, `health`, `metalCost`, `energyCost`, `buildTime`, `footprintX/Z`, `sightDistance`, `canMove`, `movementClass`, `speed`, `rSpeed`, `maxAcc`, `maxDec`, `turnRate`, `turnInPlace`, `canAttack`, `canGuard`, `canPatrol`, `builder`, `reclaimable`, `repairable`. Плюс плоские ключи коллизий `collisionVolume*`, `selectionVolume*`, `usePieceCollisionVolumes`, `usePieceSelectionVolumes`. Отключённые объёмы не пишутся строкой `"Disabled"` (движок трактовал бы её как Sphere): ключи опускаются с предупреждением. Сам режим (`UnitMode`) в UnitDef не пишется — ключей `mode`/`unitType` нет. |
| `unit_script` | `generateUnitScriptLua` (`src/scripting/UnitScriptGenerator.*`, `src/exporters/LuaAnimation.cpp`) | Объявляет каждую достижимую деталь `local piece_<имя> = piece("<имя>")` (1-based preorder), генерирует `Run_/Play_/Stop_`, `script.Create/Activate/Deactivate`, анимации и при `usePieceCollisionVolumes` — `SetupPieceCollisionVolumes()` с `Spring.SetUnitPieceCollisionVolumeData`. Комментарии и локальные переменные ролей только для существующих деталей. Опции `UnitScriptOptions`: `includeAnimations`, `includePieceCollision`, `declarePieces`, `includeRolesComment`. |
| `weapon_defs` | `generateWeaponDefsLua` (`src/scripting/WeaponDefGenerator.*`) | `return { ["<unit>_weapon"] = weaponDef }` с документированными полями `name`, `weaponType`, `range`, `reloadTime`, `damage`, `weaponVelocity`, `areaOfEffect` и др. Значения — редактируемые заглушки, производные от `UnitConfig`. |
| `collision` | `generateCollisionConfigLua` (`src/scripting/CollisionGenerator.*`) | `local pieceCollisionVolumes = { { index, name, enabled, type, axis, scales, offsets }, ... }` в preorder и плоская таблица UnitDef-ключей коллизий/выделения (`return collision`). Не содержит `"Disabled"`. |
| `animations` | `generateAnimationsConfigLua` (`src/scripting/AnimationGenerator.*`) | Отдельный Lua-скрипт только с объявлениями деталей, анимациями и call-in-ами, без per-piece коллизий. |
| `feature_defs` | `generateFeatureDefsLua` (`src/scripting/FeatureDefGenerator.*`) | `return { ["<unit>_feature"] = featureDef }` с `object`, `description`, `health`, `metal`, `energy`, `footprintX/Z`, `collisionVolume*`, `selectionVolume*`. Генерируется при наличии категории в рабочем пространстве или явном запросе. |
| `other` | `generateScriptContentForPath` (`src/scripting/ScriptGenerator.*`) | Безопасный шаблон пользовательского Lua-модуля. |

Режим юнита (`UnitMode`, `src/scripting/ScriptTypes.h`; помощники в `src/scripting/UnitModes.*`)
управляет видимостью полей в визуальной форме и фильтрует набор полей, который пишет
`generateUnitDefLua` (`unitModeVisibility`):

- `custom` (значение по умолчанию для старых проектов) сохраняет прежний полный набор полей и не
  меняет значения автоматически;
- `building` скрывает параметры движения (`movementClass`, `speed`, `rSpeed`, `maxAcc`, `maxDec`,
  `turnRate`, `turnInPlace`), значения по умолчанию делают здание неподвижным и отключают
  атаку/охрану/патруль/строительство;
- `combat_unit` показывает параметры движения, атаки/охраны/патруля и сводку оружия (только
  существующие WeaponDefs; режим не создаёт и не назначает оружие);
- `non_combat_unit` ограничивает возможности, по умолчанию отключает атаку и не создаёт WeaponDef;
- `builder` оставляет поддерживаемые флаги строительства/переработки/ремонта и параметры движения;
  `buildDistance`, `buildSpeed` и `workertime` не входят в `UnitConfig` и не генерируются;
- `aircraft`/`naval_unit` выводят только проверенные общие поля; специфические параметры полёта и
  воды не поддерживаются, генерация UnitDef сопровождается предупреждением.

`generateScriptContent`/`generateScriptContentForPath` (`src/scripting/ScriptGenerator.h`) создают
один файл; `generateAllScriptContents` всегда включает `UnitDef` и `UnitScript`, а остальные
категории — только когда есть данные или соответствующая категория уже присутствует в рабочем
пространстве (`WeaponDefs` — при `canAttack`/ролях, `Collision` — при включённых коллизиях,
`Animations` — при анимациях, `FeatureDefs` — только при наличии файла категории). `Other`
обновляется только для `autoGenerated`-файлов.

`LuaExportTest` в `tests/export_test.cpp` по-прежнему проверяет базовый UnitDef-контракт;
`tests/scripting_test.cpp` покрывает новые поля, маркеры, отключённые коллизии и остальные
генераторы.

## 3. Визуальная форма UnitDef и синхронизация с кодом

`src/app/UnitVisualForm.*` редактирует `UnitConfig` по группам: основная информация,
характеристики, передвижение, возможности; группа коллизий только отображает сводку модели
(`setModelCollisionSummary`). Выбор режима (`UnitMode`) управляет видимостью полей и безопасными
значениями по умолчанию (`unitModeVisibility`, `applyUnitModeDefaults`). Режимы: `building`,
`combat_unit`, `non_combat_unit`, `builder`, `aircraft`, `naval_unit`, `custom`; `custom` —
значение по умолчанию для старых проектов. `applyUnitModeDefaults` меняет только связанные с
режимом флаги (движение, атака, охрана, патруль, строительство, переработка, ремонт), сохраняя
идентичность, стоимость, `health` и остальные значения пользователя. У `aircraft`/`naval_unit`
специфические поля полёта/воды не поддерживаются и отложены; у `building` не поддерживается
`yardMap`.

- `parseUnitDefLuaForVisual(code, model)` (`src/scripting/UnitDefLua.h`) статически разбирает
  `local unitDef = { ... }` (или таблицу в `return { ... }`) и возвращает `ParsedUnitDef`
  (`safeToEdit`, `foundUnitDefTable`, `config`, `reason`, `diagnostics`). Вычисляемые значения
  (`health = getHealth()`), изменения таблицы после объявления, `setmetatable`/`rawset`,
  неоднозначные/отсутствующие таблицы, синтаксические ошибки → `safeToEdit = false`; форма
  блокируется, исходный код не меняется.
- `updateUnitDefLuaFields(code, config, model, outCode, diagnostics)` заменяет только управляемые
  скалярные/строковые/логические поля в существующем литерале таблицы, сохраняя комментарии,
  пользовательские поля, вложенные таблицы, функции внутри `unitDef` и код вне таблицы; при
  необходимости добавляет отсутствующие управляемые поля, но только если они видимы в выбранном
  режиме (`unitFieldVisibleForMode`); уже присутствующие скрытые поля не удаляются из исходника
  (они синхронизируются с текущими значениями конфигурации). Для
  пустого/пробельного кода генерирует новый отфильтрованный по режиму UnitDef. При небезопасном
  исходнике возвращает `false`, оставляет `outCode` равным исходнику и добавляет предупреждение.
- При смене режима у уже заполненной конфигурации (`unitModeChangeNeedsConfirmation`)
  предлагается применить настройки режима, оставить текущие значения или отменить изменение;
  повторный выбор того же режима значения не сбрасывает.
- В режиме Visual изменения формы сразу синхронизируются с буфером редактора (через
  `updateUnitDefLuaFields`) и сохраняются в `model.scripting.unit` при применении/сохранении.
  Переключение Code → Visual разбирает текущий буфер; при небезопасном коде показывается
  предупреждение и форма отключается.

## 4. Ручной код, маркеры, diff, резервные копии

`src/scripting/ScriptProtection.*`:

- Маркеры авто-блоков: `-- >>> RME AUTO-GENERATED BEGIN (<id>)` и
  `-- <<< RME AUTO-GENERATED END` (`kAutoBeginPrefix`, `kAutoEndMarker`). `wrapAutoBlock` /
  `makeAutoBlock` оборачивают сгенерированный фрагмент; `hasAutoGeneratedBlocks` проверяет наличие
  корректного блока.
- `mergeAutoGeneratedBlocks(existing, generated, blockId)` заменяет только авто-блоки с
  совпадающим `<id>` (новые блоки дописывает), сохраняя весь ручной код/комментарии/функции вне
  маркеров. Возвращает `success`, `hadMarkers`, `changed`, `updatedBlocks`, `error`. Если в
  существующем файле маркеров нет, `hadMarkers = false`, `content` — сгенерированный текст
  (вызывающий код должен запросить подтверждение). Некорректные/незакрытые/вложенные маркеры —
  безопасный отказ (`success = false`, исходный текст без изменений).
- `diffLines` (LCS) и `formatUnifiedDiff` формируют предпросмотр изменений для диалогов
  (`src/app/DiffDialog.*`). Перед перезаписью файла без безопасных маркеров/с ручными правками
  показывается diff и запрашивается подтверждение; старая версия сохраняется в
  `ScriptingState::backups` (до 32 записей, см. `appendBackup` в `ScriptsPanel.cpp`).
- Флаг `ScriptFile.excludedFromGeneration` исключает файл из «Сгенерировать»/«Обновить из
  модели»/«Сгенерировать всё»; при экспорте в игру такой файл записывается как есть, без
  перегенерации (с информационной диагностикой).
- `writeTextFileAtomic` создаёт родительские каталоги и пишет через временный файл с последующим
  rename (используется «Сохранить как» и резервными копиями).

## 5. Роли деталей: подсказки и явное назначение

Роль (`PieceRole`: `none`, `hull`, `turret`, `barrel`, `wheel`, `radar`, `track`, `effect_spawn`,
`fire_point`) хранится в `model.scripting.pieceRoles` по `PieceId`. `inferPieceRoleFromName`
(`src/scripting/ScriptTypes.cpp`) даёт только эвристическую подсказку по имени детали для колонки
«Подсказка» в таблице ролей; она **не записывается** в проект автоматически. Пользователь
назначает роль явно в таблице; только явно назначенные роли попадают в генераторы (комментарий
`-- Roles:` и локальные `role_*` в unit script) и в отпечаток модели. Роли для отсутствующих
деталей игнорируются генераторами; валидация выдаёт предупреждение о ссылке на отсутствующую
деталь.

## 6. Валидация (`ScriptValidator`)

`validateScriptConfiguration` и `validateLuaBuffer` (`src/scripting/ScriptValidator.h`) работают
только статически (код Lua никогда не исполняется, включая `os.exit()` и бесконечные циклы).
Диагностики файлов имеют вид `path:line: message` (строка 0, если позиция неприменима):

- синтаксис Lua (`parseLuaSyntax`, `src/scripting/LuaSyntax.*`): незакрытые строки/комментарии,
  блоки, скобки/таблицы, неожиданные токены; ошибки отсортированы по позиции и указывают строку
  открытия конструкции/обнаружения;
- ссылки `piece("...")`: имя должно существовать в модели (`scanPieceReferences`);
- дубликаты путей файлов рабочего пространства (включая различия регистром) и дубликаты
  определений (`return { name = ... }`) в файлах одной категории (UnitDef/WeaponDefs/FeatureDefs);
- поля UnitDef: диапазоны `health > 0`, `metalCost/energyCost >= 0`, `buildTime > 0`,
  `footprintX/Z >= 1`, неотрицательные `sightDistance/speed/rSpeed/maxAcc/maxDec/turnRate`,
  допустимые `collisionVolumeType`/`selectionVolumeType`, безопасные пути `script`/`objectname`,
  наличие указанного скрипта в рабочем пространстве или проекте игры;
- WeaponDef: известный `weaponType` (иначе предупреждение), `range >= 0`, `reloadTime > 0`,
  `weaponVelocity/areaOfEffect >= 0`; проверка ссылок `weapons` UnitDef по именам WeaponDefs;
- FeatureDef: `health/metal/energy >= 0`, `footprintX/Z >= 1`, типы объёмов;
- текстуры модели: `texture1/texture2` и ссылки материалов должны находить ассет в
  `model.textures` или (при заданном каталоге игры) в `unittextures/`/`textureDir`;
- `movementClass`: если в целевом каталоге игры найдены Lua-файлы movedefs (`*movedef*.lua` или
  `gamedata/*.lua` с `movedef`/`movementClass`, классы/ключи таблиц), отсутствующий класс —
  ошибка; если данных movedefs нет, проверка пропускается;
- параметры `UnitConfig` (положительные/неотрицательные значения, размеры footprint), роли на
  отсутствующих деталях, структурные проверки модели (`validateModel`).

Кнопка «Проверить конфигурацию» выводит диагностики в журнал/статус и открывает файл/строку первой
ошибки в редакторе.

## 7. Сохранение в `.rmodel`

Состояние скриптов хранится в `model.scripting` (`ScriptingState`, `src/scripting/ScriptTypes.h`)
и сериализуется в необязательный объект `model.scripting` манифеста `.rmodel`
(`src/project/ProjectIO.cpp`; полное описание — [PROJECT_FORMAT.md](PROJECT_FORMAT.md), 2.10):

- `initialized`, `unit` (все поля `UnitConfig`, включая строковый `mode`; конечность чисел
  проверяется, при чтении вызывается `sanitizeUnitConfig`, отсутствующий или неизвестный `mode`
  даёт `custom`);
- `pieceRoles` (`"<PieceId>": "<role key>"`);
- `files`: `path`, `kind`, `content`, `lastGeneratedContent`, `sourceFingerprint`,
  `excludedFromGeneration`, `autoGenerated`, `hasManualEdits`; `path` проверяется
  `normalizeScriptPath` (относительный, прямые слэши, без `..`, абсолютных путей и NUL);
- `backups`: `path`, `content`, `timestamp`;
- `generator`: `targetGameDirectory`, `targetRecoilVersion` (`"2026.11"`), `exportModel`,
  `exportTextures`, `exportScripts`, `createDirectories`, `backupOverwritten`,
  `updateOnlyAutoBlocks`;
- `selectedFile`, `selectedCategory`.

Если `ScriptingState` равна значению по умолчанию, поле `scripting` не пишется; старые проекты без
него читаются со значениями по умолчанию. `formatVersion` остаётся `1`. Неверные типы, NaN/Inf,
небезопасные пути и превышение лимитов (4096 файлов, 64 бэкапа, 64 MiB контента файлов, 32 MiB
бэкапов) отклоняются с ошибкой; сериализация детерминирована. `ScriptsPanel::flushPendingEdits`
вызывается перед сохранением/автосохранением/экспортом, чтобы открытые буферы попали в модель.

## 8. Экспорт в проект игры (`GameProject`)

`src/scripting/GameProject.h` реализует предпросмотр/применение плана без изменения файлов
загрузчиков игры:

- `detectGameProjectLayout` проверяет целевой каталог, повторно использует существующие каталоги
  без учёта регистра (`Units`, `Scripts`, `Weapons`, `Objects3d`, `UnitTextures`/`textureDir`,
  `features`), при отсутствии — стандартные имена Recoil. Файлы-загрузчики (`modinfo.lua`,
  `gamedata/**/*.lua`, `luarules/**/*.lua`) собираются в `loaderFiles` только для чтения;
  из литералов загрузчиков могут уточняться нестандартные каталоги. `looksLikeGameProject`
  выставляется по наличию канонических каталогов/`modinfo.lua`/`gamedata`/`luarules`.
- `mapCanonicalToGamePath` отображает `units/`, `scripts/`, `scripts/generated/`, `weapons/`,
  `features/`, `objects3d/`, `unittextures/` в обнаруженные каталоги (с сохранением регистра);
  прочие нормализованные пути остаются как есть.
- `buildUnitExportPlan` строит `UnitExportPlan`: S3O (`objects3d/<object>.s3o`), текстуры
  (`unittextures/...` или `textureDir`), файлы скриптов рабочего пространства и недостающие
  применимые категории (`categories`/`generateMissingScripts`). Учитываются `options.exportModel`,
  `exportTextures`, `exportScripts`, `scriptPaths`, `categories`; `FeatureDefs` не создаётся без
  файла категории/явного запроса, `Animations` — без анимаций/категории. Файлы с ручным кодом
  объединяются через `mergeAutoGeneratedBlocks` (ручной код вне маркеров сохраняется);
  `excludedFromGeneration` экспортируется как есть. Существующие файлы сравниваются (`exists`,
  `changed`, `oldText/newText`), `needsOverwriteConfirmation` выставляется при отличиях.
  Пути с `..`/абсолютные, коллизии исходящих путей и совпадение с `loaderFiles` — ошибки плана
  (`hasErrors`/`Result::failure`). При `createDirectories = false` и отсутствии нужных каталогов
  план завершается ошибкой.
- `formatUnitExportPlanPreview` выводит список файлов/статусы, каталоги, загрузчики, диагностику и
  unified diff для изменённых текстовых файлов.
- `applyUnitExportPlan` сначала проверяет все конфликты: без `overwriteExisting = true` при
  наличии изменяемых существующих файлов возвращает ошибку и **ничего не пишет**; при
  `createDirectories = false` и отсутствии каталогов также отказывает до записи. При успехе
  создаёт каталоги (если разрешено), пишет файлы атомарно, при `backupOverwritten` сохраняет
  старые версии перезаписываемых файлов в `<gameRoot>/.rme_backups/<timestamp>/...` и возвращает
  `filesWritten`, `backupFiles`, `directoriesCreated`. `loaderFiles` никогда не изменяются.

`UnitExportDialog` (`src/app/UnitExportDialog.*`) задаёт имя юнита/внутренний id, каталог проекта
игры, флажки модели/текстур/скриптов/каталогов/бэкапов и категории, показывает список файлов,
предупреждения и валидацию. Экспорт из вкладки «Скрипты»/меню использует тот же план; при
необходимости перезаписи показывает diff и запрашивает подтверждение.

## 9. Проверка

- Модульные тесты: `tests/scripting_test.cpp` (фильтр `Scripting*`) — типы/отпечаток/пути,
  `LuaSyntax`, UnitDef-генератор и визуальный разбор/обновление, unit script, collision/animation/
  weapon/feature генераторы, защита ручного кода, валидатор, `.rmodel` (roundtrip/старые проекты/
  ошибки), `GameProject` (layout/план/применение/бэкапы/загрузчики/коллизии), `LuaCompletion`.
- Старые контракты Lua-экспорта — `tests/export_test.cpp` (`LuaExportTest`);
  существующие тесты проекта — `tests/project_test.cpp`.
- Сборка и запуск: `cmake --build build --parallel`, `./build/rme_tests --gtest_filter='Scripting*'`,
  при наличии `luac` проверка синтаксиса выполняется `rme::test::expectLuaValid`.
