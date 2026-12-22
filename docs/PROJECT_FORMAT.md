# Формат проекта `.rmodel`

`.rmodel` — самодостаточный файл проекта Recoil Model Editor: ZIP-контейнер с `manifest.json` и
встроенными байтами текстур. Формат не зависит от Qt/OpenGL и реализован в
`src/project/ProjectIO.cpp` и `src/project/ZipArchive.cpp` (`rme_core`). Текущая версия формата:
`formatVersion = 1` (`rme::project::kProjectFormatVersion`).

## 1. Контейнер ZIP

- Хранятся только записи `manifest.json` и (при наличии текстур) `assets/textures/<index>_<name>`.
- При записи архив **детерминирован**: фиксированная дата/время 1980-01-01, UTF-8 имена, метод
  `stored` или `deflate` (raw deflate, `windowBits = -MAX_WBITS`; deflate используется, только если
  реально уменьшает размер), без data descriptors. Запись с одинаковым содержимым даёт одинаковые
  байты (при одинаковом порядке текстур).
- При чтении поддерживаются `stored` и `deflate`. EOCD ищется в последних 64 KiB файла; записи
  читаются из central directory и сверяются с local headers. Отклоняются: шифрование, multi-disk,
  ZIP64, перекрывающиеся/выходящие за границы структуры, дубликаты и небезопасные имена (в том числе
  path traversal), несовпадение CRC32, несовпадение заявленного и фактического размера.
- **ZIP64 не поддерживается.** Если архив превышает лимиты ZIP32 (4 GiB) или лимиты ниже — запись
  завершается ошибкой с диагностикой.
- Имена ассетов текстур генерируются как
  `assets/textures/<index>_<sanitized_basename>`, где `<index>` — индекс текстуры в
  `model.textures` (0-based), `<sanitized_basename>` — base name логического имени (до 64 символов,
  только `A-Za-z0-9._-`, ведущие точки удаляются, fallback `texture`).

Пример структуры архива:

```
manifest.json
assets/textures/0_unit_tex1.png
assets/textures/1_unit_tex2.png
```

## 2. Манифест `manifest.json`

JSON-объект в кодировке UTF-8. Все перечисленные ниже поля обязательны для чтения, кроме явно
помеченных как необязательные (`autosave`, `model.scripting` и отдельные поля внутри `scripting`).
Нефинитные числа (NaN/Inf) при записи запрещены и приводят к ошибке сериализации.

### 2.1 Корень

| Поле | Тип | Описание |
| --- | --- | --- |
| `format` | string | всегда `"rmodel"` |
| `formatVersion` | int | `1` (см. раздел 7) |
| `generator` | string | `"Recoil Model Editor"` |
| `autosave` | object, необязательно | только в `autosave.rmodel`: `originalProjectPath`, `timestamp` (ISO-8601 UTC), `modelName` |
| `model` | object | модель (раздел 2.2) |

### 2.2 Объект `model`

| Поле | Тип | Описание |
| --- | --- | --- |
| `name` | string | имя модели/юнита |
| `sourceFormat` | string | исходный формат (`"new"`, `"s3o"`, `"obj"`, …) — метаданные |
| `nextPieceId` | uint32 | следующий свободный `PieceId` (id 0 зарезервирован, корень — 1) |
| `pieces` | array | массив частей (порядок сохраняется; см. 2.3) |
| `materials` | array | материалы (2.4) |
| `textures` | array | метаданные текстур + ссылка на ассет (2.5) |
| `texture1`, `texture2` | string | строки-ссылки S3O на первую/вторую текстуру (могут быть пустыми) |
| `s3o` | object | параметры заголовка S3O и ручной Bounding Box (2.6) |
| `unitCollision` | object | объём коллизии юнита (2.7) |
| `selectionCollision` | object | selection volume (2.7) |
| `usePieceCollisionVolumes` | bool | флаг `usePieceCollisionVolumes` UnitDef |
| `usePieceSelectionVolumes` | bool | флаг `usePieceSelectionVolumes` UnitDef (per-piece selection volumes не экспортируются, см. `S3O_AND_RECOIL.md`) |
| `animations` | array | анимации (2.8) |
| `exportSettings` | object | настройки экспорта (2.9) |
| `scripting` | object, необязательно | рабочее пространство скриптов и настройки генератора (2.10); отсутствует в старых проектах и опускается при записи, если состояние по умолчанию |

### 2.3 Часть (`model.pieces[i]`)

| Поле | Тип | Описание |
| --- | --- | --- |
| `id` | uint32 | идентификатор части (`PieceId`); корень имеет `id = 1` |
| `name` | string | имя части (непустое, без NUL) |
| `parent` | uint32 | id родителя; `0` (`kInvalidPiece`) только у корня |
| `children` | uint32[] | упорядоченный список id дочерних частей (порядок задаёт preorder-индексы Lua) |
| `transform` | object | `position: [x,y,z]`, `rotation: {w,x,y,z}` (кватернион), `scale: [x,y,z]`; локально относительно родителя, `T*R*S`. `position` является локальным положением индивидуального Pivot части |
| `mesh` | object | `vertices: [{position:[x,y,z], normal:[x,y,z], uv:[u,v]}]`, `indices: uint32[]` (список треугольников, длина кратна 3); вершины заданы относительно Pivot части |
| `restOriginLocal` | [3] float | необязательное поле (по умолчанию `[0,0,0]`): исходная/rest-точка части в локальных координатах текущего меша; используется `Reset Pivot` и сохраняется при редактировании Pivot без изменения геометрии и дочерних объектов |
| `material` | int32 | индекс в `model.materials` или `-1` |
| `collision` | object | per-piece объём коллизии (2.7) |
| `visible` | bool | видимость в редакторе (в S3O не экспортируется) |
| `locked` | bool | блокировка редактирования в редакторе |
| `marker` | bool | пустой marker-объект (меш должен быть пустым) |

### 2.4 Материал (`model.materials[i]`)

| Поле | Тип | Описание |
| --- | --- | --- |
| `name` | string | уникальное непустое имя материала |
| `colorTexture` | string | имя текстуры (ссылка на ассет/логическое имя) |
| `otherTexture` | string | вторая текстура материала (например, emissive/team-color/other) |
| `diffuse` | [3] float | диффузный цвет |
| `specular` | [3] float | зеркальный цвет |
| `shininess` | float | блеск |
| `opacity` | float | непрозрачность |

Материалы с PBR-параметрами (normal map, roughness и т. п.), если они были в исходном формате,
не являются нативными для S3O; в `.rmodel` сохраняется та информация, которая представима
структурой `Material` (см. `src/core/Model.h`), а не представимое в S3O при экспорте отбрасывается
с предупреждениями.

### 2.5 Текстура (`model.textures[i]`)

| Поле | Тип | Описание |
| --- | --- | --- |
| `name` | string | логическое имя текстуры (например, `unittextures/unit_tex1.png`) |
| `originalPath` | string | путь, откуда ассет был импортирован (внешний; метаданные, при загрузке не используется) |
| `format` | string | формат исходных байтов (`png`, `jpg`, `tga`, `dds`, `bmp`, …) |
| `width`, `height` | uint32 | размеры изображения |
| `asset` | string | имя записи ZIP с исходными закодированными байтами (`assets/textures/…`) |

Байты текстуры **встраиваются в архив** как есть (оригинальное кодирование). При загрузке
`asset` обязателен и должен существовать в ZIP. Внешние файлы по `originalPath` не требуются:
после импорта текстур из OBJ/MTL, FBX, glTF, DAE, S3O и т. д. ассеты сохраняются внутри `.rmodel`,
а исходные пути остаются только метаданными. Атлас (`buildTextureAtlas`) добавляет новые ассеты
атласа в `model.textures`, сохраняя исходные текстуры встроенными.

### 2.6 Объект `model.s3o`

| Поле | Тип | Описание |
| --- | --- | --- |
| `radius` | float | радиус для заголовка S3O |
| `height` | float | высота для заголовка S3O |
| `mid` | [3] float | середина для заголовка S3O |
| `autoFit` | bool | пересчитывать `radius`/`height`/`mid` по геометрии при экспорте |
| `manualBounds` | bool | использовать ручной Bounding Box как ориентир для авто-коллизий |
| `boundsOverride` | object | `valid: bool`, `min: [3]`, `max: [3]` (ручной Bounding Box, только проект) |

### 2.7 Объём (`CollisionVolume`)

Используется в `unitCollision`, `selectionCollision` и `pieces[i].collision`:

| Поле | Тип | Описание |
| --- | --- | --- |
| `type` | int | `-1` Disabled, `0` Ellipsoid, `1` Cylinder, `2` Box, `3` Sphere (совпадает с `COLVOL_TYPE_*` Recoil) |
| `axis` | int | `0` X, `1` Y, `2` Z (primary axis цилиндра; совпадает с `COLVOL_AXIS_*`) |
| `scales` | [3] float | полные размеры (не полуразмеры) |
| `offsets` | [3] float | смещения в локальной системе |

### 2.8 Анимация (`model.animations[i]`)

| Поле | Тип | Описание |
| --- | --- | --- |
| `name` | string | имя анимации (используется для `Play_<name>`/`Stop_<name>` в Lua) |
| `duration` | double | длительность, секунды (> 0) |
| `loop` | bool | циклическая |
| `tracks` | array | треки: `piece` (uint32), `channel` (int: `0` Position, `1` Rotation, `2` Scale, `3` Visibility), `keyframes: [{time: double (секунды), value: [x,y,z]}]` |

Семантика `value`: для Position — аддитивная дельта позиции (elmos); для Rotation — аддитивный
поворот в градусах по осям; для Scale — множитель масштаба; для Visibility — `x > 0.5` означает
«видима». Ключи в треке хранятся отсортированными по времени (проверяется валидацией).

### 2.9 Объект `model.exportSettings`

| Поле | Тип | По умолчанию (в `Model`) |
| --- | --- | --- |
| `fullPackage` | bool | `false` |
| `outputDirectory` | string | `""` |
| `unitName` | string | `"unit"` |
| `side` | string | `"ARM"` |
| `objectName` | string | `""` (→ `<unitName>.s3o`) |
| `scriptName` | string | `""` (→ `<unitName>`) |
| `modelRelativePath` | string | `""` (→ `objects3d/<objectName>`) |
| `textureDir` | string | `"unittextures"` |
| `unitDefRelativePath` | string | `""` (→ `units/<unitName>.lua`) |
| `scriptRelativePath` | string | `""` (→ `scripts/<unitName>.lua`) |
| `collisionLuaRelativePath` | string | `""` (→ `scripts/generated/<unitName>_collision.lua`) |
| `exportCollisionLua` | bool | `true` |
| `exportAnimationLua` | bool | `true` |
| `exportTextures` | bool | `true` |
| `useExistingScripts` | bool | `false`; при `true` пакетный экспортёр отказывается перезаписывать существующие Lua-скрипты |

### 2.10 Объект `model.scripting` (необязательно)

Присутствует, только если состояние скриптов отличается от значения по умолчанию (например,
`initialized = true`, есть файлы/роли/бэкапы или изменены настройки генератора). Старые проекты без
этого поля читаются со значениями `ScriptingState` по умолчанию; старые читатели игнорируют
неизвестное поле. Все поля внутри `scripting` необязательны при чтении и при отсутствии берут
значения по умолчанию (`ScriptingState`, `UnitConfig`, `GeneratorSettings`); типы присутствующих
полей проверяются. Старые проекты без `unit.mode` загружаются с режимом `custom`, при этом
остальные параметры `UnitConfig` не изменяются; `mode` — метаданные редактора и не попадает в
генерируемый UnitDef.

| Поле | Тип | Описание |
| --- | --- | --- |
| `initialized` | bool | рабочее пространство скриптов инициализировано (по умолчанию `false`) |
| `unit` | object | параметры `UnitConfig`: `mode`, `internalName`, `displayName`, `description`, `modelName`, `scriptName`, `icon`, `category`, `health`, `metalCost`, `energyCost`, `buildTime`, `footprintX`, `footprintZ`, `sightDistance`, `canMove`, `movementClass`, `speed`, `rSpeed`, `maxAcc`, `maxDec`, `turnRate`, `turnInPlace`, `canAttack`, `canGuard`, `canPatrol`, `builder`, `reclaimable`, `repairable`; `mode` — необязательная строка режима визуального редактора (`building`, `combat_unit`, `non_combat_unit`, `builder`, `aircraft`, `naval_unit`, `custom`), при отсутствии или неизвестном значении используется `custom`; конечность чисел проверяется, при чтении конфигурация санитизируется (`sanitizeUnitConfig`) |
| `pieceRoles` | object | роли частей: ключ — десятичный `PieceId` (uint32), значение — ключ `PieceRole` (`none`, `hull`, `turret`, `barrel`, `wheel`, `radar`, `track`, `effect_spawn`, `fire_point`); неизвестные роли игнорируются |
| `files` | array | файлы скриптов (не более 4096): `{ path, kind, content, lastGeneratedContent, sourceFingerprint, excludedFromGeneration, autoGenerated, hasManualEdits }`; `path` — безопасный относительный путь (проверяется `normalizeScriptPath`, абсолютные пути и `..` отклоняются), `kind` — `unit_def`, `unit_script`, `weapon_defs`, `collision`, `animations`, `feature_defs`, `other` (неизвестный → `other`) |
| `backups` | array | резервные копии (не более 64): `{ path, content, timestamp }` |
| `generator` | object | настройки генератора: `targetGameDirectory`, `targetRecoilVersion` (по умолчанию `"2026.11"`), `exportModel`, `exportTextures`, `exportScripts`, `createDirectories`, `backupOverwritten`, `updateOnlyAutoBlocks` |
| `selectedFile`, `selectedCategory` | string | выбранные в UI файл/категория (по умолчанию `""`) |

Суммарный размер строк файлов (`path`, `content`, `lastGeneratedContent`, `sourceFingerprint`) — не
более 64 MiB; бэкапов (`path`, `content`, `timestamp`) — не более 32 MiB. Нефинитные числа в
`unit` запрещены при записи и отклоняются при чтении.

### 2.11 Сокращённый пример `manifest.json`

```json
{
  "format": "rmodel",
  "formatVersion": 1,
  "generator": "Recoil Model Editor",
  "model": {
    "name": "tank",
    "sourceFormat": "obj",
    "nextPieceId": 3,
    "pieces": [
      {
        "id": 1,
        "name": "base",
        "parent": 0,
        "children": [2],
        "transform": {
          "position": [0.0, 0.0, 0.0],
          "rotation": { "w": 1.0, "x": 0.0, "y": 0.0, "z": 0.0 },
          "scale": [1.0, 1.0, 1.0]
        },
        "mesh": {
          "vertices": [
            { "position": [-1.0, 0.0, -1.0], "normal": [0.0, 1.0, 0.0], "uv": [0.0, 0.0] },
            { "position": [ 1.0, 0.0, -1.0], "normal": [0.0, 1.0, 0.0], "uv": [1.0, 0.0] },
            { "position": [ 0.0, 0.0,  1.0], "normal": [0.0, 1.0, 0.0], "uv": [0.5, 1.0] }
          ],
          "indices": [0, 1, 2]
        },
        "material": 0,
        "collision": { "type": 2, "axis": 1, "scales": [1.0, 1.0, 1.0], "offsets": [0.0, 0.0, 0.0] },
        "visible": true,
        "locked": false,
        "marker": false
      },
      {
        "id": 2,
        "name": "turret",
        "parent": 1,
        "children": [],
        "transform": {
          "position": [0.0, 0.5, 0.0],
          "rotation": { "w": 1.0, "x": 0.0, "y": 0.0, "z": 0.0 },
          "scale": [1.0, 1.0, 1.0]
        },
        "mesh": {
          "vertices": [
            { "position": [-0.25, 0.0, -0.25], "normal": [0.0, 1.0, 0.0], "uv": [0.0, 0.0] },
            { "position": [ 0.25, 0.0, -0.25], "normal": [0.0, 1.0, 0.0], "uv": [0.25, 0.0] },
            { "position": [ 0.0, 0.25,  0.25], "normal": [0.0, 1.0, 0.0], "uv": [0.125, 0.25] }
          ],
          "indices": [0, 1, 2]
        },
        "material": 0,
        "collision": { "type": -1, "axis": 1, "scales": [1.0, 1.0, 1.0], "offsets": [0.0, 0.0, 0.0] },
        "visible": true,
        "locked": false,
        "marker": false
      }
    ],
    "materials": [
      {
        "name": "default",
        "colorTexture": "unittextures/tank.png",
        "otherTexture": "",
        "diffuse": [0.8, 0.8, 0.8],
        "specular": [0.1, 0.1, 0.1],
        "shininess": 16.0,
        "opacity": 1.0
      }
    ],
    "textures": [
      {
        "name": "unittextures/tank.png",
        "originalPath": "/home/user/assets/tank.png",
        "format": "png",
        "width": 512,
        "height": 512,
        "asset": "assets/textures/0_tank.png"
      }
    ],
    "texture1": "unittextures/tank.png",
    "texture2": "",
    "s3o": {
      "radius": 1.0,
      "height": 1.0,
      "mid": [0.0, 0.0, 0.0],
      "autoFit": true,
      "manualBounds": false,
      "boundsOverride": { "valid": false, "min": [0.0, 0.0, 0.0], "max": [0.0, 0.0, 0.0] }
    },
    "unitCollision": { "type": -1, "axis": 1, "scales": [1.0, 1.0, 1.0], "offsets": [0.0, 0.0, 0.0] },
    "selectionCollision": { "type": -1, "axis": 1, "scales": [1.0, 1.0, 1.0], "offsets": [0.0, 0.0, 0.0] },
    "usePieceCollisionVolumes": false,
    "usePieceSelectionVolumes": false,
    "animations": [
      {
        "name": "turret_rotate",
        "duration": 2.0,
        "loop": true,
        "tracks": [
          {
            "piece": 2,
            "channel": 1,
            "keyframes": [
              { "time": 0.0, "value": [0.0, 0.0, 0.0] },
              { "time": 2.0, "value": [0.0, 360.0, 0.0] }
            ]
          }
        ]
      }
    ],
    "exportSettings": {
      "fullPackage": false,
      "outputDirectory": "",
      "unitName": "tank",
      "side": "ARM",
      "objectName": "",
      "scriptName": "",
      "modelRelativePath": "",
      "textureDir": "unittextures",
      "unitDefRelativePath": "",
      "scriptRelativePath": "",
      "collisionLuaRelativePath": "",
      "exportCollisionLua": true,
      "exportAnimationLua": true,
      "exportTextures": true,
      "useExistingScripts": false
    }
  }
}
```

(Пример самосогласован и проходит валидацию; геометрия минимальна — по одному треугольнику на
часть. Необязательное поле `model.scripting` в примере опущено — см. раздел 2.10.)

## 3. Лимиты и безопасность

Лимиты зашиты в `ProjectIO.cpp` и `ZipArchive.cpp` и проверяются как при записи, так и при чтении:

| Лимит | Значение |
| --- | --- |
| Размер файла проекта | 1 GiB |
| Размер `manifest.json` | 256 MiB |
| Записей в ZIP | 1024 (`kMaxZipEntries`) |
| Размер одной распакованной записи ZIP | 256 MiB |
| Суммарный распакованный размер ZIP | 1 GiB |
| Частей (`pieces`) | 1 000 000 |
| Суммарно вершин | 100 000 000 |
| Суммарно индексов | 300 000 000 |
| Материалов | 1 000 000 |
| Текстур | 1024 (и не более 1023 текстур + manifest из-за лимита записей ZIP) |
| Анимаций | 100 000 |
| Треков | 1 000 000 |
| Ключей | 10 000 000 |
| Файлов скриптов (`model.scripting.files`) | 4096 |
| Суммарный размер строк файлов скриптов | 64 MiB |
| Резервных копий скриптов (`model.scripting.backups`) | 64 |
| Суммарный размер резервных копий | 32 MiB |
| Размер файла recent projects | 8 MiB (записей читается не более 10 000) |
| Размер `autosave.meta.json` | 1 MiB |

Дополнительно:

- Все смещения/размеры в ZIP проверяются на перекрытия и выход за границы; распаковка ограничена
  заявленными размерами и общими лимитами (защита от zip-бомб).
- Имена записей с абсолютными путями, `..`, обратными слэшами в опасных позициях, NUL и дубликаты
  отклоняются. Пути файлов в `model.scripting.files` проверяются `normalizeScriptPath`: пустые,
  абсолютные пути, `..` и NUL отклоняются.
- При сериализации и десериализации выполняется `validateModel`: модель с ошибками валидации не
  записывается и отвергается при чтении (например, цикл в иерархии, битый индекс, NaN, отсутствие
  корня, дубликат id, неотсортированные ключи).
- Запись атомарна: данные пишутся во временный файл `<path>.tmp`, затем заменяют целевой файл
  (`rename`; на Windows — `MoveFileExW` с `REPLACE_EXISTING | WRITE_THROUGH`). При ошибке временный
  файл удаляется, существующий файл не повреждается.
- JSON парсится `nlohmann::json` с перехватом исключений; ошибки сопровождаются контекстом
  (например, `model.pieces[3].mesh.vertices[10].position`).

## 4. Автосохранение и восстановление

`RecoveryStore` (`src/project/ProjectIO.h`) хранит файлы в каталоге, переданном приложением.
В GUI (`src/app/MainWindow.cpp`) это `QStandardPaths::AppDataLocation` + `/autosave`
(организация `RecoilModelEditor`, приложение `Recoil Model Editor`; на Linux обычно
`~/.local/share/RecoilModelEditor/Recoil Model Editor/autosave`). Таймер автосохранения
срабатывает каждые 60 секунд (`kAutosaveIntervalMs = 60000`), только если документ изменён
(`dirty`), нет активной фоновой операции и предыдущее автосохранение не выполняется. Файлы:

- `autosave.rmodel` — полноценный `.rmodel` с дополнительным блоком `autosave` в манифесте:
  `{ "originalProjectPath": "...", "timestamp": "YYYY-MM-DDTHH:MM:SSZ", "modelName": "..." }`.
- `autosave.meta.json` — боковой JSON: `originalProjectPath`, `timestamp`, `modelName`,
  `autosavePath`.

Поведение:

- `writeAutosave(model, originalProjectPath)` создаёт каталог, сериализует модель (включая
  встроенные текстуры) и атомарно пишет `autosave.rmodel`, затем `autosave.meta.json`. Если мета-файл
  записать не удалось, он удаляется; восстановление остаётся возможным за счёт метаданных,
  встроенных в манифест.
- `recoveryInfo()` возвращает `std::nullopt`, если `autosave.rmodel` отсутствует, не читается как
  ZIP или не содержит валидный `manifest.json` с объектом. Метаданные берутся из манифеста, затем
  перекрываются валидными полями `autosave.meta.json` (если он есть).
- `loadRecovery()` читает и полностью валидирует `autosave.rmodel` (включая текстуры).
- `clearRecovery()` удаляет оба файла и возвращает `true`, только если оба отсутствуют после
  удаления.

## 5. Список недавних проектов

`RecentProjects` хранит JSON-файл (путь задаёт приложение; GUI использует
`QStandardPaths::AppDataLocation/recent.json`):

```json
{ "recentProjects": ["/path/to/a.rmodel", "/path/to/b.rmodel"] }
```

- `add(path, maxEntries = 12)` перемещает путь в начало списка (дубликаты удаляются), обрезает до
  `maxEntries` и сохраняет файл.
- `remove`, `clear`, `reload` безопасны при отсутствии или повреждении файла (список просто
  остаётся пустым/не меняется). Размер файла ограничен 8 MiB, при чтении берётся не более 10 000
  записей; нестроковые элементы игнорируются.
- При сохранении используется та же атомарная запись (temp + rename).

## 6. Встраивание внешних зависимостей

- **Текстуры:** исходные закодированные байты встраиваются в ZIP-записи `assets/textures/...`.
  `originalPath` сохраняется только как метаданные происхождения; открытие проекта не обращается
  к внешним путям.
- **Импортированные форматы:** при импорте OBJ+MTL, FBX, glTF/GLB, DAE, S3O ссылки на текстуры
  разрешаются загрузчиком (`TextureStore` в `Importers.cpp`) и найденные файлы/встроенные
  изображения сохраняются как `TextureAsset`; после этого проект самодостаточен.
- **Без внешних путей:** `.rmodel` не хранит ссылки на исходные `.obj`/`.fbx` и т. п. —
  геометрия, материалы, анимации, коллизии и настройки экспорта находятся в `manifest.json`.

## 7. Версионирование и совместимость

- Текущая версия — `1`. Поле `format` должно быть `"rmodel"`.
- Читатель принимает только `formatVersion == 1`: при `version > 1` выдаётся ошибка
  «unsupported .rmodel formatVersion N (this build supports version 1)», при `version < 1` —
  «invalid .rmodel formatVersion». Миграций старых версий нет.
- Правила изменения формата:
  - добавление **необязательных** полей допустимо в рамках версии 1, если читатель версии 1 умеет
    их игнорировать (текущий читатель игнорирует неизвестные поля JSON, а необязательные `autosave`,
    `model.scripting` и поля внутри `scripting` при отсутствии получают значения по умолчанию;
    остальные перечисленные в разделе 2 поля обязательны);
  - переименование/удаление обязательных полей, изменение их смысла или типа, изменение ограничений,
    ломающее старые файлы, требует увеличения `formatVersion` и, при необходимости, явной миграции;
  - `generator` — информационное поле, не влияет на чтение.
- `model.scripting` — необязательное расширение версии 1: старые проекты без него загружаются с
  настройками скриптов по умолчанию, а проекты с ним остаются читаемыми старыми сборками (неизвестное
  поле игнорируется). `model.scripting.unit.mode` — необязательное строковое поле внутри `unit`:
  отсутствие даёт `custom`, неизвестная строка также трактуется как `custom`, а остальные параметры
  `UnitConfig` при этом не меняются. `formatVersion` остаётся `1`.
- Файлы автосохранения используют тот же `formatVersion` и тот же контейнер; блок `autosave`
  необязателен для обычных проектов и игнорируется, если встретится в пользовательском файле
  (читатель его не требует).
