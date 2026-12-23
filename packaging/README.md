# Упаковка и интеграция в рабочий стол

Каталог содержит файлы интеграции для Linux-дистрибутивов и исходники для сборки портативного
Windows-пакета. Скрипты и CPack используют штатные цели CMake (`cmake --install`).

## Содержимое каталога

| Файл | Назначение |
| --- | --- |
| `recoil-model-editor.desktop` | Desktop Entry (`Exec=recoil-model-editor`, `Icon=recoil-model-editor`, `Categories=Graphics;3DGraphics;Development;`) |
| `icons/recoil-model-editor.svg` | Scalable-иконка приложения (изометрический куб с осями), устанавливается в `hicolor/scalable/apps` |
| `io.github.recoil_model_editor.RecoilModelEditor.metainfo.xml` | AppStream-метаданные (`component type="desktop-application"`, `launchable` = desktop-id, `<binary>recoil-model-editor</binary>`) |
| `QUICKSTART.md` | Короткая инструкция по распаковке, запуску и проверке контрольных сумм; копируется в корень архивов |
| `windows/README.md` | Сборка и развёртывание в Windows (MSYS2 + `windeployqt`) |

Скрипты упаковки находятся в `scripts/`:

- `scripts/package-linux.sh` — сборка Release, тесты (опционально), staging в `dist/` и `tar.gz`;
- `scripts/package-windows.ps1` — best-effort сборка и портативный ZIP для Windows (в этом
  Linux-окружении не запускался, см. `windows/README.md`).

## Linux

### Требования

- CMake ≥ 3.24, Ninja (желательно), компилятор C++20 (GCC или Clang);
- Qt 6 ≥ 6.5 (`Widgets`, `OpenGL`, `OpenGLWidgets`, `Concurrent`, `Qt6::OpenGL`), OpenGL;
- Assimp, GLM, nlohmann-json, zlib, GoogleTest (для тестов).

Пример установки в Fedora:

```bash
sudo dnf install gcc-c++ cmake ninja-build qt6-qtbase-devel assimp-devel glm-devel \
    gtest-devel json-devel zlib-devel mesa-libGL-devel
```

Имена пакетов в других дистрибутивах могут отличаться. Если зависимости лежат в нестандартном
префиксе, передайте CMake-аргументы после `--` (см. ниже) или через переменную `CMAKE_ARGS`.

### `scripts/package-linux.sh`

```bash
scripts/package-linux.sh [options] [-- <extra cmake configure args>]
```

Шаги скрипта:

1. Разбор версии из `project(... VERSION ...)` в `CMakeLists.txt` (или `--version`).
2. Конфигурация Release с `-DRME_BUILD_GUI=ON -DRME_BUILD_CLI=ON -DRME_BUILD_TESTS=ON`
   (генератор `Ninja`, если `ninja` доступен в `PATH`).
3. Сборка `cmake --build <build-dir> --parallel <jobs>`.
4. `ctest --test-dir <build-dir> --output-on-failure`, если не указан `--skip-tests`.
5. Очистка/создание каталога `dist/RecoilModelEditor-v<version>-linux-<arch>/` и установка:
   `cmake --install <build-dir> --prefix <stage>/usr`.
6. Копирование desktop-файла, иконки, metainfo, `QUICKSTART.md` и `THIRD_PARTY_NOTICES.md` в
   корень архива и в `usr/share/...`, а также документации в `usr/share/doc/RecoilModelEditor/`.
7. Создание архива `dist/RecoilModelEditor-v<version>-linux-<arch>.tar.gz`.

Опции: `--build-dir DIR` (по умолчанию `build-release`), `--dist-dir DIR` (по умолчанию `dist`),
`--version VER`, `--build-type TYPE` (по умолчанию `Release`), `--jobs N`, `--skip-tests`,
`--keep-stage` (не пересоздавать существующий staging-каталог), `-h`/`--help`.
Переменные окружения: `CMAKE_ARGS` (доп. аргументы configure, разделяются пробелами), `CTEST_ARGS`,
`CC`/`CXX`.

Пример с зависимостями в отдельном префиксе:

```bash
scripts/package-linux.sh --skip-tests -- \
    -DCMAKE_PREFIX_PATH=/opt/rme-deps/usr
```

Пример с зависимостями в отдельном префиксе/sysroot:

```bash
scripts/package-linux.sh --build-dir build-pkg --skip-tests -- \
    -DCMAKE_PREFIX_PATH=/opt/rme-sysroot/usr \
    -DCMAKE_BUILD_RPATH=/opt/rme-sysroot/usr/lib64 \
    -DCMAKE_INSTALL_RPATH=/opt/rme-sysroot/usr/lib64 \
    -DCMAKE_EXE_LINKER_FLAGS=-L/opt/rme-sysroot/usr/lib64
```

Замените `/opt/rme-sysroot` на фактический префикс вашего sysroot.

### Состав staging-дерева

```
RecoilModelEditor-v<version>-linux-<arch>/
├── QUICKSTART.md
├── THIRD_PARTY_NOTICES.md
└── usr/
    ├── bin/
    │   ├── recoil-model-editor        # GUI (OpenGL 3.3 Core, Qt 6)
    │   └── rmodel                     # CLI (без Qt)
    └── share/
        ├── applications/recoil-model-editor.desktop
        ├── icons/hicolor/scalable/apps/recoil-model-editor.svg
        ├── metainfo/io.github.recoil_model_editor.RecoilModelEditor.metainfo.xml
        └── doc/RecoilModelEditor/
            ├── README.md              # устанавливается CMake (CMAKE_INSTALL_DOCDIR)
            ├── README.ru.md           # если присутствует в репозитории
            ├── THIRD_PARTY_NOTICES.md
            ├── QUICKSTART.md
            ├── PACKAGING.md
            ├── BUILD_INFO.txt
            └── docs/*.md
```

Распаковка и запуск без установки:

```bash
tar -xzf dist/RecoilModelEditor-v0.1.0-linux-x86_64.tar.gz
./RecoilModelEditor-v0.1.0-linux-x86_64/usr/bin/recoil-model-editor
./RecoilModelEditor-v0.1.0-linux-x86_64/usr/bin/rmodel --help
```

Для системной установки используйте нативный пакет (`sudo dnf install ./<имя>.rpm`
для Fedora или `sudo apt install ./<имя>.deb` для соответствующего Debian/Ubuntu).
Архив `tar.gz` предназначен только для распаковки в отдельный пользовательский каталог
и запуска от обычного пользователя.

**Не копируйте дерево `usr/` из архива в системный `/usr` и не распаковывайте архив в корень
файловой системы от root.** Это может перезаписать владельцев, права и SELinux-контексты
общих каталогов, включая `/usr/bin` и `/usr/share`, и нарушить загрузку ОС.

### Важные ограничения

- **Qt 6, Assimp и другие разделяемые библиотеки не встраиваются в архив.** На целевой системе
  должны быть установлены совместимые runtime-пакеты Qt 6 (`qt6-qtbase`, `qt6-qtbase-gui` и т. п.) и
  Assimp. Это переносимая установка в `usr/`-дерево, а не самодостаточный AppImage.
- Этот скрипт создаёт только staging-каталог и `tar.gz`. RPM, DEB и AppImage собирает отдельный release workflow (см. ниже). Flatpak, Snap и код-подпись не настроены.
- **MIME-тип `application/x-rmodel` не регистрируется** (в проекте нет `.rmodel`-ассоциации
  shared-mime-info), поэтому `MimeType=` в desktop-файле намеренно отсутствует.
- **Лицензия:** в репозитории нет файла `LICENSE`, основная лицензия проекта ещё не выбрана; в
  metainfo указан placeholder `LicenseRef-proprietary`. Сторонние компоненты и их лицензии
  перечислены в `THIRD_PARTY_NOTICES.md` (он также копируется в пакет, если присутствует). При
  выборе лицензии проекта замените `project_license` в metainfo на корректный SPDX-идентификатор.
- **Скриншоты и URL:** в metainfo нет `<screenshots>` и `<url type="homepage">`, так как реальные
  скриншоты и публичный URL проекта пока не добавлены (см. `docs/screenshots/README.md`).
  `appstreamcli validate --no-net` завершается с ненулевым кодом (3) из-за единственного
  предупреждения `url-homepage-missing` (структурных ошибок нет); `desktop-file-validate
  packaging/recoil-model-editor.desktop` завершается успешно (hint о двух основных категориях
  `Graphics`/`Development`, допустимо для приложений, размещаемых в нескольких разделах меню).

## Windows

Кратко: сборка в MSYS2 MINGW64/UCRT64, развёртывание Qt DLL через `windeployqt` и упаковка
портативного ZIP. Подробности, список пакетов и команды — в [windows/README.md](windows/README.md).

Скрипт `scripts/package-windows.ps1`:

- запускается из окружения MSYS2, где доступны `cmake`, `ninja`, `windeployqt`;
- конфигурирует `Release` с GUI и CLI (без тестов: тестовая обвязка пока требует POSIX),
  собирает, устанавливает в staging через `cmake --install --prefix`, разворачивает Qt рядом с
  `recoil-model-editor.exe` через `windeployqt`, копирует оставшиеся runtime DLL MinGW/Assimp
  (включая транзитивные зависимости по таблицам импорта PE), `QUICKSTART.md`,
  `THIRD_PARTY_NOTICES.md`, `README.md`/`README.ru.md` при наличии, `docs/*.md` и заметки по
  упаковке для Windows;
- создаёт `dist/RecoilModelEditor-v<version>-windows-<arch>.zip`.

Он **не проверялся** в текущей Linux-среде; MSI/NSIS-инсталлятор и подпись кода не
предусмотрены. При первом запуске на Windows проверьте наличие DLL (запустите `rmodel.exe --help`
и GUI) и при необходимости скопируйте недостающие DLL из `/mingw64/bin` вручную.

## CI и релизы

Файл `.github/workflows/release.yml` описывает релизный workflow GitHub Actions:

- запускается только по тегу вида `vMAJOR.MINOR.PATCH` (`v*.*.*` в триггере); тег
  дополнительно проверяется на соответствие `^v[0-9]+\.[0-9]+\.[0-9]+$`. Обычный push в ветку
  и Pull Request этот workflow не запускают;
- в контейнере `fedora:44` (Qt ≥ 6.5) собирает GUI+CLI+тесты, обязательно запускает CTest,
  упаковывает `RecoilModelEditor-vX.Y.Z-linux-x86_64.tar.gz` (`scripts/package-linux.sh`) и
  проверяет содержимое архива и запуск `rmodel --version`;
- на Windows (MSYS2 MINGW64) собирает и упаковывает
  `RecoilModelEditor-vX.Y.Z-windows-x86_64.zip` (`scripts/package-windows.ps1`), проверяет
  состав архива и запуск `rmodel.exe --version`; автоматические тесты выполняются в
  Linux-задании, поскольку тестовая обвязка использует POSIX API;
- создаёт `RecoilModelEditor-vX.Y.Z-SHA256SUMS.txt` для обоих архивов и публикует GitHub Release,
  связанный с отправленным тегом, через `gh release create --verify-tag`, прикрепляя оба архива
  и файл контрольных сумм. Задание публикации зависит от успешного завершения сборки, тестов,
  упаковки и checksums, поэтому при любой ошибке Release не создаётся.

Workflow не выполнялся в этой среде разработки: конфигурация CI и реальные сборки на
GitHub-hosted runners (особенно Windows) требуют проверки после первого запуска. Локально можно
выполнить Linux-часть: `scripts/package-linux.sh --build-dir build-pkg --dist-dir dist`.

## Проверка метаданных (Linux)

```bash
desktop-file-validate packaging/recoil-model-editor.desktop
appstreamcli validate --no-net packaging/io.github.recoil_model_editor.RecoilModelEditor.metainfo.xml
xmllint --noout packaging/io.github.recoil_model_editor.RecoilModelEditor.metainfo.xml
```

`desktop-file-validate` и `xmllint` в среде разработки завершаются с кодом `0` (с hint о
категориях). `appstreamcli` сообщает только предупреждение `url-homepage-missing` из-за
отсутствующего реального URL проекта.


## Автоматические сборки GitHub Releases (x86_64)

| Формат | Целевая система | Установка |
| --- | --- | --- |
| `*-fedora44-x86_64.rpm` | Fedora 44 | `sudo dnf install ./RecoilModelEditor-v0.1.0-fedora44-x86_64.rpm` |
| `*-debian13-x86_64.deb` | Debian 13 | `sudo apt install ./RecoilModelEditor-v0.1.0-debian13-x86_64.deb` |
| `*-ubuntu26.04-x86_64.deb` | Ubuntu 26.04 | `sudo apt install ./RecoilModelEditor-v0.1.0-ubuntu26.04-x86_64.deb` |
| `*-linux-x86_64.AppImage` | Linux x86_64 с glibc не старее Ubuntu 24.04 | `chmod +x RecoilModelEditor-v0.1.0-linux-x86_64.AppImage` и затем запуск файла |
| `*-windows-x86_64.zip` | Windows x86_64 (MSYS2 UCRT64) | Распакуйте и запустите `bin/recoil-model-editor.exe` |
| `*-linux-x86_64.tar.gz` | Совместимая система Fedora с установленными runtime-библиотеками | Распакуйте и запустите `usr/bin/recoil-model-editor` |

Нативные пакеты устанавливают редактор, CLI, desktop-файл, иконку и метаданные;
зависимости RPM/DEB определяются CPack с помощью инструментов дистрибутива.
RPM для Fedora не означает гарантированную совместимость с RHEL/Rocky/AlmaLinux.
AppImage содержит необходимые Qt 6.8.3 и прочие переносимые библиотеки; kernel,
системная glibc, драйвер OpenGL 3.3 и совместимый графический стек остаются
требованиями к хосту. На системах без FUSE можно использовать `--appimage-extract-and-run`.
Динамические библиотеки Qt можно заменить после извлечения AppImage. Исходный код Qt
6.8.3 доступен в [официальном архиве](https://download.qt.io/archive/qt/6.8/6.8.3/submodules/),
лицензионные сведения — в `THIRD_PARTY_NOTICES.md`.

`.github/workflows/release.yml` проверяет пакеты на PR с изменениями упаковки и
при ручном запуске (Actions → Release → Run workflow); такие запуски не публикуют релиз.
Для публикации сначала измените `project(... VERSION ...)` в CMakeLists.txt (если
выпускается новая версия), дождитесь зелёного CI, затем отправьте соответствующий
тег `vX.Y.Z`. Например, для версии 0.1.0:

```bash
git tag v0.1.0
git push origin v0.1.0
```

Публикация запускается только после успешных сборок, проверок архивов и SHA256.
Архивы и файл `*-SHA256SUMS.txt` находятся на странице GitHub Releases.
