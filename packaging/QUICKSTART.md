# Recoil Model Editor — краткая инструкция

## Linux x86_64

Архив `RecoilModelEditor-vX.Y.Z-linux-x86_64.tar.gz` — переносимое дерево `usr/`, а не
AppImage. На системе должны быть установлены Qt 6 ≥ 6.5 (модули Widgets, OpenGL,
OpenGLWidgets, Concurrent), Assimp, GLM, nlohmann-json, zlib и драйвер OpenGL 3.3 Core;
общие библиотеки в архив не входят.

```bash
tar -xzf RecoilModelEditor-vX.Y.Z-linux-x86_64.tar.gz
./RecoilModelEditor-vX.Y.Z-linux-x86_64/usr/bin/recoil-model-editor
./RecoilModelEditor-vX.Y.Z-linux-x86_64/usr/bin/rmodel --help
```

`rmodel` не требует Qt и OpenGL. Для установки в систему скопируйте содержимое `usr/` в `/`
(например, `sudo cp -a .../usr/. /usr/`); файлы рабочего стола и иконка находятся в `usr/share/`.

## Windows x86_64

Архив `RecoilModelEditor-vX.Y.Z-windows-x86_64.zip` — портативный каталог. Распакуйте его и
запустите:

```powershell
.\RecoilModelEditor-vX.Y.Z-windows-x86_64\bin\recoil-model-editor.exe
.\RecoilModelEditor-vX.Y.Z-windows-x86_64\bin\rmodel.exe --help
```

Qt 6 и runtime-библиотеки MinGW/Assimp развёрнуты рядом с исполняемыми файлами. Для GUI нужен
драйвер OpenGL 3.3 Core.

## Контрольные суммы и лицензии

Файл `RecoilModelEditor-vX.Y.Z-SHA256SUMS.txt` лежит рядом с архивами в Release. Проверка:

```bash
sha256sum -c RecoilModelEditor-vX.Y.Z-SHA256SUMS.txt
```

Сторонние компоненты и их лицензии перечислены в `THIRD_PARTY_NOTICES.md` (также в
`usr/share/doc/RecoilModelEditor/` в Linux-архиве). Лицензия самого проекта пока не выбрана.
