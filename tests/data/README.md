# Test data

This directory contains small fixtures (binary and ASCII) used by the GoogleTest suite.
All other import/export fixtures (OBJ/MTL, glTF/GLB, DAE, STL, TGA/BMP/DDS,
textures, packages) are generated in-memory or in temporary directories by the
tests themselves.

| File | Source | License / notes |
| --- | --- | --- |
| `box.fbx` | Assimp test models: `https://raw.githubusercontent.com/assimp/assimp/master/test/models/FBX/box.fbx` | Assimp repository test asset from `test/models/` (covered by Assimp's BSD-3-Clause license; see `THIRD_PARTY_NOTICES.md`). Binary FBX cube, 12 triangles. |
| `Spider_ascii.stl` | Assimp test models: `https://raw.githubusercontent.com/assimp/assimp/master/test/models/STL/Spider_ascii.stl` | Assimp repository test asset from `test/models/` (covered by Assimp's BSD-3-Clause license; see `THIRD_PARTY_NOTICES.md`). ASCII STL, 1368 triangles. |
| `Spider_binary.stl` | Assimp test models: `https://raw.githubusercontent.com/assimp/assimp/master/test/models/STL/Spider_binary.stl` | Assimp repository test asset from `test/models/` (covered by Assimp's BSD-3-Clause license; see `THIRD_PARTY_NOTICES.md`). Binary equivalent of the ASCII spider model. |
| `tiny.jpg` | Generated locally with ImageMagick (`convert -size 8x8 xc:'rgb(220,30,40)' -quality 95 tiny.jpg`) | Solid reddish 8x8 baseline JPEG used to exercise JPEG decoding. No third-party content. |

The Assimp files are downloaded once and checked in so tests never require
network access at runtime.
