# Windows: сборка MSYS2 и развёртывание

Инструкция описывает сборку Recoil Model Editor в MSYS2 (MINGW64 или UCRT64) и создание
портативного каталога с развёрнутыми Qt-DLL через `windeployqt`. Скрипт
`scripts/package-windows.ps1` автоматизирует эти шаги (best effort; в Linux-окружении разработки
он **не запускался** — проверьте результат на Windows).

## 1. Пакеты MSYS2

Установите тулчейн и зависимости (пример для MINGW64; для UCRT64 замените префикс
`mingw-w64-x86_64-` на `mingw-w64-ucrt-x86_64-`, а среду — на `UCRT64`):

```bash
pacman -S --needed \
    mingw-w64-x86_64-gcc \
    mingw-w64-x86_64-cmake \
    mingw-w64-x86_64-ninja \
    mingw-w64-x86_64-qt6-base \
    mingw-w64-x86_64-assimp \
    mingw-w64-x86_64-glm \
    mingw-w64-x86_64-nlohmann-json \
    mingw-w64-x86_64-zlib
```

CMake ищет зависимости в префиксе MSYS2 (`/mingw64` или `/ucrt64`) автоматически. Требуется
Qt ≥ 6.5 (`qt6-base` в актуальном MSYS2 соответствует этому требованию). Утилита развёртывания
Qt может называться `windeployqt` или `windeployqt6` (скрипт
`scripts/package-windows.ps1` ищет оба имени); если её нет в `PATH`, установите пакет с
Qt6-инструментами (`pacman -F windeployqt.exe` / `pacman -F windeployqt6.exe` подскажет точное
имя пакета в вашей версии MSYS2).

Запускайте команды из оболочки **MSYS2 MINGW64** (или UCRT64), а не из cmd/PowerShell вне
окружения MSYS2: компилятор, CMake-конфигурации и DLL должны быть из одного префикса.

## 2. Ручная сборка

```bash
cd /c/path/to/RecoilModelEditor
cmake -S . -B build-windows -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DRME_BUILD_GUI=ON \
    -DRME_BUILD_CLI=ON \
    -DRME_BUILD_TESTS=OFF
cmake --build build-windows --parallel
```

На Windows собираются GUI и CLI. Автоматические тесты пока используют POSIX-обвязку
(`fork`/`poll`/`waitpid`) и собираются/запускаются в Linux-конфигурациях; поэтому
`RME_BUILD_TESTS` по умолчанию отключён на Windows.

Бинарники при генераторе Ninja:

- `build-windows/recoil-model-editor.exe` (GUI; цель `WIN32`, без консольного окна);
- `build-windows/rmodel.exe` (CLI).

Если GUI не запускается из-за отсутствующих DLL Qt, запустите `windeployqt` (раздел 3) или
добавьте `C:\msys64\mingw64\bin` в `PATH`.

## 3. Развёртывание с `windeployqt`

Установка staging-дерева и развёртывание Qt:

```bash
cmake --install build-windows --prefix stage
windeployqt --release --no-translations --dir stage/bin stage/bin/recoil-model-editor.exe
# если в вашем MSYS2 утилита называется windeployqt6:
# windeployqt6 --release --no-translations --dir stage/bin stage/bin/recoil-model-editor.exe
```

- `windeployqt` копирует рядом с `recoil-model-editor.exe` необходимые Qt-DLL (`Qt6Core.dll`,
  `Qt6Gui.dll`, `Qt6Widgets.dll`, `Qt6OpenGL.dll`, `Qt6OpenGLWidgets.dll`, `Qt6Concurrent.dll`),
  плагины (`platforms/qwindows.dll`, `styles/`, `imageformats/` при необходимости и т. п.).
- **`rmodel.exe`** не зависит от Qt; `windeployqt` его не обрабатывает. Он линкуется с Assimp,
  zlib и runtime MinGW. Убедитесь, что в `stage/bin` лежат `libassimp*.dll`, `libgcc_s_seh-1.dll`,
  `libstdc++-6.dll`, `libwinpthread-1.dll` (и при необходимости `zlib1.dll`) — `windeployqt`
  копирует runtime компилятора не всегда, а Assimp не копирует вовсе. Проще всего скопировать
  нужные DLL из `C:\msys64\mingw64\bin`.
- Если целевые машины без MSVC-распространяемых компонентов, при необходимости включите
  программный рендерер OpenGL (`opengl32sw.dll`, поставляется Qt) или убедитесь в наличии
  драйверов OpenGL 3.3 Core.
- Для отладочной сборки используйте `windeployqt --debug` и отдельный staging-каталог.

Проверка после развёртывания:

```powershell
.\stage\bin\recoil-model-editor.exe
.\stage\bin\rmodel.exe --help
.\stage\bin\rmodel.exe --version
```

## 4. Скрипт `scripts/package-windows.ps1`

Скрипт (PowerShell 5+/7+) запускается в окружении MSYS2, где в `PATH` есть `cmake`, `ninja`,
`windeployqt` (или `windeployqt6`):

```powershell
pwsh -File scripts/package-windows.ps1
# или с опциями:
pwsh -File scripts/package-windows.ps1 -BuildDir build-windows -DistDir dist
```

Параметры: `-BuildDir` (по умолчанию `build-windows`), `-DistDir` (по умолчанию `dist`),
`-BuildType` (по умолчанию `Release`), `-Version` (по умолчанию из `CMakeLists.txt`;
допускается `v1.2.3` или `1.2.3`), `-SkipConfigure`.

Что делает скрипт:

1. Проверяет наличие `cmake`, `ninja`, `windeployqt`/`windeployqt6` и определяет версию проекта.
2. Конфигурирует `build-windows` с `-G Ninja -DCMAKE_BUILD_TYPE=Release -DRME_BUILD_GUI=ON
   -DRME_BUILD_CLI=ON -DRME_BUILD_TESTS=OFF`, собирает проект.
3. Удаляет прошлый `dist/RecoilModelEditor-v<version>-windows-<arch>/`, выполняет
   `cmake --install <build> --prefix <stage>`.
4. Запускает `windeployqt` (или `windeployqt6`) `--release --no-translations --dir <stage>/bin
   <stage>/bin/recoil-model-editor.exe`, копирует runtime DLL MinGW и транзитивные зависимости
   `libassimp*.dll`/`libminizip*.dll`/`libzlib*.dll` и т. п. из префикса MSYS2.
5. Копирует `QUICKSTART.md`, `THIRD_PARTY_NOTICES.md`, `README.md`/`README.ru.md` (при наличии),
   `docs/*.md`, `WINDOWS_PACKAGING.md`, создаёт `BUILD_INFO.txt` и проверяет обязательные файлы.
6. Упаковывает staging-каталог в
   `dist/RecoilModelEditor-v<version>-windows-<arch>.zip` через `Compress-Archive`.

Ограничения скрипта:

- MSI/NSIS-инсталлятор, ярлыки меню «Пуск», подпись кода (Authenticode) и автообновление **не
  реализованы**.
- Скрипт не тестировался в среде разработки (Linux). Возможны отличия в именах DLL/путях
  MSYS2; при ошибке развёртывания проверьте состав `stage/bin` вручную (см. раздел 3).
- Desktop-файл, AppStream-метаданные и SVG-иконка относятся к Linux-интеграции; для Windows они
  не используются (иконка GUI встроена в ресурсы Qt-приложения).

CI: `.github/workflows/release.yml` по тегу `vMAJOR.MINOR.PATCH` запускает этот скрипт в
`windows-latest` с MSYS2 MINGW64 (пакеты ставятся через `msys2/setup-msys2`) и загружает
полученный ZIP как артефакт. Задание CI на Windows локально не проверялось; автоматические
тесты в нём не запускаются (они выполняются в Linux-задании).

## 5. Структура портативного пакета (ожидаемая)

```
RecoilModelEditor-v<version>-windows-<arch>/
├── bin/
│   ├── recoil-model-editor.exe
│   ├── rmodel.exe
│   ├── Qt6*.dll, platforms/, styles/, ...   # windeployqt
│   └── libassimp*.dll, libminizip*.dll, libzlib*.dll, libgcc_s_seh-1.dll, libstdc++-6.dll, libwinpthread-1.dll, ...
├── docs/*.md
├── README.md
├── README.ru.md              # если присутствует в репозитории
├── QUICKSTART.md
├── THIRD_PARTY_NOTICES.md
├── WINDOWS_PACKAGING.md
└── BUILD_INFO.txt
```
