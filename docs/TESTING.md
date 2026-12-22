# Тестирование

Документ описывает стратегию тестирования, способы запуска тестов и процедуру интеграционной
проверки экспорта в Recoil Engine. Результаты проверок и известные ограничения фиксируются в
[VERIFICATION.md](VERIFICATION.md); в этом файле они намеренно не дублируются.

## 1. Уровни проверки

| Уровень | Что проверяется | Инструмент | Где |
| --- | --- | --- | --- |
| Модульные тесты ядра | `rme_core`: S3O парсер/писатель/импорт/экспорт, геометрия и трансформации, индивидуальные пивоты и групповые трансформации, дерево частей, `ToolManager`, коллизии, валидация, документ/undo, импортёры, материалы/атлас, анимации, оптимизация, `.rmodel`, Lua-экспорт, скриптовые генераторы и валидация, CLI-команды | GoogleTest (`rme_tests`) | `tests/*.cpp` |
| Тесты рендерера | `rme_renderer`: камера (орбита, FPS, пресеты, кадрирование), X-Ray box selection, Visible Only depth/ID растеризатор, Gizmo plane handles / drag math / vertex snap, математика snap | GoogleTest (`rme_renderer_tests`) | `tests/renderer/*.cpp` |
| Автоматические GUI-тесты | Qt-сценарии без дисплея (`QT_QPA_PLATFORM=offscreen`): переключение инструментов и sync GUI/Viewport, отмена drag, Box Select (Visible Only/X-Ray, Shift/Ctrl/Esc), Edit Pivot drag и undo, индивидуальные пивоты, multi-selection, Pivot presets, pivot marker hover/click, вращение со snap, FPS-навигация, импорт модели, текстурные панели, скриптовый UI | QtTest (`rme_gui_tests`) | `tests/gui/*.cpp` |
| CLI-тесты | Поведение `rmodel` (коды возврата, файлы, перезапись, JSON, `--help`) через запуск собранного бинарника | GoogleTest (`RME_CLI_BIN` или встроенный путь к цели `rmodel`) | `tests/cli_test.cpp` |
| Интеграция с Recoil Engine | Экспортированный S3O/пакет загружается `spring-headless`, нет ошибок парсера/Lua, юнит создаётся | Ручная процедура (автоматического теста в репозитории нет) | Раздел 4, [VERIFICATION.md](VERIFICATION.md) |
| GUI smoke | Запуск и основные сценарии GUI вручную на дисплее/через программный OpenGL | Ручная проверка | Раздел 5, [VERIFICATION.md](VERIFICATION.md) |
| Сборка и упаковка | Конфигурации CMake, сборка GUI/CLI/тестов, staging-упаковка | CMake/Ninja/ctest, `scripts/package-linux.sh` | [VERIFICATION.md](VERIFICATION.md), `packaging/README.md` |

`rme_gui_tests` собирается при наличии Qt6::Test (`find_package(Qt6 ... Test)`) и
`RME_BUILD_GUI=ON`, `RME_BUILD_TESTS=ON`; в CTest зарегистрирован с `QT_QPA_PLATFORM=offscreen`.
`rme_renderer_tests` собирается при `RME_BUILD_GUI=ON` и `RME_BUILD_TESTS=ON`. Тесты ядра и CLI
не требуют Qt/OpenGL/дисплея. Тестовая обвязка использует POSIX-API (`fork`/`poll`/`waitpid`),
поэтому на Windows `RME_BUILD_TESTS` по умолчанию имеет значение `OFF`: Windows-сборка собирает
GUI и CLI, а автоматические тесты выполняются в Linux.

## 2. Сборка и запуск GoogleTest

### 2.1 Конфигурация и сборка

```bash
cmake -S . -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DRME_BUILD_TESTS=ON \
    -DRME_BUILD_CLI=ON \
    -DRME_BUILD_GUI=ON
cmake --build build --parallel
```

Требуется пакет с CMake-конфигурацией `GTest` (`find_package(GTest CONFIG REQUIRED)`):
в Fedora — `gtest-devel`, в MSYS2 — `mingw-w64-x86_64-gtest` (если сборка тестов на Windows
включена вручную; по умолчанию она отключена).

Цель `rme_tests` создаётся, только если в `tests/` есть хотя бы один `.cpp`-файл (CMake использует
`file(GLOB ... tests/*.cpp tests/*.h)` без рекурсии; `tests/renderer` и `tests/gui` собираются в
отдельные цели `rme_renderer_tests` и `rme_gui_tests`). CMake передаёт тестам определения:

- `RME_TEST_DATA_DIR` — путь к `tests/data` (тестовые данные: например, `box.fbx`,
  `Spider_ascii.stl`, `Spider_binary.stl`, `tiny.jpg`);

Тесты регистрируются через `gtest_discover_tests` (таймаут обнаружения 30 с), поэтому каждый
`TEST`/`TEST_F` доступен как отдельный тест CTest.

### 2.2 Запуск через CTest

```bash
ctest --test-dir build --output-on-failure
```

Полезные варианты:

```bash
ctest --test-dir build --output-on-failure -j 4      # параллельно
ctest --test-dir build -R S3O --output-on-failure     # фильтр по именам тестов
ctest --test-dir build -N                            # список тестов без запуска
```

### 2.3 Прямой запуск `rme_tests`

Бинарник `rme_tests` находится в корне каталога сборки (`build/rme_tests` для Ninja
single-config; для многоконфигурационных генераторов — в подкаталоге конфигурации):

```bash
./build/rme_tests --gtest_list_tests
./build/rme_tests
./build/rme_tests --gtest_filter='S3O*'
./build/rme_tests --gtest_filter='CollisionVolumesTest.*'
./build/rme_renderer_tests
QT_QPA_PLATFORM=offscreen ./build/rme_gui_tests
```

`rme_gui_tests` можно запустить и на реальном X-дисплее: `DISPLAY=:0 QT_QPA_PLATFORM=xcb
./build/rme_gui_tests`.

### 2.4 CLI-тесты и переменная `RME_CLI_BIN`

Тесты CLI запускают отдельный процесс `rmodel`. Путь к бинарнику выбирается в таком порядке:

1. переменная окружения `RME_CLI_BIN` — если задана и указывает на исполняемый файл;
2. встроенный путь `RME_CLI_DEFAULT_PATH` — CMake передаёт его как `$<TARGET_FILE:rmodel>` при
   `RME_BUILD_CLI=ON` и `RME_BUILD_TESTS=ON`, то есть это собранный в этом дереве `rmodel`;
3. иначе тест помечается как пропущенный (`GTEST_SKIP`).

Таким образом, для обычной сборки в дереве `RME_CLI_BIN` не обязателен: тесты сами находят цель
`rmodel`. Переменная по-прежнему переопределяет встроенный путь, например для запуска против
другого бинарника:

```bash
RME_CLI_BIN="$PWD/build/rmodel" ./build/rme_tests --gtest_filter='*Cli*:*CLI*'
# или через ctest:
RME_CLI_BIN="$PWD/build/rmodel" ctest --test-dir build --output-on-failure
```

На Windows (MSYS2) при явном включении тестов встроенный путь указывал бы на собранный `rmodel.exe`.

### 2.5 Тестовые данные

`tests/data/` содержит небольшие фикстуры (`box.fbx`, `Spider_ascii.stl`, `Spider_binary.stl`,
`tiny.jpg`); происхождение и лицензии описаны в `tests/data/README.md`. Остальные тестовые
модели и текстуры (OBJ/MTL, glTF/GLB, DAE, TGA/BMP/DDS и т. п.) генерируются тестами в
памяти или во временных каталогах. Тесты не должны изменять файлы в `tests/data`.

## 3. Состав тестов

Актуальный перечень файлов и групп тестов приведён ниже; точное число записей CTest зависит от
окружения и наличия `Qt6::Test` и не фиксируется здесь (проверка — `ctest -N`):

| Файл | Группы тестов | Что покрывает |
| --- | --- | --- |
| `tests/TestUtils.h` | — | Общие вспомогательные функции тестов (временные каталоги/файлы, доступ к `tests/data`, запуск процессов) |
| `tests/s3o_test.cpp` | `S3OFormatTest`, `S3OImportTest`, `S3OExportTest` | Бинарный формат S3O: заголовок/части/вершины/индексы, magic/version/лимиты, stale offsets при нулевых счётчиках, strips/quads, ошибки парсера, импорт в модель, экспорт (запекание трансформаций, winding, нормали, несколько материалов, autoFit) |
| `tests/scene_transform_test.cpp` | `GeometryHelpersTest`, `SceneOpsTest`, `TransformOpsTest`, `ValidationTest`, `DocumentTest` | Геометрия/preorder/границы, операции дерева частей, трансформации/пивоты/зеркалирование, `validateModel`, снимковый undo/redo `Document` |
| `tests/pivot_transform_test.cpp` | `PivotTransformTest` | Индивидуальные Pivot-точки при повёрнутом/масштабированном родителе, сохранение геометрии и потомков, пресеты/Reset/Selected Vertex, collision offset, `restOriginLocal`, все режимы вращения multi-selection, move/scale, shear/atomic rollback |
| `tests/hierarchy_ops_test.cpp` | `HierarchyOpsTest` | `topLevelSelectedPieces`, атомарный `reparentPieces` с сохранением иерархии и мира, отказ дублирования в собственное поддерево, копирование `restOriginLocal` |
| `tests/tool_manager_test.cpp` | `ToolManagerTest` | Конечный автомат активного инструмента: матрица переходов, Edit Pivot ↔ предыдущий инструмент/Select/Esc, повторные переключения, слушатели |
| `tests/editor_integration_test.cpp` | `EditorIntegrationTest` | Сквозные сценарии tank-иерархии через `Document::modify` undo/redo: индивидуальные пивоты, вращение turret/barrel/wheels, multi-selection во всех режимах вращения, Pivot tools, reparent/duplicate/delete, roundtrip S3O/.rmodel |
| `tests/pivot_roundtrip_test.cpp` | `PivotRoundtripTest` | S3O export→import после правки Pivot (пивоты/иерархия/геометрия/дочерние offset), симуляция Recoil Lua-вращения, `.rmodel` `restOriginLocal`/`nextPieceId`, компенсация Position и warning для Rotation в LuaAnimation |
| `tests/collision_test.cpp` | `CollisionVolumesTest` | Автогенерация объёмов, fit/sanitize, wireframe, имена типов UnitDef, коды Lua, парсинг типов |
| `tests/animation_test.cpp` | `AnimationTest` | Каналы/ключи, сэмплирование, шаблоны, sanitize |
| `tests/materials_test.cpp` | `TextureTest`, `TextureAtlasTest` | Декодирование PNG/JPEG/TGA/BMP/DDS, создание/поиск ассетов, каналы/ресайз, оптимизация текстур, сборка атласа (включая `otherTexture` и откат при ошибке) |
| `tests/importers_test.cpp` | `ImportersTest` | Импорт OBJ+MTL, FBX, STL, S3O, glTF/GLB, DAE; опции импорта (масштаб, единицы, оси, инверсия, триангуляция, нормали, сварка, слияние, текстуры), диагностики |
| `tests/optimizer_test.cpp` | `OptimizerTest` | Сварка/очистка, слияние мешей, оптимизация/удаление текстур, `makeSimplifiedCopy` |
| `tests/project_test.cpp` | `ProjectIOTest` | `.rmodel` roundtrip и детерминированность, атомарное сохранение/загрузка, отклонение повреждённых ZIP/манифестов/версий, `RecoveryStore`, `RecentProjects` |
| `tests/export_test.cpp` | `LuaExportTest`, `PackageExporterTest` | UnitDef/коллизии/`Disabled`/цилиндры, экранирование Lua, экспорт S3O, полный пакет, защита существующих Lua и пути, флаги скриптов/текстур, диагностика отсутствующих текстур |
| `tests/cli_test.cpp` | `CliTest` | `rmodel`: help/version/коды возврата, convert/info/validate, optimize с LOD, batch, package и защита Lua-скриптов (через `RME_CLI_BIN` или встроенный путь к `rmodel`) |
| `tests/appearance_test.cpp` | `AppearanceTest` | Редакторские параметры внешнего вида частей (цвет, прозрачность, wireframe, исключение из экспорта), валидация, сохранение в S3O/.rmodel |
| `tests/model_centering_test.cpp` | `ModelCenteringTest` | Центрирование модели/частей, границы и трансформации, сохранение иерархии и анимаций |
| `tests/primitives_test.cpp` | `PrimitivesTest` | Генерация примитивов (куб, сфера, цилиндр, конус, плоскость, капсула и т. д.), их границы, трансформации и операции сцены |
| `tests/scripting_test.cpp` | `Scripting*` (`Types`, `ProjectIo`, `Syntax`, `UnitDef`, `UnitDefLua`, `Generators`, `UnitScript`, `Protection`, `Validator`, `GameProject`, `Completion`) | Скриптовое рабочее пространство: типы/отпечаток/пути, Lua-синтаксис, UnitDef-генератор и визуальный разбор/обновление, unit script, collision/animation/weapon/feature генераторы, защита ручного кода, валидатор, `.rmodel` roundtrip/старые проекты/ошибки, `GameProject` (layout/план/применение/бэкапы/загрузчики/коллизии), `LuaCompletion` |
| `tests/texture_conversion_test.cpp` | `TextureConversionTest`, `TgaExportIntegrationTest` | Конвертация форматов текстур и интеграция экспорта TGA |
| `tests/texture_editing_test.cpp` | `TextureEditingTest` | Редактирование текстур: каналы, ресайз, преобразования пикселей |
| `tests/texture_workflow_test.cpp` | `TextureWorkflowTest` | Сквозной workflow текстур: модель → экспорт S3O/пакета → `.rmodel` |
| `tests/renderer/box_select_visible_test.cpp` | `VisibleBoxSelectTest` | Visible Only depth/ID растеризатор: перекрытие, частичная видимость, hidden/marker, near-plane, ортопроекция, NaN/singular |
| `tests/renderer/box_select_xray_test.cpp` | `XRaySelectionTest`, `SceneEvalOverrideTest` | X-Ray box selection: точное треугольник↔rect пересечение с клиппингом, маркеры, hidden, singular/degenerate, перспектива/орто; мульти-`PoseOverrides` и приоритет Pivot-override |
| `tests/renderer/camera_fixed_view_test.cpp` | `CameraFixedViewTest` | Фиксированные ракурсы/пресеты камеры |
| `tests/renderer/camera_framing_test.cpp` | `CameraFramingTest` | Кадрирование по границам и сфере (`frameBounds`/`frameSphere`) |
| `tests/renderer/fps_camera_test.cpp` | `FpsCameraControllerTest`, `CameraRotateInPlaceTest` | FPS-камера: движение, ограничения pitch, вращение на месте |
| `tests/renderer/fps_input_test.cpp` | `FpsInputHandlerTest` | Обработка ввода в FPS-режиме |
| `tests/renderer/gizmo_interaction_test.cpp` | `GizmoInteractionPlaneTest`, `GizmoInteractionDragTest`, `GizmoInteractionVertexSnapTest`, `GizmoInteractionBasisTest`, `GizmoInteractionMappingTest` | Plane handles XY/XZ/YZ (проекция, hit-test), axis/plane drag math и snap, vertex snap, local/world basis |
| `tests/renderer/move_snap_test.cpp` | `MoveSnapTest` | Snap при перемещении (оси, плоскости, шаг сетки) |
| `tests/renderer/orientation_gizmo_test.cpp` | `OrientationGizmoTest` | Ориентация Gizmo и оси |
| `tests/renderer/projection_regression_test.cpp` | `ProjectionRegressionTest` | Регрессии перспективной и ортографической проекций |
| `tests/renderer/rotate_snap_test.cpp` | `RotateSnapTest` | Snap при вращении |
| `tests/renderer/selection_interaction_test.cpp` | `SelectionInteractionTest` | Взаимодействие выбора во вьюпорте |
| `tests/renderer/snap_targets_test.cpp` | `SnapTargetsTest` | Поиск и приоритет целей snap |
| `tests/gui/*.cpp` | `ToolSyncTest`, `ViewportInteractionTest`, `SelectionPivotTest`, `InputHandlerAuditTest`, `FeatureIntegrationTest`, `RotationSnapTest`, `FpsNavigationTest`, `ModelImportUiTest`, `TextureEditorTest`, `ScriptingUiTest`, `TextureLayoutTest`, `InterfaceImprovementsTest` | Автоматические QtTest-сценарии: переключения инструментов Edit Pivot → Select/Box Select/Move/Rotate/Scale/Esc/повторный Edit Pivot/переключение во время drag, multi-selection drag, индивидуальные пивоты, Box Select Visible Only/X-Ray/Shift/Ctrl/Esc, Pivot markers hover/click + SceneTree sync, все Pivot presets включая Selected Vertex/Reset/Copy/Paste; snap вращения, FPS-навигация, импорт модели, текстурные редактор/раскладка, скриптовый UI, общие улучшения интерфейса; регрессии аудита ввода: оконный Esc-shortcut при фокусе вне Viewport, отмена камерных drag, приоритет Ctrl+Click вершины над Gizmo, пропущенный release Box Select, модификаторы click-путей, сохранение collision target при Move↔Scale, double-click forwarding и guard F7 |
| `tests/data/*` | — | Фикстуры импорта (`box.fbx`, `Spider_ascii.stl`, `Spider_binary.stl`, `tiny.jpg`), описание в `tests/data/README.md` |

В скобках больше не приводятся числа тестов: фактическое число записей CTest зависит от окружения
(наличие `Qt6::Test`, фильтры `gtest_discover_tests`) и проверяется командой `ctest -N`.
Не используйте этот список как отчёт о прохождении.

## 4. Интеграция с Recoil Engine (ручная процедура)

Автоматического интеграционного теста с движком в репозитории нет: каталог `tests/integration/`
и скрипт запуска `spring-headless` отсутствуют. Используйте ручную процедуру:

1. Соберите `rmodel` и экспортируйте пакет:
   ```bash
   ./build/rmodel package tests/data/box.fbx build/engine-test/tank --name tank --side ARM
   ```
   (вместо `box.fbx` можно использовать любую тестовую модель; каталог и имя произвольны).
2. Подготовьте минимальный игровой мод (SDD-каталог) с `modinfo.lua`, содержащим таблицу с
   `name`, `shortname`, `version`, `game`, и скопируйте в него содержимое пакета:
   `units/<unit>.lua`, `scripts/<unit>.lua`, `scripts/generated/...`, `objects3d/<unit>.s3o`,
   `unittextures/*`, а также `LuaRules/main.lua` (gadget), если он нужен для спавна юнита.
3. Запустите `spring-headless` из отдельного рабочего каталога данных с тестовым скриптом
   (`input.txt`/`_script.txt`), который стартует игру и создаёт юнит (например, через
   `Spring.CreateUnit` в gadget или через стартовый сценарий). Совместимость сверялась с
   `spring-headless version 2026.11.11 (Headless)`.
4. Проверьте `infolog.txt`:
   - нет ошибок `S3OParser`/`content_error` по `objects3d/<unit>.s3o`;
   - нет ошибок загрузки Lua-скриптов (`unit_script.lua`, `scripts/<unit>.lua`,
     `units/<unit>.lua`);
   - юнит успешно создан (лог спавна/готовности игры).
5. Для проверки коллизий/анимаций при необходимости добавьте в gadget вызовы, запускающие
   `Play_<name>()` (для нециклических анимаций) или логирующие создание юнита; проверьте
   отсутствие Lua-ошибок.
6. Занесите команды, версию движка, модель, результат и путь к логу в
   [VERIFICATION.md](VERIFICATION.md), раздел 3.

## 5. GUI smoke (ручной сценарий)

Автоматический запуск GUI в headless-окружении не является частью `ctest`; для проверки
используется дисплей (X11/Wayland) или Xvfb с программным OpenGL (Mesa llvmpipe; требуется
OpenGL 3.3 Core). Рекомендуемый сценарий:

1. Запустить `recoil-model-editor`; убедиться, что открылось главное окно с вьюпортом и доками
   «Сцена», «Инспектор», «Коллизии», «Текстуры», «Анимации», «Скрипты», «Журнал и статистика»,
   статус-бар показывает режим/Gizmo/выделение.
2. «Файл → Импортировать модель» (`Ctrl+I`): импортировать тестовую модель, проверить опции
   диалога импорта, появление дерева частей и геометрии.
3. Камера: вращение (MMB), панорамирование (Shift+MMB / Alt+LMB), зум (колесо), свободный обзор
   (RMB), `W/A/S/D/Q/E`, `Home` (показать всё), `F` (фокус на выделении), пресеты ракурсов,
   переключение перспективной/ортогональной проекции.
4. Выделение частей (LMB, Ctrl/Shift), переключение инструментов `Q/W/E/R/T`
   (Select/Move/Rotate/Scale/Pivot), перетаскивание гизмо, отмена `Ctrl+Z` / повтор
   `Ctrl+Shift+Z`.
5. Панели: «Сцена» (добавление/удаление/дублирование/переименование/перетаскивание/
   объединение/разделение, видимость/блокировка), «Инспектор» (модель, трансформация, пивот,
   сетка, материалы, экспорт), «Коллизии» (авто-расчёт, гизмо, ручной Bounding Box), «Текстуры»
   (слоты S3O, предпросмотр, каналы, UV, атлас, материалы), «Анимации» (новая анимация, шаблон,
   ключи, воспроизведение), «Скрипты» (рабочее пространство, генераторы, визуальная форма UnitDef,
   редактор кода, экспорт в проект игры).
6. Режимы отображения (Solid/Wireframe/Textured/Textured+Wireframe/Collision/Normals/Team Color),
   опции «Показывать» (сетка, нормали, пивоты, коллизии, selection volume, bounding volumes,
   маркеры, каркас поверх), темы Dark/Light, «Сбросить расположение».
7. «Модель → Проверить модель» (`F7`), «Оптимизировать модель», «Создать упрощённый LOD».
8. «Файл → Сохранить проект» (`Ctrl+S`) / открыть `.rmodel`, проверить недавние проекты;
   автосохранение и восстановление (например, аварийное завершение при несохранённых правках и
   последующий запуск).
9. «Инспектор → Экспорт S3O…» и «Экспорт пакета Recoil…»: проверить диалог экспорта, отказ от
   перезаписи существующих Lua без подтверждения и успешный экспорт после подтверждения.

Результаты по пунктам заносятся в [VERIFICATION.md](VERIFICATION.md), раздел 2.

## 6. Непрерывная интеграция (CI)

В репозитории подготовлены три workflow (см. `.github/workflows/`):

- `build.yml` — полная сборка GUI+CLI+тестов и запуск CTest. На Linux используется контейнер
  `fedora:44` (Qt ≥ 6.5), матрица Release/Debug, `RME_CLI_BIN` указывает на собранный `rmodel`,
  проверяется наличие исполняемых файлов и загружаются артефакты. Отдельная задача Windows
  собирает GUI и CLI в MSYS2 MINGW64 (Ninja, `RME_BUILD_TESTS=OFF`) и проверяет
  `recoil-model-editor.exe`/`rmodel.exe`.
- `tests.yml` — headless-конфигурация без Qt (`RME_BUILD_GUI=OFF`) на Ubuntu: сборка ядра, CLI и
  тестов, запуск CTest с `RME_CLI_BIN` и проверка бинарника `rmodel`.
- `release.yml` — запускается только по тегу версии `vMAJOR.MINOR.PATCH`: собирает и проверяет
  Linux `tar.gz` (с обязательным CTest), собирает и проверяет Windows `zip`, создаёт
  `RecoilModelEditor-vX.Y.Z-SHA256SUMS.txt` и публикует GitHub Release с архивами и checksums
  (подробнее — `packaging/README.md`).

Workflow подготовлены статически и **не запускались** в этом репозитории; о фактическом
прохождении можно судить только по результатам запусков на GitHub. О любых расхождениях имён
пакетов/путей в CI следует сообщать в issue.

## 7. Результаты верификации

Фактические результаты (сборка, `ctest`, CLI, GUI smoke, интеграция с Recoil Engine, известные
проблемы) ведутся в отдельном документе: [VERIFICATION.md](VERIFICATION.md). Данный файл не
содержит утверждений о прохождении тестов.
