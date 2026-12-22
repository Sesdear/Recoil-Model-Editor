# CLI `rmodel`

`rmodel` — консольная утилита Recoil Model Editor. Она собирается из `src/cli/*.cpp`, линкуется
только с `rme_core` (без Qt и OpenGL) и использует те же импортёры, экспортёры, валидацию,
оптимизатор и формат `.rmodel`, что и GUI. Описание ниже соответствует `src/cli/main.cpp`,
`src/cli/Commands.cpp`, `src/cli/OptionParser.cpp`, `src/cli/CliSupport.cpp`. Актуальную справку
всегда можно получить командами `rmodel --help` и `rmodel <command> --help`.

## 1. Общие правила

### 1.1 Сборка и запуск

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DRME_BUILD_CLI=ON
cmake --build build
./build/rmodel --version
./build/rmodel --help
```

Если `RME_BUILD_CLI=OFF`, цель `rmodel` не создаётся.

### 1.2 Синтаксис

```
rmodel <command> [arguments] [options]
rmodel --help
rmodel --help <command>     # или: rmodel help [<command>]
rmodel --version            # также -V или version
```

- Длинные опции: `--option value`, для опций с несколькими значениями — `--lod 0.5 out.s3o`;
  поддерживается `--option=value` (для опции с арностью > 1 остальные значения берутся следующими
  токенами). Флаги не принимают значений (`--overwrite=1` — ошибка).
- Короткие алиасы: `-h` (`--help`), `-p <dir>` (`--package`). Другие короткие опции не определены.
- `--` завершает разбор опций; все последующие токены считаются позиционными.
- Позиционные аргументы могут располагаться вперемешку с опциями.
- Неизвестная опция, отсутствие значения, неверное значение или неверное число позиционных
  аргументов дают код возврата `2` (usage error) и сообщение `[ERROR] ...` в stderr.
- Значения опций с обязательным аргументом не могут начинаться с `--` (иначе это трактуется как
  пропущенное значение). Для путей, начинающихся с `-`, используйте `--`.
- Локальные опции команды `--name`, `--side`, `-h` и импортные опции действуют только в своих
  командах.

### 1.3 Коды возврата

| Код | Значение |
| --- | --- |
| `0` | Успех (для `validate` — без ошибок; для `batch` — ни один файл не упал) |
| `1` | Ошибка времени выполнения: не удалось прочитать/импортировать файл, ошибка экспорта, ошибка валидации (`validate`), ошибки `--strict`, конфликт существующих файлов без `--overwrite`, ошибка хотя бы одного файла в `batch` |
| `2` | Некорректное использование командной строки (неизвестная команда/опция, неверные аргументы или их значения) |

### 1.4 Потоки вывода и диагностика

- Результаты команд (`info`, `validate`, отчёт `optimize`, сводка `batch`, список файлов `package`)
  печатаются в **stdout**.
- Диагностики импорта/экспорта/оптимизации имеют вид `[INFO] ...`, `[WARN] ...`, `[ERROR] ...` и
  печатаются в **stderr**. Туда же пишутся сообщения об ошибках использования и `[INFO] Wrote ...`
  для `convert`.
- Для `info --json` и `validate --json` машиночитаемый JSON печатается в stdout; при ошибке
  загрузки JSON содержит `{"file": ..., "ok": false, "error": ...}` (у `info` — поля `file`, `ok`,
  `error`), а диагностики дублируются в stderr.

### 1.5 Входные и выходные форматы

- Входные расширения (без учёта регистра): `.s3o`, `.rmodel`, `.obj`, `.fbx`, `.stl`, `.gltf`,
  `.glb`, `.dae`.
  - `.rmodel` загружается через `project::loadProjectFile` (ZIP + manifest, см.
    [PROJECT_FORMAT.md](PROJECT_FORMAT.md)).
  - `.s3o` загружается через строгий парсер `s3o::importFile` с теми же опциями импорта, что и
    остальные форматы (в `info` — напрямую, с показом версии заголовка).
  - Остальные форматы импортируются через Assimp (`src/importers/Importers.cpp`).
- Выходные форматы: `.s3o` (бинарный S3O), `.rmodel` (проект с встроенными текстурами) или
  `--package <dir>` / команда `package` (полный пакет Recoil: S3O, текстуры, Lua-скрипты).
  Выходной файл с расширением `.lua` отклоняется с кодом `2`: Lua-файлы создаются только
  пакетным экспортом.

### 1.6 Общие опции импорта

Используются в `convert`, `package`, `batch` (и в `optimize`/`info`/`validate` недоступны — там
импорт выполняется с настройками по умолчанию):

| Опция | Значение |
| --- | --- |
| `--scale <factor>` | Дополнительный равномерный масштаб; положительное конечное число |
| `--unit <unit>` | Единицы исходной модели: `model` (то же `modelunits`/`units`/`none`), `meters` (`m`), `centimeters` (`cm`), `millimeters` (`mm`), `inches` (`in`), `feet` (`ft`). Коэффициенты: model/meters = 1, cm = 0.01, mm = 0.001, in = 0.0254, ft = 0.3048 |
| `--axis <conversion>` | `none`, `z-up-to-y-up` (`zup2yup`), `y-up-to-z-up` (`yup2zup`) |
| `--invert-x`, `--invert-y`, `--invert-z` | Отразить соответствующую ось (эквивалент отрицательного масштаба; намотка корректируется при запекании) |
| `--no-triangulate` | Не триангулировать полигоны: файлы с нетреугольными полигонами будут отвергнуты (по умолчанию Assimp триангулирует) |
| `--recompute-normals` | Пересчитать гладкие нормали вершин |
| `--weld` | Сварить идентичные вершины (позиция + нормаль + UV) внутри каждого меша |
| `--merge-pieces` (алиас `--merge`) | Объединить геометрию по материалам под корнем (плоская иерархия) |
| `--no-textures` | Не загружать/не встраивать текстуры; в пакетном режиме также отключает экспорт текстур |

Примечание: значения `--unit` и `--axis` сравниваются без учёта регистра, дефисов, подчёркиваний и
пробелов, поэтому допустимы варианты вроде `z-up-to-y-up`, `Z_UP_TO_Y_UP`, `centimeters` и т. п.
Если `--unit` задан как `meters`, коэффициент 1 (масштаб не меняется); для перевода метров в
условные единицы редактора используйте `--scale`.

### 1.7 Именование модели

- Без `--name` имя модели берётся из stem выходного файла (для `convert --package`: из необязательного
  `<output>`, если он задан, иначе из входного файла; для `package`: из входного файла; для
  `batch`: из stem целевого файла). Fallback — `unit`.
- `applyModelIdentity` устанавливает `model.name = displayName`,
  `exportSettings.unitName = normalizeUnitName(displayName)` (нижний регистр, `[a-z0-9_]`,
  разделители → `_`) и `exportSettings.objectName = "<unitName>.s3o"`.
- `--name <name>` (алиас `--unit-name`) переопределяет display name (влияет на `model.name`,
  `unitName` и `objectName`). Пустое значение — ошибка `2`.
- `--side <side>` задаёт `exportSettings.side` (например, `ARM`, `CORE`); пустое — ошибка `2`.

### 1.8 Политика перезаписи

- Для файловых выходов (`convert <output>`, `optimize <output>`, `--lod <path>`): если выходной
  файл уже существует и не задан `--overwrite` — ошибка до импорта:
  `[ERROR] Output already exists: <path> (use --overwrite to replace)`, код `1`.
  Для `optimize` оптимизация in-place (`<output>` опущен и равен входу) разрешена всегда.
- Для пакетов (`convert --package`, `package`): проверка выполняется до записи (preflight).
  - Существующие **Lua**-файлы (`units/<unit>.lua`, `scripts/<script>.lua`,
    `scripts/generated/<unit>_collision.lua`): без `--force-scripts` экспорт отказывает целиком
    (`Refusing to overwrite existing Lua file(s) ...`). `--force-scripts` разрешает перезапись Lua.
  - Существующие **модель/текстуры** (`objects3d/...s3o`, файлы в `textureDir`): без `--overwrite`
    экспорт отказывает целиком (`Refusing to overwrite existing model/texture file(s) ...`).
  - `--overwrite` не даёт права перезаписывать Lua, а `--force-scripts` не даёт права перезаписывать
    модель/текстуры. При любом конфликте не записывается ни один файл.
  - В `.rmodel` поле `exportSettings.useExistingScripts = true` дополнительно запрещает
    перезаписывать Lua даже при `--force-scripts` (экспортёр отказывает с пояснением).
- `batch`: существующий целевой файл без `--overwrite` пропускается (считается `skipped`, не
  `failed`), с `--overwrite` — перезаписывается.

---

## 2. Команда `convert`

```
rmodel convert <input> <output> [options]
rmodel convert <input> [<output>] --package <dir> [options]
```

Импортирует `<input>` и экспортирует:
- `<output>`, оканчивающийся на `.s3o` — бинарный S3O (`exportS3OToFile`);
- `<output>`, оканчивающийся на `.rmodel` — проект `.rmodel` со встроенными текстурами
  (`project::saveProjectFile`);
- `--package <dir>` (коротко `-p <dir>`) — полный пакет Recoil в каталог `<dir>`. В этом режиме
  `<output>` необязателен и используется только как источник имени модели (stem).

Опции:

| Опция | Описание |
| --- | --- |
| `--package <dir>`, `-p <dir>` | Полный пакет Recoil (S3O, текстуры, Lua) |
| `--name <name>` (алиас `--unit-name`) | Переопределить имя модели/юнита |
| `--side <side>` | Side в UnitDef (например, `ARM`, `CORE`) |
| `--overwrite` | Разрешить перезапись выходного файла / модели и текстур пакета |
| `--force-scripts` | Разрешить перезапись существующих Lua-скриптов в пакете |
| общие опции импорта (раздел 1.6) | |
| `-h`, `--help` | Справка команды |

Поведение и вывод:

- В режиме без `--package` требуется ровно два позиционных аргумента; выходное расширение обязано
  быть `.s3o` или `.rmodel`, иначе код `2`. Существование `<output>` проверяется до импорта.
- В режиме `--package` допускается 1 или 2 позиционных аргумента; при 2 аргументах имя модели по
  умолчанию берётся из `<output>`, при 1 — из `<input>`.
- Диагностики импорта и экспорта печатаются в stderr; после успешной записи в stderr выводятся
  строки `[INFO] Wrote <файл>` (для обычного вывода — путь `<output>`, для пакета — каждый
  записанный файл).
- `--no-textures` отключает загрузку текстур при импорте и экспорт текстур в пакет; S3O при этом
  экспортируется без файлов текстур (диагностика пакета информирует об отключённом экспорте текстур).

Примеры:

```bash
# OBJ -> S3O с пересчётом единиц и осей
rmodel convert tank.obj tank.s3o --axis z-up-to-y-up --scale 2.0

# GLB -> проект .rmodel (текстуры встраиваются)
rmodel convert tank.glb tank.rmodel --overwrite

# Импорт и полный пакет Recoil (имя юнита из output-файла не используется, берётся "tank" из входа)
rmodel convert tank.fbx --package build/package/tank --name tank --side ARM

# С явным overwrite модели/текстур и Lua-скриптов
rmodel convert tank.obj --package out/tank --overwrite --force-scripts
```

Коды возврата: `0` успех, `1` ошибка импорта/экспорта/существующий файл без `--overwrite`,
`2` ошибка использования.

---

## 3. Команда `package`

```
rmodel package <input> <output-dir> [options]
```

Импортирует `<input>` и экспортирует полный пакет Recoil в `<output-dir>`:
`objects3d/<unit>.s3o`, `unittextures/*` (или каталог из `exportSettings.textureDir`),
`units/<unit>.lua`, `scripts/<script>.lua`, `scripts/generated/<unit>_collision.lua`.
Имя модели/юнита по умолчанию — stem входного файла; `exportSettings.unitName` санитизируется к
нижнему регистру `[a-z0-9_]`.

Опции:

| Опция | Описание |
| --- | --- |
| `--name <name>` (алиас `--unit-name`) | Имя модели/юнита |
| `--side <side>` | Side в UnitDef |
| `--overwrite` | Разрешить перезапись существующих модели/текстур пакета |
| `--force-scripts` | Разрешить перезапись существующих Lua-скриптов |
| общие опции импорта (раздел 1.6) | |
| `-h`, `--help` | Справка команды |

Поведение:

- Требуется ровно два позиционных аргумента: `<input>` и непустой `<output-dir>`.
- Каталог пакета создаётся при необходимости; относительные пути внутри пакета проверяются на
  безопасность (без абсолютных путей и `..`).
- При успехе в stdout печатается:
  ```
  Package exported to <output-dir> (<N> file(s)):
    <output-dir>/objects3d/<unit>.s3o
    ...
  ```
- Диагностики (включая предупреждения о минимальном UnitDef, отключённых объёмах, перезаписи,
  отсутствующих текстурах) — в stderr.
- Политика перезаписи Lua/модели описана в разделе 1.8.

Пример:

```bash
rmodel package tank.glb out/tank --name tank --side CORE --no-textures
```

Коды возврата: `0` успех, `1` ошибка импорта/экспорта/конфликт перезаписи, `2` ошибка
использования.

---

## 4. Команда `info`

```
rmodel info <file> [options]
```

Загружает `.s3o`, `.rmodel` или любой импортируемый формат и печатает:

- имя модели, файл, формат, `sourceFormat`;
- метаданные S3O: `radius`, `height`, `mid`, `autoFit`, `texture1`, `texture2`
  (для `.s3o` дополнительно `Version` из заголовка; для остальных форматов версия не выводится);
- статистику: число частей (с геометрией/markers/скрытых), вершины, треугольники, материалы,
  текстуры, анимации и ключи, оценка размера S3O и памяти;
- дерево частей: имя, `[root]`, `[unreachable]`, `id`, `verts`, `tris`, `offset`, `material`,
  `collision`, флаги `hidden`/`locked`/`marker`;
- материалы (diffuse/specular/shininess/opacity/colorTexture/otherTexture);
- текстуры (размер, формат, размер в байтах, исходный путь);
- коллизии/selection: тип, масштабы, смещения, ось, флаги `usePieceCollisionVolumes` и
  `usePieceSelectionVolumes`;
- анимации: имя, длительность, `loop`, число треков и ключей;
- сводку валидации (errors/warnings/infos) и список проблем.

Опции:

| Опция | Описание |
| --- | --- |
| `--json` | Печатать машиночитаемый JSON в stdout |
| `-h`, `--help` | Справка |

Структура JSON (`--json`): `file`, `name`, `format`, `sourceFormat`, `s3o` (`version` — null для
не-S3O, `radius`, `height`, `mid`, `autoFit`, `manualBounds`, `texture1`, `texture2`), `stats`,
`pieces` (вложенное дерево: `id`, `name`, `parent`, `vertices`, `triangles`, `offset`, `material`,
`materialIndex`, `collision`, `visible`, `locked`, `marker`, `children`; для отсутствующих/циклических
ссылок — `missing`/`cycle`), `materials`, `textures`, `collision` (`unit`, `selection`,
`usePieceCollisionVolumes`, `usePieceSelectionVolumes`), `exportSettings`, `animations`,
`validation` (`ok`, `errors`, `warnings`, `infos`, `issues`).

Импорт `info` для не-S3O/не-rmodel форматов использует настройки импорта по умолчанию (без опций
`--unit`/`--axis` и т. п.); предупреждения импорта печатаются в stderr.

Коды возврата: `0` успех, `1` не удалось загрузить модель (в т. ч. для несуществующего файла или
неподдерживаемого расширения), `2` ошибка использования.

Пример:

```bash
rmodel info tank.s3o
rmodel info tank.rmodel --json > tank-info.json
```

---

## 5. Команда `validate`

```
rmodel validate <file> [options]
```

Загружает модель и проверяет:

1. `validateModel` — структурная и математическая валидация (иерархия, id, индексы, конечность
   чисел, материалы, коллизии, анимации, ключи S3O, дубликаты имён и т. п.);
2. совместимость с экспортом S3O — запускает `s3o::exportModel` и добавляет его диагностики
   (код `s3o.export`), не записывая файл;
3. диагностики импорта/загрузки (код `import`).

Повторяющиеся сообщения дедуплицируются. Для `validate` загрузка `.s3o`/`.rmodel`/импортируемых
файлов использует `loadModelFile` (для `.rmodel` ошибки чтения — ошибка загрузки; для импортируемых
форматов — настройки импорта по умолчанию).

Опции:

| Опция | Описание |
| --- | --- |
| `--strict` | Считать предупреждения ошибками (влияет на `ok` и код возврата) |
| `--json` | Машиночитаемый JSON в stdout |
| `-h`, `--help` | Справка |

Вывод без `--json`: список проблем в формате `[ERROR|WARN|INFO] <code>: <message> (piece N)`
либо `No validation issues found.`, затем строка
`Validation summary: E error(s), W warning(s), I info(s) - OK|FAILED`.

JSON при успешной загрузке: `file`, `ok`, `strict`, `errors`, `warnings`, `infos`, `issues`
(`[{severity: "error"|"warning"|"info", code, message, piece: <id|null>}]`). При ошибке загрузки —
`{"file": ..., "ok": false, "error": ...}` и диагностики в stderr.

Коды возврата:

| Код | Условие |
| --- | --- |
| `0` | Нет ошибок (и нет предупреждений при `--strict`) |
| `1` | Есть ошибки валидации, либо предупреждения при `--strict`, либо не удалось загрузить файл |
| `2` | Ошибка использования |

Примеры:

```bash
rmodel validate tank.s3o
rmodel validate tank.rmodel --strict --json
```

---

## 6. Команда `optimize`

```
rmodel optimize <input> [output] [options]
```

Импортирует `<input>` (`.s3o`, `.rmodel`, `.obj`, `.fbx`, `.stl`, `.gltf`, `.glb`, `.dae`),
оптимизирует модель и сохраняет результат в `<output>` (`.s3o` или `.rmodel`).

- Если `<output>` опущен, вход перезаписывается на месте; это разрешено только для входов
  `.s3o` и `.rmodel` (для остальных форматов `<output>` обязателен — код `2`).
- Выходной `.lua` отклоняется; расширение выхода должно быть `.s3o` или `.rmodel`.
- Если выход существует, не совпадает лексически со входом и не задан `--overwrite` — ошибка `1`
  до импорта. In-place оптимизация всегда разрешена.
- Входные `.rmodel`/`.s3o` загружаются как проекты/S3O с настройками импорта по умолчанию; для
  импортируемых форматов опции `--unit`/`--axis` и т. п. в `optimize` не предусмотрены.

Опции оптимизации (значения по умолчанию соответствуют `OptimizeOptions` в
`src/optimization/Optimizer.h`):

| Опция | Описание |
| --- | --- |
| `--no-weld` | Отключить сварку вершин (по умолчанию включена) |
| `--no-degenerate` | Не удалять вырожденные треугольники (по умолчанию удаляются) |
| `--no-unused` | Не удалять неиспользуемые вершины (по умолчанию удаляются) |
| `--no-reorder` | Не перестраивать/не переупорядочивать индексы (по умолчанию включено) |
| `--recompute-normals` | Пересчитать гладкие нормали вершин |
| `--merge` (алиасы `--merge-compatible`, `--merge-pieces`) | Объединять совместимые соседние меши (листья с общим материалом, не затронутые анимацией/маркерами/блокировками/различиями видимости) |
| `--optimize-textures` (алиас `--textures`) | Уменьшить текстуры до `--max-texture-size` (можно указать размер сразу: `--textures 512` или `--textures=512`) |
| `--max-texture-size <N>` | Максимальный размер текстуры, целое `1..65536`; также включает оптимизацию текстур (по умолчанию `1024`) |
| `--remove-unused-textures` | Удалить текстуры, на которые не ссылаются материалы |
| `--lod <ratio> <path>` | Дополнительно сохранить упрощённую копию (`makeSimplifiedCopy`), `0 < ratio < 1`; `<path>` — `.s3o` или `.rmodel` |
| `--overwrite` | Перезаписывать существующие выходной и LOD-файлы |
| `-h`, `--help` | Справка |

Поведение `--lod`:

- Требуются два значения: `ratio` (строго между 0 и 1) и `path` (не `.lua`, `.s3o`/`.rmodel`).
- `path` должен лексически отличаться от входа и от основного выхода, иначе код `2`.
- Если LOD-файл существует и нет `--overwrite` — ошибка `1` до импорта.
- Упрощается каждая часть с числом треугольников ≥ 4; целевое число треугольников —
  `round(original * ratio)` (не менее 1); для частей < 4 треугольников и marker-частей упрощение
  не применяется. Упрощённая копия сохраняется **отдельным файлом**; автоматическая поддержка LOD
  в Recoil не заявляется (диагностика `[INFO]` напоминает, что это отдельная модель).
- При `ratio >= 1` копия возвращается без изменений; CLI допускает только `0 < ratio < 1`.

Вывод:

- В stdout — отчёт оптимизации:
  ```
  Optimization report:
    Pieces: A -> B
    Vertices: A -> B
    Triangles: A -> B
    Degenerate triangles removed: N
    Textures optimized: N
    Textures removed: N
  Optimized model saved to: <output>
  ```
  При `--lod` дополнительно печатается `LOD simplified copy: <path>`, целевой и фактический
  коэффициент, количество частей/вершин/треугольников до и после.
- Диагностики оптимизации, LOD и экспорта — в stderr.

Коды возврата: `0` успех, `1` ошибка импорта/оптимизации/экспорта/существующий файл без
`--overwrite`, `2` ошибка использования (включая неверные `ratio`/размеры/пути).

Примеры:

```bash
# Оптимизация .s3o на месте (сварка, удаление вырожденных/неиспользуемых вершин, reorder)
rmodel optimize tank.s3o

# Импорт OBJ в новый S3O с объединением совместимых мешей и LOD-копией 0.5
rmodel optimize tank.obj tank.s3o --merge --lod 0.5 tank_lod1.s3o

# Проект .rmodel: текстуры до 512, удалить неиспользуемые, перезаписать
rmodel optimize tank.rmodel out/tank.rmodel --textures 512 --remove-unused-textures --overwrite
```

---

## 7. Команда `batch`

```
rmodel batch <input-dir> <output-dir> [options]
```

Рекурсивно обходит `<input-dir>`, находит поддерживаемые модели в детерминированном
отсортированном порядке (по относительному пути) и импортирует их, сохраняя относительную
структуру каталогов в `<output-dir>`. Имена выходных файлов: `<stem>.s3o` (по умолчанию) или
`<stem>.rmodel` с `--format rmodel`.

Опции:

| Опция | Описание |
| --- | --- |
| `--format <s3o|rmodel>` | Выходной формат (по умолчанию `s3o`; регистр не важен, ведущая точка допускается) |
| `--overwrite` | Перезаписывать существующие выходные файлы; иначе они пропускаются |
| общие опции импорта (раздел 1.6) | Применяются ко всем файлам |
| `-h`, `--help` | Справка |

Поведение:

- Требуется ровно два позиционных аргумента. `<input-dir>` должен существовать и быть каталогом;
  `<output-dir>` создаётся (если существует и не каталог — ошибка `1`).
- Если `<output-dir>` вложен во `<input-dir>` (и не совпадает с ним), при сканировании этот
  подкаталог пропускается.
- Поддерживаемые расширения: `.s3o`, `.rmodel`, `.obj`, `.fbx`, `.stl`, `.gltf`, `.glb`, `.dae`.
  Файлы с другими расширениями считаются `skipped` (в stderr — `[INFO] <файл>: skipped (unsupported
  file type)`).
- Если целевой файл уже существует и нет `--overwrite`, файл пропускается (`skipped`, в stderr —
  `[WARN] ... output exists ...`).
- Если два исходных файла в одном каталоге дают одно и то же имя цели (например, `a.obj` и
  `a.fbx` → `a.s3o`), второй помечается ошибкой `duplicate output target` (`failed`).
- Ошибка импорта/экспорта одного файла не останавливает пакет: файл помечается `failed`, обработка
  продолжается. Диагностики печатаются в stderr с указанием относительного пути.
- Для каждого файла имя модели/юнита — stem целевого файла (та же санитизация, что в `convert`).
  Пакетный экспорт создаёт только `.s3o` или `.rmodel` (не полный Recoil-пакет).
- В stdout печатается итог:
  `Batch summary: <converted> converted, <skipped> skipped, <failed> failed (<total> file(s))`.

Коды возврата:

| Код | Условие |
| --- | --- |
| `0` | Ни один файл не упал (пропуски допустимы) |
| `1` | Хотя бы один файл `failed`, либо ошибка входного/выходного каталога или сканирования |
| `2` | Ошибка использования (аргументы/опции) |

Примеры:

```bash
# Все поддерживаемые модели из models/ в build/models-s3o/ (рекурсивно)
rmodel batch models build/models-s3o

# Конвертация в проекты .rmodel с перезаписью, текстуры не загружать
rmodel batch models build/models-rmodel --format rmodel --overwrite --no-textures
```

---

## 8. Типичные сценарии

```bash
# 1. Импорт и проверка
rmodel convert tank.fbx tank.rmodel --axis z-up-to-y-up
rmodel info tank.rmodel
rmodel validate tank.rmodel --strict

# 2. Оптимизация и LOD
rmodel optimize tank.rmodel tank_opt.rmodel --merge --optimize-textures 1024
rmodel optimize tank.rmodel --lod 0.5 tank_lod1.rmodel --overwrite

# 3. Экспорт в игру
rmodel package tank_opt.rmodel out/tank --name tank --side ARM

# 4. Массовая конвертация
rmodel batch incoming/ converted/
```

## 9. Связанные документы

- [S3O_AND_RECOIL.md](S3O_AND_RECOIL.md) — формат S3O, Lua-контракт и ограничения Recoil.
- [PROJECT_FORMAT.md](PROJECT_FORMAT.md) — `.rmodel` и встраивание текстур.
- [ARCHITECTURE.md](ARCHITECTURE.md) — модули `rme_core` и CLI.
- [VERIFICATION.md](VERIFICATION.md) — что проверяется автоматически и известные ограничения.
