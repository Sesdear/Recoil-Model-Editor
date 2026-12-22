# Third-Party Notices

The Recoil Model Editor project itself currently has **no license file selected**
(there is no `LICENSE` file at the repository root). This document only lists the
third-party components used by the project and the licenses/notices that apply to
them. It does not grant a license for the project's own code and assets, and it is
**not legal advice**; consult the upstream license texts and, if needed, a lawyer.

The project is built with CMake and uses the components below. Some are bundled in
the repository (`third_party/stb`), others are resolved by the build system as
external packages, and some are used only for tests.

## Components

| Component | Version / usage | Copyright / author | License | Source URL |
| --- | --- | --- | --- | --- |
| stb_image | v2.34; bundled `third_party/stb/stb_image.h`; texture decoding in `src/materials/Texture.cpp` | Sean Barrett and stb contributors | Public domain **or** MIT (dual license, choose either) | https://github.com/nothings/stb |
| stb_image_write | v1.19; bundled `third_party/stb/stb_image_write.h`; texture encoding in `src/materials/Texture.cpp` | Sean Barrett and stb contributors | Public domain **or** MIT (dual license, choose either) | https://github.com/nothings/stb |
| Qt 6 | >= 6.5; `Widgets`, `OpenGL`, `OpenGLWidgets`, `Concurrent` for the GUI; `Test` for GUI tests | The Qt Company Ltd. and contributors | LGPL-3.0 / GPL-3.0 / commercial (Qt licensing) | https://www.qt.io/ |
| Assimp (Open Asset Import Library) | External package via `find_package(assimp CONFIG)`; model import in `src/importers/Importers.cpp` | assimp team and contributors | BSD-3-Clause | https://github.com/assimp/assimp |
| GLM (OpenGL Mathematics) | External package via `find_package(glm CONFIG)`; header-only math used throughout the core | G-Truc Creation (Christophe Riccio) | MIT (also offered under the "Happy Bunny License", a modified MIT license) | https://github.com/g-truc/glm |
| nlohmann/json | External package via `find_package(nlohmann_json CONFIG)`; project JSON I/O in `src/project/ProjectIO.cpp` | Niels Lohmann | MIT | https://github.com/nlohmann/json |
| GoogleTest | Test-only dependency via `find_package(GTest CONFIG)` | Google LLC and contributors | BSD-3-Clause | https://github.com/google/googletest |
| zlib | External package via `find_package(ZLIB REQUIRED)`; ZIP compression in `src/project/ZipArchive.cpp` | Jean-loup Gailly and Mark Adler (zlib); zlib-ng contributors where zlib-ng is used as the compatible implementation | zlib License | https://zlib.net/ / https://github.com/zlib-ng/zlib-ng |
| Assimp test models | `box.fbx`, `Spider_ascii.stl`, `Spider_binary.stl` in `tests/data` (from Assimp `test/models/`, not `test/models-nonbsd/`) | Assimp contributors / original model authors | BSD-3-Clause (Assimp repository license applies to `test/models/`; `test/models-nonbsd/` is excluded upstream) | https://github.com/assimp/assimp/tree/master/test/models |
| tiny.jpg | Generated locally with ImageMagick; solid 8x8 JPEG test fixture | N/A | No third-party content | N/A |

Notes:

- **Qt 6** is linked dynamically (the CMake targets `Qt6::*` resolve to shared
  libraries). LGPL-3.0 use has obligations: keep the license notices, allow the
  user to replace/relink the Qt libraries, do not statically link without a
  commercial license or GPL compliance, and check the exact terms of the Qt
  version and modules you distribute. Distributors must verify the licenses of
  their Qt packages.
- **OpenGL** is used through Qt's OpenGL classes (`QOpenGLWidget`,
  `QOpenGLFunctions_3_3_Core`); no Khronos OpenGL headers are bundled in this
  repository. The OpenGL implementation and GPU driver come from the operating
  system/vendor, not from this project.
- **zlib**: on some distributions (for example Fedora) the `ZLIB::ZLIB` package is
  provided by zlib-ng in zlib-compatible mode. Both are covered by the zlib
  License; check the license file of the installed package.
- **Test assets**: see `tests/data/README.md`. The three Assimp models are checked
  in so tests do not need network access. They come from Assimp `test/models/`
  (`FBX/box.fbx`, `STL/Spider_ascii.stl`, `STL/Spider_binary.stl`). The Assimp
  `LICENSE` applies BSD-3-Clause to the repository except the separate
  `test/models-nonbsd` folder; these fixtures are not from that excluded folder
  and are redistributed with the Assimp notice above.

## Full license texts and required notices

Copyright years below reflect the upstream texts at the time of writing. The
exact copyright line can differ in the version shipped by your distribution; the
`LICENSE` file of the installed component is authoritative.

### stb_image and stb_image_write (dual license)

From the headers in `third_party/stb/`:

```
------------------------------------------------------------------------------
This software is available under 2 licenses -- choose whichever you prefer.
------------------------------------------------------------------------------
ALTERNATIVE A - MIT License
Copyright (c) 2017 Sean Barrett
Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
------------------------------------------------------------------------------
ALTERNATIVE B - Public Domain (www.unlicense.org)
This is free and unencumbered software released into the public domain.
Anyone is free to copy, modify, publish, use, compile, sell, or distribute this
software, either in source code form or as a compiled binary, for any purpose,
commercial or non-commercial, and by any means.
In jurisdictions that recognize copyright laws, the author or authors of this
software dedicate any and all copyright interest in the software to the public
domain. We make this dedication for the benefit of the public at large and to
the detriment of our heirs and successors. We intend this dedication to be an
overt act of relinquishment in perpetuity of all present and future rights to
this software under copyright law.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
------------------------------------------------------------------------------
```

### Assimp (BSD-3-Clause)

The Assimp `LICENSE` (main library terms) reads, in substance:

```
Open Asset Import Library (assimp)

Copyright (c) 2006-2026, assimp team
All rights reserved.

Redistribution and use of this software in source and binary forms,
with or without modification, are permitted provided that the
following conditions are met:

* Redistributions of source code must retain the above
  copyright notice, this list of conditions and the
  following disclaimer.

* Redistributions in binary form must reproduce the above
  copyright notice, this list of conditions and the
  following disclaimer in the documentation and/or other
  materials provided with the distribution.

* Neither the name of the assimp team, nor the names of its
  contributors may be used to endorse or promote products
  derived from this software without specific prior
  written permission of the assimp team.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

The upstream `LICENSE` also contains an exception for `test/models-nonbsd`
(models with separate copyright holders) and a Poly2Tri notice (reproduced
below). See the `LICENSE` file of the Assimp version you use.

#### Poly2Tri notice included with Assimp

```
Poly2Tri Copyright (c) 2009-2010, Poly2Tri Contributors
http://code.google.com/p/poly2tri/

All rights reserved.
Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

* Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.
* Redistributions in binary form must reproduce the above copyright notice, this
  list of conditions and the following disclaimer in the documentation and/or
  other materials provided with the distribution.
* Neither the name of Poly2Tri nor the names of its contributors may be used to
  endorse or promote products derived from this software without specific prior
  written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### GLM (MIT; also Happy Bunny License)

```
The MIT License

Copyright (c) 2005 - G-Truc Creation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

Upstream also offers the "Happy Bunny License" (a modified MIT license that adds
a restriction against military use); either license may be chosen.

### nlohmann/json (MIT)

```
MIT License

Copyright (c) 2013-2026 Niels Lohmann

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### GoogleTest (BSD-3-Clause)

```
Copyright 2008, Google Inc.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

    * Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.
    * Redistributions in binary form must reproduce the above
copyright notice, this list of conditions and the following disclaimer
in the documentation and/or other materials provided with the
distribution.
    * Neither the name of Google Inc. nor the names of its
contributors may be used to endorse or promote products derived from
this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### zlib (zlib License)

```
Copyright (C) 1995-2026 Jean-loup Gailly and Mark Adler

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.

  Jean-loup Gailly        Mark Adler
```

### Qt 6

Qt is not bundled in this repository; it is a build/runtime dependency. Qt 6 is
available under LGPL-3.0, GPL-3.0 or a commercial license (module-dependent).
The full LGPL-3.0 and GPL-3.0 texts are not reproduced here; see
https://www.qt.io/licensing/ and the license files shipped with your Qt
installation.

## Project assets (icons, screenshots, packaging)

- No copyright, SPDX or license headers were found in `resources/icons/*.svg`,
  `resources/icons/*.png`, `resources/resources.qrc`,
  `packaging/icons/recoil-model-editor.svg`, or the desktop/metainfo files.
- The screenshots in `docs/screenshots/` are documented in
  `docs/screenshots/README.md` as captures of the running application.
- These assets appear to be project-origin, but no explicit license or
  attribution is embedded. They are covered by whatever license the project
  owner chooses for the project, which is currently undecided.

## Packaging metadata

`packaging/io.github.recoil_model_editor.RecoilModelEditor.metainfo.xml`
currently contains `<project_license>LicenseRef-proprietary</project_license>`
as a placeholder (plus `<metadata_license>CC0-1.0</metadata_license>` for the
metadata file itself). It should be updated to the correct SPDX identifier once
the project license is chosen. This notice file does not select a license for
the project.
