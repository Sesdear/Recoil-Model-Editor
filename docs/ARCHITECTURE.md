# Архитектура Recoil Model Editor

Документ описывает слои, цели сборки, ключевые структуры данных и потоки данных проекта.
Он опирается на фактический код `CMakeLists.txt` и каталогов `src/`, `tests/`, `resources/`.

## 1. Обзор

Recoil Model Editor — кроссплатформенное настольное приложение (C++20, Qt 6 Widgets + OpenGL 3.3
Core, Assimp, GLM, nlohmann-json, zlib, GoogleTest, CMake/Ninja) для создания, редактирования,
конвертации и подготовки моделей для Recoil Engine (Spring RTS), независимое от Blender.

Ключевой принцип — **чистое ядро без Qt/OpenGL**: вся работа с моделью, форматами, проектом,
коллизиями, анимациями, оптимизацией и экспортом живёт в статической библиотеке `rme_core`.
GUI и CLI — два независимых потребителя ядра:

```
                 +------------------------------------------+
                 |                rme_core                  |
                 |  core / scene / editor / formats/s3o /   |
                 |  importers / exporters / collision /     |
                 |  animation / materials / optimization /  |
                 |  project / scripting                     |
                 +---------------------+--------------------+
                          ^                         ^
                          |                         |
        +-----------------+--------+       +--------+-----------------+
        |       rme_renderer       |       |          rmodel          |
        | Camera, SceneEval,       |       |  CLI (Commands,          |
        | ViewportWidget (OpenGL)  |       |  OptionParser, Support)  |
        +-----------------+--------+       +--------------------------+
                          ^
                          |
        +-----------------+--------+
        |          rme_app         |
        | Qt Widgets (src/app,     |
        |  без main.cpp)           |
        +-----------------+--------+
                          ^
                          |
        +-----------------+--------+
        |   recoil-model-editor    |
        |        main.cpp          |
        +--------------------------+
```

`rme_core` не включает заголовков Qt или OpenGL и не линкуется с ними. CLI `rmodel` линкуется
только с `rme_core`; GUI-приложение `recoil-model-editor` линкуется с `rme_app`, который
использует `rme_renderer`, `rme_core` и Qt.

## 2. Цели сборки (CMake)

Корневой `CMakeLists.txt` (CMake ≥ 3.24, C++20 без расширений, `CMAKE_POSITION_INDEPENDENT_CODE ON`,
по умолчанию `Release`, если тип сборки не задан явно; `GLM_ENABLE_EXPERIMENTAL` и
`RME_VERSION="<project version>"` определяются для целей):

| Цель | Тип | Исходники | Зависимости | Примечания |
| --- | --- | --- | --- | --- |
| `rme_core` | STATIC | `src/core`, `src/scene`, `src/editor`, `src/formats/s3o`, `src/importers`, `src/exporters`, `src/collision`, `src/animation`, `src/materials`, `src/optimization`, `src/project`, `src/scripting` (`*.cpp`, GLOB_RECURSE CONFIGURE_DEPENDS) | PUBLIC: `glm::glm`; PRIVATE: `assimp::assimp`, `nlohmann_json::nlohmann_json`, `ZLIB::ZLIB` | Публичные include-пути — `src/`. Нет Qt/OpenGL |
| `rme_renderer` | STATIC | `src/renderer/*.cpp, *.h` | PUBLIC: `rme_core`, `Qt6::Widgets`, `Qt6::OpenGL`, `Qt6::OpenGLWidgets`, `OpenGL::GL` | Только при `RME_BUILD_GUI=ON`; `AUTOMOC/AUTOUIC/AUTORCC` |
| `rme_app` | STATIC | `src/app/*.cpp, *.h, *.ui` без `main.cpp` (GLOB_RECURSE CONFIGURE_DEPENDS) | PUBLIC: `rme_renderer`, `rme_core`, `Qt6::Widgets`, `Qt6::OpenGLWidgets`, `Qt6::Concurrent` | Только при `RME_BUILD_GUI=ON`; `AUTOMOC/AUTOUIC/AUTORCC`; содержит главное окно, панели и диалоги |
| `recoil-model-editor` | EXECUTABLE | `src/app/main.cpp` + `resources/resources.qrc` (если существует) | PRIVATE: `rme_app` | Только при `RME_BUILD_GUI=ON`; на Windows — `WIN32` (без консоли); устанавливается в `CMAKE_INSTALL_BINDIR` |
| `rmodel` | EXECUTABLE | `src/cli/*.cpp` | PRIVATE: `rme_core` | Только при `RME_BUILD_CLI=ON`; устанавливается в `bindir` |
| `rme_tests` | EXECUTABLE | `tests/*.cpp, tests/*.h` (GLOB, без рекурсии, если есть) | `rme_core`, `GTest::gtest`, `GTest::gtest_main` | Только при `RME_BUILD_TESTS=ON`; `gtest_discover_tests` (DISCOVERY_TIMEOUT 30); define `RME_TEST_DATA_DIR`; тестовая цель не устанавливается |
| `rme_renderer_tests` | EXECUTABLE | `tests/renderer/*.cpp, *.h` | `rme_renderer`, `rme_core`, `GTest::gtest`, `GTest::gtest_main` | Только при `RME_BUILD_GUI=ON` и `RME_BUILD_TESTS=ON`; `gtest_discover_tests` |
| `rme_gui_tests` | EXECUTABLE | `tests/gui/*.cpp, *.h` | `rme_app`, `rme_renderer`, `rme_core`, `Qt6::Widgets`, `Qt6::OpenGL`, `Qt6::OpenGLWidgets`, `Qt6::Test` | Только при наличии `Qt6::Test` (`Qt6Test_FOUND`) и `RME_BUILD_GUI=ON`/`RME_BUILD_TESTS=ON`; QtTest, CTest-запись `rme_gui_tests` с `QT_QPA_PLATFORM=offscreen` |

Опции CMake:

- `RME_BUILD_GUI` (по умолчанию `ON`) — требует Qt ≥ 6.5 (`Widgets`, `OpenGL`, `OpenGLWidgets`,
  `Concurrent`) и OpenGL.
- `RME_BUILD_CLI` (по умолчанию `ON`).
- `RME_BUILD_TESTS` (по умолчанию `ON` в Linux/macOS, `OFF` в Windows) — требует `GTest` (CONFIG); тестовая обвязка использует POSIX-API. Компонент `Qt6::Test`
  необязателен: при его наличии и `RME_BUILD_GUI=ON` дополнительно собирается `rme_gui_tests`.
- `RME_ENABLE_WARNINGS` (по умолчанию `ON`) — `-Wall -Wextra -Wpedantic` (или `/W4 /permissive- /utf-8`
  для MSVC; MSVC не проверялся).

Обязательные для всех конфигураций пакеты: `ZLIB`, `glm` (CONFIG), `nlohmann_json`
(CONFIG), `assimp` (CONFIG). Устанавливаются `recoil-model-editor`/`rmodel` в `bindir`, а
`README.md`, `README.ru.md`, `CONTRIBUTING.md`, `SECURITY.md` и `THIRD_PARTY_NOTICES.md` — в
`docdir` (если существуют); CPack в `CMakeLists.txt` не подключён — упаковка выполняется
скриптами из `scripts/` и `packaging/` (см. `packaging/README.md`).

## 3. Модули `rme_core`

| Каталог | Ключевые файлы | Назначение |
| --- | --- | --- |
| `src/core` | `Types.h`, `Result.h`, `Transform.*`, `Mesh.*`, `Model.*`, `CollisionVolume.h`, `Geometry.*`, `Validation.*` | Базовые типы (`Vec2/3/4`, `Quat`, `Mat3/4`, `PieceId`), `Result<T>`/`Status`/`Diagnostic`, `Transform` (TRS), `Mesh`/`Vertex`/`BoundingBox`, `Model`/`Piece`/`Material`/`S3OProperties`/`ExportSettings`, `CollisionVolume`, геометрия (матрицы, preorder, границы, нормали, auto-fit S3O, статистика), валидация |
| `src/scene` | `SceneOps.*`, `TransformOps.*`, `SceneInternal.h` | Операции над деревом частей (add/remove/duplicate/rename/reparent/merge/split, marker, visible/lock, атомарный `reparentPieces` и `topLevelSelectedPieces`), операции трансформаций (set/reset/apply, индивидуальные пивоты с компенсацией дочерних объектов и `restOriginLocal`, пресеты Geometry/Bounds/World/Parent, Selected Vertex, групповые move/rotate/scale с режимами Individual Origins/Median Point/Active Object/World Origin, mirror) |
| `src/editor` | `Document.*`, `ToolManager.*` | Редактируемый документ: модель + снимковая история undo/redo, `dirty`, `revision`, слушатели; Qt-независимый конечный автомат активного инструмента (`EditorTool`: Select, BoxSelect, Move, Rotate, Scale, EditPivot) — единый источник состояния для GUI, Viewport, горячих клавиш и Gizmos (повторный вызов Edit Pivot возвращает предыдущий инструмент, Esc — Select) |
| `src/formats/s3o` | `S3OFormat.*` | Строгий парсер/писатель S3O, преобразование S3O ↔ `Model`, триангуляция strips/quads, запекание трансформаций при экспорте |
| `src/importers` | `Importers.*` | Импорт OBJ+MTL, FBX, STL, S3O, glTF/GLB, DAE через Assimp и S3O-парсер; опции импорта; встраивание текстур; сварка/слияние |
| `src/exporters` | `ExportUtils.h`, `LuaExport.*`, `LuaAnimation.*`, `PackageExporter.*` | Имена/пути пакета, генерация UnitDef Lua, Lua-фрагмента коллизий, unit script (анимации + per-piece коллизии), экспорт S3O и полного пакета с preflight |
| `src/collision` | `CollisionVolumes.*` | Автогенерация объёмов по границам, fit, sanitize, wireframe, имена типов UnitDef, коды Lua API, парсинг имён |
| `src/animation` | `Animation.*` | Каналы Position/Rotation/Scale/Visibility, ключи, треки, сэмплирование, шаблоны, sanitize |
| `src/materials` | `Texture.*`, `TextureAtlas.*` | `TextureAsset`/`TextureImage`, декодирование PNG/JPEG/TGA/BMP (stb_image) и DDS (RGBA/RGB, DXT1/3/5), кодирование PNG, каналы/предпросмотры, ресайз, атлас (shelf packing), оптимизация текстур |
| `src/optimization` | `Optimizer.*` | Сварка вершин, удаление вырожденных/неиспользуемых, reorder (FIFO vertex cache), слияние совместимых мешей, оптимизация/удаление текстур, QEM-упрощение (`makeSimplifiedCopy`) |
| `src/project` | `ZipArchive.*`, `ProjectIO.*` | Детерминированный ZIP (store/deflate, защита от ZIP-атак), `.rmodel` (manifest + ассеты), автосохранение/восстановление, список недавних проектов |
| `src/scripting` | `ScriptTypes.*`, `UnitModes.*`, `ScriptGenerator.*`, `UnitScriptGenerator.*`, `UnitDefLua.*`, `LuaSyntax.*`, `LuaCompletion.*`, `ScriptProtection.*`, `ScriptValidator.*`, `GameProject.*`, `AnimationGenerator.*`, `CollisionGenerator.*`, `WeaponDefGenerator.*`, `FeatureDefGenerator.*` | Состояние скриптового рабочего пространства (`ScriptingState`: `UnitConfig`, роли деталей, файлы, бэкапы, настройки генератора), режимы UnitDef (`UnitMode`: видимость полей и безопасные значения по умолчанию), генераторы Lua для UnitDef/unit script/коллизий/анимаций/weapon и feature defs, статический разбор и автодополнение Lua, защита ручного кода маркерами и diff, валидация, план экспорта в проект игры |

## 4. GUI: `rme_renderer` и `src/app`

### 4.1 `rme_renderer`

- `Camera.h/.cpp` — орбитальная/свободная камера (сферические координаты вокруг `target`: `yaw`
  вокруг +Y, `pitch` к зениту; `yaw=0, pitch=0` — камера на +Z смотрит вдоль −Z, Front view;
  `yaw=90°` — на +X, Right). Поддерживает перспективную (вертикальный FOV 45° по умолчанию) и
  ортографическую проекцию, `orbit`, `freeLook`, `pan`, `zoomByFactor`, `zoomSteps`, `fly`,
  `frameSphere`, `frameBounds`, естественный ракурс 3/4, `rayThroughPixel`, `project`.
  Также содержит пересечения луча с плоскостью и прямой.
- `SceneEval.h/.cpp` — вычисление эффективных трансформаций и видимости частей с учётом
  анимационной позы и временных `PoseOverrides` (перетаскивание гизмо без изменения модели),
  матрицы и normal-матрицы, границы, CPU-пикинг (Möller–Trumbore, двусторонний, плюс
  screen-space маркеры в радиусе 10 px).
- `ViewportWidget.h/.cpp` — `QOpenGLWidget` (OpenGL 3.3 Core). Не владеет моделью и не мутирует её:
  получает `const Model*`, `const AnimationPose*`, выбранные/активные части; сообщает о действиях
  сигналами (`pieceClicked`, `transformDragFinished`, `pivotDragFinished`, `collisionDragFinished`,
  `cameraChanged` и промежуточные `*Updated`). Активный инструмент берётся из `ToolManager`
  (`EditorTool`: Select, BoxSelect, Move, Rotate, Scale, EditPivot). Режимы: `RenderMode` (Solid,
  Wireframe, Textured, TexturedWireframe, Collision, Normals, TeamColor),
  `PivotDisplayMode` (SelectedOnly, All, Hidden), `ViewPreset` (Top, Bottom, Front, Back, Left,
  Right), `CollisionEditTarget` (None, UnitCollision, SelectionVolume, PieceCollision),
  `ViewportOptions` (сетка, оси, нормали, режим отображения пивотов, коллизии, selection volume,
  bounding volumes, wireframe overlay, пустые маркеры, grid snap/шаг, vertex snap,
  Visible Only/X-Ray, ambient/diffuse/направление света, team color, тёмный фон).
  Дополнительно: `SceneEval` поддерживает мульти-`PoseOverrides` (карты трансформаций/пивотов),
  CPU box selection (`XRaySelection.*` — проекция треугольников с клиппингом;
  `VisibleOnlySelection.*` — программный depth/ID-растеризатор), помощники Gizmo/plane
  handles/vertex snap (`GizmoInteraction.*`), Pivot-маркеры с hover-подписью и кликом-выбором,
  Edit Pivot Gizmo (оси + плоскости XY/XZ/YZ, локальные/глобальные оси), мультивыделение и
  групповые трансформации.

### 4.2 `src/app`

Каталог `src/app` собирается в статическую библиотеку `rme_app` (все файлы, кроме `main.cpp`);
исполняемый файл `recoil-model-editor` содержит только `main.cpp` и линкуется с `rme_app`.

- `main.cpp` — точка входа Qt-приложения (`QApplication`), создание `MainWindow`.
- `MainWindow.h/.cpp` — оболочка приложения: владеет `EditorContext`, вьюпортом, доками
  (Scene Tree, Inspector, Collision, Textures, Animation, Log, Scripts), меню, тулбаром,
  статус-баром; проектный workflow (New/Open/Import/Save/Save As, Export S3O/Package, Recent,
  автосохранение и восстановление, проверка несохранённых изменений), запуск длительных операций
  в фоновых потоках и фоновое автосохранение; темы Dark/Light; сохранение геометрии/состояния
  окна.
- `EditorContext.h/.cpp` — общее состояние панелей: владеет `Document`, хранит выбор
  (`selection_`, активная часть), связывает вьюпорт и документ; `commit(label, fn)` выполняет
  изменение через `Document::modify` и обновляет вьюпорт; `undo`/`redo`; непостоянная
  анимационная поза предпросмотра; сигналы `modelChanged`, `selectionChanged`, `statusMessage`.
  Обрабатывает сигналы вьюпорта: клик по части (Ctrl — toggle, Shift — additive), завершение
  перетаскивания трансформации/пивота/коллизии → `commit` в документ.
- `WorkspaceManager.h/.cpp` — профили раскладки доков (встроенные и пользовательские),
  регистрация доков, блокировка/сброс раскладки.
- Панели (`QWidget`): `SceneTreePanel` (иерархия модели), `InspectorPanel` (свойства части/
  трансформации/пивот/экспорт), `CollisionPanel` (общая коллизия, selection, коллизия части,
  Bounding Volumes и параметры S3O, авто-расчёт, gizmo-редактирование), `TexturePanel` (текстуры,
  материалы, UV, каналы, атлас; вместе с `TextureSlotEditor`, `TexturePreviewWidget`,
  `TextureExportOptionsWidget`, `UvPreviewWidget`), `AnimationPanel` (анимации, таймлайн, ключи,
  шаблоны, предпросмотр), `LogPanel` (статистика модели + цветной журнал), `ScriptsPanel`
  (рабочее пространство скриптов, генераторы, визуальная форма UnitDef, встроенный редактор Lua),
  `VisualEditorPanel` (отдельная визуальная форма UnitDef) и `VisualEditorWindow` (вынос
  редактора в отдельное окно), `CollapsibleSection` (сворачиваемые группы настроек).
- Редактор кода: `LuaCodeEditor` (нумерация строк, сворачивание, поиск/замена, undo/redo) и
  `LuaHighlighter` (подсветка синтаксиса Lua).
- Диалоги: `ImportDialog` (опции импорта), `ExportDialog` (настройки пакета, скан существующих Lua
  и явное подтверждение перезаписи), `OptimizeDialog` (опции оптимизации и LOD),
  `UnitExportDialog` (экспорт в проект игры), `CreateTextureDialog`, `DiffDialog` (просмотр
  изменений перед перезаписью скриптов), `SettingsDialog` (настройки редактора).
- Вспомогательные компоненты: `UnitVisualForm` (форма `UnitConfig`), `ToolboxMenu`,
  `EditorSettings` (шаги snap, параметры камеры), `Theme.h/.cpp` — светлая/тёмная темы
  (Fusion + palette + stylesheet), `ThemeColors`.

## 5. CLI

`src/cli`:

- `main.cpp` — диспетчер команд (`convert`, `package`, `info`, `validate`, `optimize`, `batch`,
  `--help`/`help`, `--version`), перехват исключений, коды возврата.
- `Commands.cpp` — реализация команд, справка, отчёты и JSON-вывод.
- `OptionParser.*` — разбор длинных/коротких опций, `--`, опциональных числовых значений.
- `CliSupport.*` — загрузка моделей (rmodel/S3O/Assimp), сохранение, пакетный экспорт, утилиты
  форматирования, JSON-writer.
- `rmodel` не зависит от Qt; все форматы и проверки используют `rme_core` (см. [CLI.md](CLI.md)).

## 6. Модель данных

### 6.1 Основные структуры (`src/core`)

```
Model
 ├─ name, sourceFormat
 ├─ pieces: vector<Piece>            // всегда содержит корень id = 1 (kRootPieceId)
 │    ├─ id, name, parent, children[]
 │    ├─ transform: Transform        // position, rotation(quat), scale — локально от родителя
 │    ├─ mesh: Mesh                  // vertices + indices (triangle list), локально от пивота
 │    ├─ material: int               // индекс в materials или -1
 │    ├─ collision: CollisionVolume  // per-piece объём (Disabled = нет)
 │    ├─ visible, locked, marker
 │    └─ ...
 ├─ nextPieceId
 ├─ materials: vector<Material>      // name, colorTexture, otherTexture, diffuse, specular, shininess, opacity
 ├─ textures: vector<TextureAsset>   // name, originalPath, format, data(encoded bytes), width, height
 ├─ texture1, texture2               // строки-ссылки S3O
 ├─ s3o: S3OProperties               // radius, height, mid, autoFit, manualBounds, boundsOverride
 ├─ unitCollision, selectionCollision: CollisionVolume
 ├─ usePieceCollisionVolumes, usePieceSelectionVolumes: bool
 ├─ animations: vector<Animation>
 ├─ exportSettings: ExportSettings
 └─ scripting: ScriptingState        // UnitConfig, роли деталей, файлы скриптов, генератор
```

- `Transform` (`src/core/Transform.h`): `position` (Vec3), `rotation` (кватернион `w,x,y,z`,
  по умолчанию identity), `scale` (Vec3, по умолчанию `1,1,1`). Матрица: `T * R * S`.
  Есть `decomposeTransform`, `toEulerDegrees`/`fromEulerDegrees`, проверки конечности/identity.
- `Mesh`: `Vertex { position, normal, uv }`, `indices` — список треугольников (`uint32`).
  `BoundingBox` — AABB (`min`, `max`, `valid`, `center`, `size`, `radiusFrom`).
- `PieceId`: `uint32_t`; `kInvalidPiece = 0`, `kRootPieceId = 1`; id выдаются `nextPieceId++`.
  `marker == true` — пустая часть-маркер (меш должен быть пуст); такие части участвуют в
  иерархии/анимациях/скриптах, но не рисуются как геометрия.
- `Material`: имя, ссылки на первичную/вторую текстуру (логические имена), diffuse/specular/
  shininess/opacity. Материалы и текстуры могут быть множественными в `.rmodel`; S3O-экспорт
  сводит их к одному материалу/двум текстурам с предупреждением (или через атлас).
- `TextureAsset`: логическое имя, `originalPath` (метаданные), `format`, закодированные байты
  `data` (встраиваются в `.rmodel` как есть), `width`/`height`. Декодирование — PNG/JPEG/TGA/BMP
  (stb_image) и DDS (несжатый RGBA/RGB, DXT1/DXT3/DXT5); кодирование результатов (атлас,
  оптимизация, ресайз) — PNG.
- `CollisionVolume` (`src/core/CollisionVolume.h`): `type` (`Disabled=-1, Ellipsoid=0, Cylinder=1,
  Box=2, Sphere=3` — совпадает с `COLVOL_TYPE_*` Recoil), `axis` (`X=0, Y=1, Z=2`), `scales`
  (полные размеры), `offsets`. Числа соответствуют константам Recoil; строки UnitDef
  (`Box/Sphere/Ellipsoid/CylinderX/Y/Z`) формируются в `collision/CollisionVolumes.*` и
  `LuaExport.cpp`.
- `Animation` (`src/animation/Animation.h`): `name`, `duration` (секунды), `loop`, `tracks`.
  `AnimationTrack { piece, channel: Position|Rotation|Scale|Visibility, keyframes }`;
  `Keyframe { time (сек), value: Vec3 }`: Position — аддитивная дельта, Rotation — эйлеровы градусы
  (аддитивно), Scale — множитель, Visibility — `x > 0.5`. `AnimationPose` — сэмплированные дельты
  по частям (не сохраняется в модели; используется вьюпортом для предпросмотра). Шаблоны:
  `TurretRotation`, `WheelSpin`, `PropellerSpin`, `DoorOpen`, `DeployLegs`, `RadarRotation`,
  `Recoil`, `TrackMotion`.
- `S3OProperties`: `radius`, `height`, `mid`, `autoFit`, `manualBounds`, `boundsOverride`
  (ручной Bounding Box — только в `.rmodel`, не в S3O).
- `ExportSettings`: `fullPackage`, `outputDirectory`, `unitName`, `side`, `objectName`,
  `scriptName`, `modelRelativePath`, `textureDir`, `unitDefRelativePath`, `scriptRelativePath`,
  `collisionLuaRelativePath`, `exportCollisionLua`, `exportAnimationLua`, `exportTextures`,
  `useExistingScripts`.
- `ScriptingState` (`src/scripting/ScriptTypes.h`): `initialized`, `unit` (`UnitConfig`), `pieceRoles`
  (`map<PieceId, PieceRole>`), `files` (`ScriptFile`), `backups`, `generator` (`GeneratorSettings`),
  `selectedFile`, `selectedCategory`. Сериализуется в необязательный объект `model.scripting`
  манифеста `.rmodel` (см. [SCRIPTING.md](SCRIPTING.md) и [PROJECT_FORMAT.md](PROJECT_FORMAT.md)).
- `Result<T>`/`Status` + `Diagnostic { severity: Info|Warning|Error, message }` — единый способ
  возврата значения/ошибок и предупреждений без исключений наружу (исключения перехватываются на
  границах API и превращаются в `Diagnostic::error`).

### 6.2 Документ (`src/editor/Document.h`)

`Document` — GUI-независимый редактируемый документ:

- владеет `Model`, историей undo/redo (стек снимков `Model`), `projectPath`, флагом `dirty`,
  монотонным `revision` и списком слушателей;
- `modify(label, fn)` копирует модель до изменения, вызывает `fn(model_)`; если `fn` вернул `false`
  или бросил исключение — модель восстанавливается, запись в историю не добавляется. При успехе
  снимок «до» кладётся в undo-стек (redo очищается), `revision++`, `dirty = true`, слушатели
  уведомляются. Так любое изменение модели становится атомарным и отменяемым;
- `load(model, projectPath)` заменяет модель и очищает историю (New/Open); `replaceModel(model,
  label)` заменяет состояние как одно отменяемое изменение (импорт, оптимизация);
- `undo()`/`redo()` переставляют снимки, возвращают `undoLabel()`/`redoLabel()`, `canUndo/canRedo`;
  `markSaved()`, `markDirty()`, `setProjectPath()`; `addListener/removeListener`;
- снимковая модель проста и надёжна, но требует памяти пропорционально размеру модели на каждое
  изменение; ограничения глубины истории в коде нет.

## 7. Координаты, пивоты и индексация частей

- **Система координат:** Y вверх, правая (right-handed), положительный обход треугольников — CCW
  при взгляде снаружи; +Z — вперёд. Камера по умолчанию — 3/4 спереди-справа (`yaw = 0.6`,
  `pitch = 0.42`), Front view смотрит вдоль −Z.
- **Локальные оси и матрицы:** `localMatrix(piece) = T(position) * R(rotation) * S(scale)`.
  Мировая матрица части — произведение локальных матриц от корня до неё:
  `world = local(root) * local(child) * ...`. Пивот части — её начало координат, то есть
  `Vec3(world[3])`; вершины меша хранятся относительно пивота.
- **Иерархия и preorder:** дети хранятся в `Piece::children` в порядке пользователя. DFS preorder
  (корень → дети в прямом порядке, стек с обратным добавлением) задаёт `preorderPieces()` и
  `pieceLuaIndex()` (1-based; 0 — часть недостижима от корня). Этот же порядок использует Recoil
  (`S3DModel::FlattenPieceTree`), поэтому Lua-индексы частей в `Move/Turn/Scale` и
  `Spring.SetUnitPieceCollisionVolumeData` — 1-based preorder-индекс, корень = 1.
- **Пивоты при редактировании:** изменение `position` перемещает часть вместе с потомками;
  вращение/масштаб применяются вокруг пивота. `setWorldPivotKeepGeometry`/`movePivotKeepGeometry`
  меняют мировой пивот, пересчитывая локальные координаты вершин/потомков так, чтобы геометрия
  визуально осталась на месте; `applyPivotPreset` поддерживает `BoundsCenter`, `ParentOrigin`,
  `WorldOrigin`. `applyPieceTransform` запекает локальные rotation/scale в меш части и сбрасывает
  их, сохраняя визуальный результат всего поддерева. `mirrorPieceGeometry` отражает геометрию
  относительно локального пивота по выбранной оси (позиции/нормали меняют знак, намотка
  инвертируется). Заблокированные части (`locked`) отклоняют операции трансформации/удаления.
- **Запекание при экспорте S3O:** S3O хранит только `offset` (перенос от родителя), поэтому
  экспорт вычисляет `world(piece)` и `pivot = Vec3(world[3])`, пишет `offset = pivot -
  parentPivot` (для корня `pivot`), а вершины — `world * v - pivot`; нормали преобразуются
  обратной транспонированной матрицей; при отрицательном определителе `world` намотка каждого
  треугольника меняется на `(a, c, b)`. В результате вращение/масштаб всех уровней иерархии
  запекаются в геометрию и нормали, а rest-пивоты и иерархия сохраняются. Подробнее —
  [S3O_AND_RECOIL.md](S3O_AND_RECOIL.md), раздел 2.

## 8. Потоки данных

### 8.1 Импорт

```
файл (.obj/.fbx/.stl/.s3o/.gltf/.glb/.dae)
   │
   ├─ .s3o ──► s3o::importFile ──► S3OFile ──► convertPieceToModel ──┐
   │                                                                 │
   └─ иначе ─► Assimp::Importer::ReadFile (опц. aiProcess_Triangulate)│
               └─► buildModelFromScene:                             │
                   ├─ обход узлов сцены → Piece-иерархия (TRS)      │
                   ├─ извлечение мешей/материалов                   │
                   ├─ TextureStore: разрешение/встраивание текстур  │
                   └─ опции: scale/unit, axis, invert*,            │
                      recomputeNormals, weld, mergePieces           │
                                                                     ▼
                                       postProcessS3OImport / buildModelFromScene
                                       (применение опций импорта, материалов, диагностик)
                                                                     ▼
                                                Result<Model> + Diagnostics (Importers.h)
```

Опции импорта (`ImportOptions`): `scale`, `unit` (`ModelUnits`, `Meters`, `Centimeters`,
`Millimeters`, `Inches`, `Feet`), `axisConversion` (`None`, `ZUpToYUp`, `YUpToZUp`), `invertX/Y/Z`,
`triangulate`, `recomputeNormals`, `weldVertices`, `mergePieces`, `loadTextures`. Диагностики
включают: отсутствие нормалей/UV/материалов, несколько материалов/текстур (S3O вмещает один
материал и две текстуры), STL без материалов и слияние треугольников в одну часть, отброшенные
точки/линии, отрицательный определитель (зеркалирование), ошибки декодирования текстур и т. п.
Анимации из исходных форматов не импортируются: импортёр создаёт геометрию, иерархию,
материалы и текстуры (анимации создаются в редакторе).

### 8.2 Редактирование и undo/redo

```
UI-событие (панель, гизмо вьюпорта, действие меню)
   │
   ▼
EditorContext::commit(label, fn)  ──►  Document::modify(label, fn)
   │                                      ├─ before = model_ (снимок)
   │                                      ├─ fn(model_) → false/throw ⇒ откат
   │                                      ├─ pushUndo(before, label); redo.clear()
   │                                      ├─ revision++, dirty = true
   │                                      └─ notify() → EditorContext::onDocumentChanged
   │                                                                 │
   │                                        pruneSelection, viewport.setModel(&model),
   │                                        setAnimationPose, syncViewportSelection,
   │                                        update(), emit modelChanged/selectionChanged
   ▼
ViewportWidget::setModel(...) + update() (перерисовка через SceneEval)
```

Вьюпорт во время перетаскивания гизмо не мутирует модель: он строит временные `PoseOverrides`
поверх базовой модели для предпросмотра, а по отпускании кнопки мыши испускает
`transformDragFinished`/`pivotDragFinished`/`collisionDragFinished`, которые `EditorContext`
применяет к `Document` одной операцией (undoable). Если операция отклонена (заблокированная часть
и т. п.), выводится статусное сообщение, а модель остаётся прежней.

### 8.3 Вьюпорт

```
Model (const) ─┐
AnimationPose ─┼─► evaluateScene(...) ─► SceneEval { EvaluatedPiece: transform, local/world,
PoseOverrides ─┘                          normalMatrix, visible, isEmptyMarker }
                                                   │
                         Camera (view/projection) ─┼─► отрисовка OpenGL 3.3 Core
                                                   └─► pickInScene (CPU ray, маркеры)
```

Поза анимации (`AnimationPose`) и `PoseOverrides` — непостоянные, не входят в `Document` и не
попадают в undo. Видимость наследуется от предков; скрытые части не рисуются и не участвуют в
пикинге. При экспорте скрытые части с геометрией всё равно экспортируются (S3O не хранит
видимость) с предупреждением.

### 8.4 Экспорт S3O и полного пакета

```
Model ──► s3o::exportModel ──► проверки (корень, дерево, конечность, индексы, глубина)
            ├─ autoFit ? computeAutoS3O : model.s3o
            ├─ обход дерева: world = parentWorld * local; offset = pivot - parentPivot;
            │   вершины = world * v - pivot; нормали = normalMatrix * n; winding при det < 0
            ├─ S3OFile{version=0, texture1, texture2, root} ─► write (little-endian, triangles)
            └─ Diagnostics: скрытая геометрия, >1 материал
```

```
exportFullPackage(model, options)
   ├─ resolveExportIdentity: unitName/scriptPath/objectName/side
   ├─ план файлов: objects3d/<object>, текстуры (texture1/texture2 из ассетов),
   │   units/<unit>.lua, scripts/<script>.lua, scripts/generated/<unit>_collision.lua
   ├─ preflight: нормализация путей (без absolute/..), коллизии путей, существующие файлы:
   │   Lua — только overwriteExistingScripts && !exportSettings.useExistingScripts;
   │   модель/текстуры — только overwriteModelAndTextures
   ├─ генерация содержимого в памяти:
   │   s3o::exportModel, S3O-текстурные ссылки, generateUnitDefLua, generateCollisionFragmentLua,
   │   generateAnimationUnitScriptLua
   ├─ атомарная запись каждого файла (temp + rename) с созданием каталогов
   └─ PackageExportResult { filesWritten, diagnostics }
```

### 8.5 Проект `.rmodel` и автосохранение

- Сохранение: `Document::model()` → `project::serializeProject` → JSON-манифест
  (`format", "rmodel"`, `formatVersion = 1`, `model` со всеми полями, см.
  [PROJECT_FORMAT.md](PROJECT_FORMAT.md)) → `buildZip` (манифест + байты текстур) → атомарная
  запись файла (`saveProjectFile`).
- Открытие: `loadProjectFile` → `readZip` (строгая проверка) → разбор и валидация манифеста →
  `Model` (байты текстур подставляются из ZIP) → `Document::load(model, path)` очищает историю.
- Автосохранение/восстановление: `RecoveryStore` пишет `autosave.rmodel` (с блоком `autosave` в
  манифесте) и `autosave.meta.json`; при запуске приложение проверяет `recoveryInfo()` и
  предлагает восстановить; `clearRecovery()` удаляет файлы. Список недавних — `RecentProjects`
  (JSON `recentProjects`).
- Внешние зависимости: байты текстур встроены в ZIP; `originalPath` — только метаданные.

### 8.6 Оптимизация и LOD

`optimizeModel(model, options)` изменяет модель на месте (вызывающий код на UI-потоке запускает
её в фоновом потоке; CLI — напрямую): сварка вершин, удаление вырожденных треугольников и
неиспользуемых вершин, перестройка/переупорядочивание индексов (FIFO vertex cache), опционально
слияние совместимых листовых sibling-частей с общим материалом (не затрагивая анимации, маркеры,
блокировки и различия видимости), уменьшение текстур (`optimizeTextureAsset`, PNG) и удаление
неиспользуемых текстур. Возвращает `OptimizationReport` с количественными метриками и
диагностиками.

`makeSimplifiedCopy(source, targetRatio)` возвращает упрощённую копию (QEM-упрощение по частям с
≥ 4 треугольниками, сохраняя иерархию, UV и материалы); исходная модель не изменяется. Копия
предназначена для сохранения отдельным файлом `.s3o`/`.rmodel` (LOD); автоматическая загрузка LOD
в Recoil не заявляется.

## 9. Модель потоков (GUI)

- **UI-поток** (главный поток Qt) — единственный владелец `Document`, `EditorContext`, виджетов,
  вьюпорта и OpenGL-контекста. Все изменения `Document` (включая undo/redo и фиксацию результатов
  фоновых задач) выполняются здесь.
- **Фоновые операции** (импорт, сохранение/открытие проекта, экспорт S3O/пакета, оптимизация,
  создание LOD, автосохранение) запускаются в `MainWindow` через `QtConcurrent::run`; результат
  наблюдается `QFutureWatcher<T>`, живущим в UI-потоке. Рабочий поток получает **копию/снимок**
  модели (`Model` по значению либо `std::shared_ptr<const Model>`) и не обращается к `Document`,
  виджетам или вьюпорту.
- **Передача результатов**: слот `QFutureWatcher::finished` выполняется в UI-потоке (очередь
  событий). Уже там результат применяется: оптимизация — через `EditorContext::commit` (одна
  отменяемая операция, копия модели заменяется в документе), импорт — `Document::load` с
  `markDirty(true)` (новая история), открытие проекта — `Document::load`, сохранение/экспорт —
  обновление статуса, журнала, `markSaved()`/`setProjectPath()` и списка недавних проектов.
  Исключения в рабочем потоке перехватываются и превращаются в `Result`/`Status` с диагностиками;
  ошибки отображаются в журнале, статус-баре и диалогах.
- **Автосохранение** запускается таймером в UI-потоке каждые 60 секунд (`kAutosaveIntervalMs`);
  копия модели снимается в UI-потоке, сериализация и запись в `RecoveryStore` выполняются в фоне
  (`autosaveInFlight_` предотвращает параллельные запуски, автосохранение пропускается при
  `busyCount_ > 0` или отсутствии изменений). Запись атомарна.
- Во время фоновой операции UI блокирует конфликтующие действия (`beginBusy`/`endBusy`), чтобы не
  потерять правки; `commitPendingEdits()` фиксирует незавершённое редактирование ячеек перед
  сохранением/открытием/экспортом/импортом.
- `rme_core` не имеет глобального мутабельного состояния: операции потокобезопасны при условии,
  что каждый поток работает со своими объектами `Model`.

## 10. Обработка ошибок и диагностика

- Публичные API `rme_core` возвращают `Result<T>` или `Status`; полезная нагрузка отделена от
  `diagnostics`. `Result::failure(message, diags)` гарантирует наличие `Diagnostic::error`.
- Импорт/экспорт/оптимизация/проект накапливают предупреждения и информационные сообщения
  (`Severity::Info`, `Warning`, `Error`), которые GUI показывает в `LogPanel`/диалогах, CLI — в
  stderr с тегами `[INFO]/[WARN]/[ERROR]`.
- Валидация модели (`validateModel`) возвращает `ValidationIssue { severity, code, message, piece }`
  с устойчивыми строковыми кодами (`piece.*`, `mesh.*`, `hierarchy.*`, `collision.*`, `animation.*`,
  `s3o.*`, `material.*`, `model.*`); `validateModel` не обращается к файловой системе (наличие
  текстур проверяют экспортёры).
- Деструкторы/исключения: исключения стандартной библиотеки и `nlohmann::json` перехватываются на
  границах API (`try/catch`), наружу возвращается `Diagnostic::error`; в GUI и CLI есть
  дополнительные обработчики верхнего уровня.

## 11. Связанные документы

- [S3O_AND_RECOIL.md](S3O_AND_RECOIL.md) — бинарный формат, Lua-контракт, ограничения.
- [PROJECT_FORMAT.md](PROJECT_FORMAT.md) — `.rmodel`, манифест, лимиты, автосохранение.
- [CLI.md](CLI.md) — команды `rmodel`.
- [SCRIPTING.md](SCRIPTING.md) — скриптовое рабочее пространство и генераторы Lua.
- [TESTING.md](TESTING.md) и [VERIFICATION.md](VERIFICATION.md) — тесты и результаты проверок.
- [COMPATIBILITY.md](COMPATIBILITY.md) — сводка совместимости и ограничений.
