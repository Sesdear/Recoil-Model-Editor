#include "materials/Texture.h"

#include "core/Model.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace rme {
namespace {

constexpr int kDefaultTileSize = 64;
constexpr int kMaxAtlasDimension = 16384;
constexpr uint64_t kMaxAtlasPixels = 128ull * 1024ull * 1024ull;

std::string firstErrorMessage(const std::vector<Diagnostic>& diags, const std::string& fallback) {
    for (const Diagnostic& d : diags) {
        if (d.severity == Severity::Error && !d.message.empty()) return d.message;
    }
    for (const Diagnostic& d : diags) {
        if (!d.message.empty()) return d.message;
    }
    return fallback;
}

uint8_t clampColorByte(float v) {
    if (!(v > 0.0f)) return 0; // also maps NaN to 0
    if (v >= 1.0f) return 255;
    return static_cast<uint8_t>(std::lround(v * 255.0f));
}

TextureImage makeSolidTile(const Vec3& color, float opacity) {
    TextureImage img;
    img.width = kDefaultTileSize;
    img.height = kDefaultTileSize;
    img.rgba.resize(static_cast<size_t>(kDefaultTileSize) * static_cast<size_t>(kDefaultTileSize) * 4u);
    const uint8_t r = clampColorByte(color.r);
    const uint8_t g = clampColorByte(color.g);
    const uint8_t b = clampColorByte(color.b);
    const uint8_t a = clampColorByte(opacity);
    for (size_t i = 0; i < img.rgba.size(); i += 4) {
        img.rgba[i + 0] = r;
        img.rgba[i + 1] = g;
        img.rgba[i + 2] = b;
        img.rgba[i + 3] = a;
    }
    return img;
}

int scaleDim(int original, double scale) {
    if (scale >= 1.0) return std::max(1, original);
    const double scaled = static_cast<double>(original) * scale;
    if (scaled <= 1.0) return 1;
    return std::max(1, static_cast<int>(std::floor(scaled)));
}

int nextPowerOfTwo(int value) {
    int p = 1;
    while (p < value) p <<= 1;
    return p;
}

int largestPowerOfTwoLE(int value) {
    int p = 1;
    while (p <= value / 2) p <<= 1;
    return p;
}

bool blitImage(TextureImage& dst, const TextureImage& src, int dx, int dy) {
    if (!dst.valid() || !src.valid()) return false;
    if (dx < 0 || dy < 0 || dx + src.width > dst.width || dy + src.height > dst.height) return false;
    const size_t rowBytes = static_cast<size_t>(src.width) * 4u;
    for (int y = 0; y < src.height; ++y) {
        uint8_t* d = dst.rgba.data() +
                     (static_cast<size_t>(dy + y) * static_cast<size_t>(dst.width) +
                      static_cast<size_t>(dx)) *
                         4u;
        const uint8_t* s = src.rgba.data() + static_cast<size_t>(y) * rowBytes;
        std::memcpy(d, s, rowBytes);
    }
    return true;
}

float wrap01(float u) {
    if (!std::isfinite(u)) return 0.0f;
    const float f = u - std::floor(u);
    // Maps integer UVs (including 1.0) to 0.0 and protects against rounding to 1.0.
    if (!(f >= 0.0f && f < 1.0f)) return 0.0f;
    return f;
}

std::string insertSuffixBeforeExtension(const std::string& name, const std::string& suffix) {
    const size_t slash = name.find_last_of("/\\");
    const size_t start = slash == std::string::npos ? 0 : slash + 1;
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot < start) return name + suffix;
    return name.substr(0, dot) + suffix + name.substr(dot);
}

void addOrReplaceTexture(std::vector<TextureAsset>& textures, TextureAsset asset) {
    for (TextureAsset& existing : textures) {
        if (existing.name == asset.name) {
            existing = std::move(asset);
            return;
        }
    }
    textures.push_back(std::move(asset));
}

struct Tile {
    int materialIndex = -1;
    bool textured = false; // true when material.colorTexture was resolved
    TextureImage color;
    bool hasOther = false;
    TextureImage other;
    int origW = 0;
    int origH = 0;
};

struct Placement {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

struct PackedLayout {
    bool fits = false;
    std::vector<Placement> placements;
    int usedW = 0;
    int usedH = 0;
};

PackedLayout packTiles(const std::vector<Tile>& tiles, const std::vector<int>& order, double scale,
                       int binSize, int padding) {
    PackedLayout result;
    result.placements.resize(tiles.size());
    const int64_t bin = static_cast<int64_t>(binSize);
    const int64_t pad = static_cast<int64_t>(padding);
    int64_t cursorX = pad;
    int64_t cursorY = pad;
    int64_t shelfHeight = 0;
    int64_t usedW = 0;
    int64_t usedH = 0;

    for (int tileIndex : order) {
        const Tile& tile = tiles[static_cast<size_t>(tileIndex)];
        const int64_t w = scaleDim(tile.origW, scale);
        const int64_t h = scaleDim(tile.origH, scale);
        if (cursorX > pad && cursorX + w + pad > bin) {
            cursorX = pad;
            cursorY += shelfHeight + pad;
            shelfHeight = 0;
        }
        if (cursorX + w + pad > bin || cursorY + h + pad > bin) {
            result.fits = false;
            return result;
        }
        result.placements[static_cast<size_t>(tileIndex)] = {
            static_cast<int>(cursorX), static_cast<int>(cursorY), static_cast<int>(w),
            static_cast<int>(h)};
        cursorX += w + pad;
        shelfHeight = std::max(shelfHeight, h);
        usedW = std::max(usedW, cursorX);
        usedH = std::max(usedH, cursorY + h + pad);
    }

    result.usedW = static_cast<int>(usedW);
    result.usedH = static_cast<int>(usedH);
    result.fits = order.size() > 0 && usedW > 0 && usedH > 0;
    return result;
}

} // namespace

Result<AtlasBuildResult> buildTextureAtlas(Model& model, const AtlasOptions& options) {
    try {
        if (model.materials.empty()) {
            return Result<AtlasBuildResult>::failure("No materials to atlas");
        }

        // Collect materials referenced by pieces; invalid indices fall back to
        // material 0. If no piece references a material, atlas material 0.
        std::vector<int> usedOrder;
        std::set<int> usedSet;
        auto addUsed = [&](int index) {
            if (usedSet.insert(index).second) usedOrder.push_back(index);
        };
        const int materialCount = static_cast<int>(model.materials.size());
        for (const Piece& piece : model.pieces) {
            const int index = piece.material;
            if (index < 0 || index >= materialCount) {
                addUsed(0);
            } else {
                addUsed(index);
            }
        }
        if (usedOrder.empty()) addUsed(0);

        std::vector<Tile> tiles;
        tiles.reserve(usedOrder.size());
        std::set<size_t> sourceTextureIndices;
        bool anyOther = false;

        for (int materialIndex : usedOrder) {
            const Material& material = model.materials[static_cast<size_t>(materialIndex)];
            const std::string label = material.name.empty()
                                          ? ("#" + std::to_string(materialIndex))
                                          : ("'" + material.name + "'");
            Tile tile;
            tile.materialIndex = materialIndex;

            if (material.colorTexture.empty()) {
                // Untextured material: solid diffuse tile (opacity -> alpha).
                tile.textured = false;
                tile.color = makeSolidTile(material.diffuse, material.opacity);
                if (!tile.color.valid()) {
                    return Result<AtlasBuildResult>::failure(
                        "Failed to create solid color tile for material " + label);
                }
            } else {
                const TextureAsset* asset = findTexture(model, material.colorTexture);
                if (!asset) {
                    return Result<AtlasBuildResult>::failure(
                        "Material " + label + " references missing color texture '" +
                        material.colorTexture + "'");
                }
                const size_t assetIndex = static_cast<size_t>(asset - model.textures.data());
                auto decoded = decodeTexture(
                    asset->data, asset->originalPath.empty() ? asset->name : asset->originalPath);
                if (!decoded.ok()) {
                    return Result<AtlasBuildResult>::failure(
                        "Material " + label + " color texture '" + material.colorTexture +
                        "' failed to decode: " +
                        firstErrorMessage(decoded.diagnostics, "decode failed"));
                }
                tile.textured = true;
                tile.color = std::move(*decoded);
                sourceTextureIndices.insert(assetIndex);
            }

            if (!material.otherTexture.empty()) {
                const TextureAsset* asset = findTexture(model, material.otherTexture);
                if (!asset) {
                    return Result<AtlasBuildResult>::failure(
                        "Material " + label + " references missing other texture '" +
                        material.otherTexture + "'");
                }
                const size_t assetIndex = static_cast<size_t>(asset - model.textures.data());
                auto decoded = decodeTexture(
                    asset->data, asset->originalPath.empty() ? asset->name : asset->originalPath);
                if (!decoded.ok()) {
                    return Result<AtlasBuildResult>::failure(
                        "Material " + label + " other texture '" + material.otherTexture +
                        "' failed to decode: " +
                        firstErrorMessage(decoded.diagnostics, "decode failed"));
                }
                tile.hasOther = true;
                tile.other = std::move(*decoded);
                anyOther = true;
                sourceTextureIndices.insert(assetIndex);
            }

            tile.origW = tile.color.width;
            tile.origH = tile.color.height;
            tiles.push_back(std::move(tile));
        }

        // Shelf packing order: tallest tile first (ties: wider first, then material index).
        std::vector<int> order(tiles.size());
        for (size_t i = 0; i < tiles.size(); ++i) order[i] = static_cast<int>(i);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            const Tile& ta = tiles[static_cast<size_t>(a)];
            const Tile& tb = tiles[static_cast<size_t>(b)];
            if (ta.origH != tb.origH) return ta.origH > tb.origH;
            if (ta.origW != tb.origW) return ta.origW > tb.origW;
            return ta.materialIndex < tb.materialIndex;
        });

        int maxDim = options.maxSize;
        if (maxDim <= 0) maxDim = 1;
        if (maxDim > kMaxAtlasDimension) maxDim = kMaxAtlasDimension;
        const int padding = std::max(0, options.padding);
        const int limit = options.powerOfTwo ? largestPowerOfTwoLE(maxDim) : maxDim;

        double usedScale = 1.0;
        PackedLayout layout = packTiles(tiles, order, 1.0, limit, padding);
        if (!layout.fits) {
            const PackedLayout oneByOne = packTiles(tiles, order, 0.0, limit, padding);
            if (!oneByOne.fits) {
                return Result<AtlasBuildResult>::failure(
                    "Cannot fit " + std::to_string(tiles.size()) + " atlas tile(s) within max size " +
                    std::to_string(maxDim) + " (padding " + std::to_string(padding) + ")");
            }
            double lo = 0.0; // fits (all tiles 1x1)
            double hi = 1.0; // does not fit
            for (int i = 0; i < 48; ++i) {
                const double mid = (lo + hi) * 0.5;
                if (mid == lo || mid == hi) break;
                if (packTiles(tiles, order, mid, limit, padding).fits) {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            layout = packTiles(tiles, order, lo, limit, padding);
            usedScale = lo;
            if (!layout.fits) {
                layout = oneByOne;
                usedScale = 0.0;
            }
        }

        const int usedW = std::max(1, layout.usedW);
        const int usedH = std::max(1, layout.usedH);
        int atlasW = options.powerOfTwo ? nextPowerOfTwo(usedW) : usedW;
        int atlasH = options.powerOfTwo ? nextPowerOfTwo(usedH) : usedH;
        if (options.powerOfTwo) {
            atlasW = std::min(atlasW, limit);
            atlasH = std::min(atlasH, limit);
        }
        if (atlasW <= 0 || atlasH <= 0 ||
            static_cast<uint64_t>(atlasW) * static_cast<uint64_t>(atlasH) > kMaxAtlasPixels) {
            return Result<AtlasBuildResult>::failure(
                "Texture atlas dimensions exceed safety limit (" + std::to_string(atlasW) + "x" +
                std::to_string(atlasH) + ")");
        }

        TextureImage atlasColor;
        atlasColor.width = atlasW;
        atlasColor.height = atlasH;
        atlasColor.rgba.assign(static_cast<size_t>(atlasW) * static_cast<size_t>(atlasH) * 4u, 0);

        TextureImage atlasOther;
        if (anyOther) {
            atlasOther.width = atlasW;
            atlasOther.height = atlasH;
            atlasOther.rgba.assign(static_cast<size_t>(atlasW) * static_cast<size_t>(atlasH) * 4u, 0);
            // Missing other-texture tiles use neutral opaque black (no emissive /
            // team-color / reflection contribution).
            for (size_t i = 3; i < atlasOther.rgba.size(); i += 4) atlasOther.rgba[i] = 255;
        }

        for (size_t ti = 0; ti < tiles.size(); ++ti) {
            const Tile& tile = tiles[ti];
            const Placement& placement = layout.placements[ti];
            if (placement.w <= 0 || placement.h <= 0) {
                return Result<AtlasBuildResult>::failure("Internal atlas packing error");
            }
            const TextureImage* colorSrc = &tile.color;
            TextureImage colorResized;
            if (tile.color.width != placement.w || tile.color.height != placement.h) {
                colorResized = resizeImage(tile.color, placement.w, placement.h);
                if (!colorResized.valid()) {
                    return Result<AtlasBuildResult>::failure("Failed to resize atlas color tile");
                }
                colorSrc = &colorResized;
            }
            if (!blitImage(atlasColor, *colorSrc, placement.x, placement.y)) {
                return Result<AtlasBuildResult>::failure("Internal atlas blit error (color)");
            }

            if (anyOther && tile.hasOther) {
                const TextureImage* otherSrc = &tile.other;
                TextureImage otherResized;
                if (tile.other.width != placement.w || tile.other.height != placement.h) {
                    otherResized = resizeImage(tile.other, placement.w, placement.h);
                    if (!otherResized.valid()) {
                        return Result<AtlasBuildResult>::failure("Failed to resize atlas other tile");
                    }
                    otherSrc = &otherResized;
                }
                if (!blitImage(atlasOther, *otherSrc, placement.x, placement.y)) {
                    return Result<AtlasBuildResult>::failure("Internal atlas blit error (other)");
                }
            }
        }

        const std::string requestedName =
            options.outputName.empty() ? std::string("atlas.png") : options.outputName;
        auto atlasEncoded = makeTextureAsset(requestedName, atlasColor);
        if (!atlasEncoded.ok()) {
            return Result<AtlasBuildResult>::failure(
                "Failed to encode texture atlas: " +
                firstErrorMessage(atlasEncoded.diagnostics, "encode failed"));
        }
        TextureAsset atlasAsset = std::move(*atlasEncoded);

        std::optional<TextureAsset> otherAsset;
        if (anyOther) {
            const std::string otherName = insertSuffixBeforeExtension(atlasAsset.name, "_other");
            auto otherEncoded = makeTextureAsset(otherName, atlasOther);
            if (!otherEncoded.ok()) {
                return Result<AtlasBuildResult>::failure(
                    "Failed to encode second texture atlas: " +
                    firstErrorMessage(otherEncoded.diagnostics, "encode failed"));
            }
            otherAsset = std::move(*otherEncoded);
        }

        // Everything below mutates a copy; the caller's model stays untouched on failure.
        const size_t originalTextureCount = model.textures.size();
        Model working = model;
        const size_t materialsBefore = working.materials.size();

        addOrReplaceTexture(working.textures, atlasAsset);
        if (otherAsset) addOrReplaceTexture(working.textures, *otherAsset);

        std::vector<int> materialToTile(model.materials.size(), -1);
        for (size_t ti = 0; ti < tiles.size(); ++ti) {
            const size_t mi = static_cast<size_t>(tiles[ti].materialIndex);
            if (mi < materialToTile.size()) materialToTile[mi] = static_cast<int>(ti);
        }

        Material atlasMaterial;
        if (!working.materials.empty()) {
            const Material& first = working.materials.front();
            atlasMaterial.diffuse = first.diffuse;
            atlasMaterial.specular = first.specular;
            atlasMaterial.shininess = first.shininess;
            atlasMaterial.opacity = first.opacity;
        }
        atlasMaterial.name = "atlas";
        atlasMaterial.colorTexture = atlasAsset.name;
        if (otherAsset) atlasMaterial.otherTexture = otherAsset->name;
        working.materials.clear();
        working.materials.push_back(std::move(atlasMaterial));

        size_t piecesRemapped = 0;
        for (Piece& piece : working.pieces) {
            int oldMaterial = piece.material;
            if (oldMaterial < 0 || oldMaterial >= static_cast<int>(materialToTile.size())) {
                oldMaterial = 0;
            }
            const int tileIndex =
                (oldMaterial >= 0 && oldMaterial < static_cast<int>(materialToTile.size()))
                    ? materialToTile[static_cast<size_t>(oldMaterial)]
                    : -1;
            if (tileIndex >= 0) {
                const Tile& tile = tiles[static_cast<size_t>(tileIndex)];
                const Placement& placement = layout.placements[static_cast<size_t>(tileIndex)];
                const float invAtlasW = 1.0f / static_cast<float>(atlasW);
                const float invAtlasH = 1.0f / static_cast<float>(atlasH);
                if (!tile.textured) {
                    // Solid diffuse material: collapse every vertex onto the tile center.
                    const float u = (static_cast<float>(placement.x) +
                                     static_cast<float>(placement.w) * 0.5f) *
                                    invAtlasW;
                    const float v = (static_cast<float>(placement.y) +
                                     static_cast<float>(placement.h) * 0.5f) *
                                    invAtlasH;
                    for (Vertex& vertex : piece.mesh.vertices) {
                        vertex.uv.x = u;
                        vertex.uv.y = v;
                    }
                } else {
                    // Textured material: wrap UVs into [0,1), then map into the tile rect.
                    for (Vertex& vertex : piece.mesh.vertices) {
                        const float fu = wrap01(vertex.uv.x);
                        const float fv = wrap01(vertex.uv.y);
                        vertex.uv.x = (static_cast<float>(placement.x) +
                                       fu * static_cast<float>(placement.w)) *
                                      invAtlasW;
                        vertex.uv.y = (static_cast<float>(placement.y) +
                                       fv * static_cast<float>(placement.h)) *
                                      invAtlasH;
                    }
                }
                if (!piece.mesh.vertices.empty()) ++piecesRemapped;
            }
            piece.material = 0;
        }

        working.texture1 = atlasAsset.name;
        working.texture2 = otherAsset ? otherAsset->name : std::string();
        model = std::move(working);

        AtlasBuildResult result;
        result.texture = std::move(atlasAsset);
        result.materialsMerged = materialsBefore;
        result.piecesRemapped = piecesRemapped;
        result.sourceTextures = sourceTextureIndices.size();
        result.diagnostics.push_back(Diagnostic::info(
            "Merged " + std::to_string(materialsBefore) + " material(s) into atlas '" +
            result.texture.name + "'; original texture assets preserved in project (" +
            std::to_string(originalTextureCount) + " source asset(s) kept)."));
        if (otherAsset) {
            result.diagnostics.push_back(Diagnostic::info(
                "Second atlas '" + otherAsset->name +
                "' uses the same layout as the color atlas; materials without an other texture "
                "use neutral black."));
        }
        if (usedScale < 0.999999) {
            const long percent = std::lround(usedScale * 100.0);
            result.diagnostics.push_back(Diagnostic::info(
                "Atlas tiles scaled to " + std::to_string(percent) + "% to fit max size " +
                std::to_string(maxDim) + "."));
        }
        return Result<AtlasBuildResult>::success(std::move(result));
    } catch (const std::bad_alloc&) {
        return Result<AtlasBuildResult>::failure("Failed to build texture atlas: out of memory");
    }
}

Result<TextureAsset> optimizeTextureAsset(const TextureAsset& asset, int maxDimension) {
    try {
        const std::string subject =
            !asset.name.empty()
                ? ("texture '" + asset.name + "'")
                : (!asset.originalPath.empty() ? ("texture '" + asset.originalPath + "'")
                                               : std::string("texture"));
        if (asset.data.empty()) {
            return Result<TextureAsset>::failure("Failed to optimize " + subject +
                                                 ": texture asset has no encoded data");
        }
        auto decoded = decodeTexture(asset.data, asset.originalPath.empty() ? asset.name
                                                                            : asset.originalPath);
        if (!decoded.ok()) {
            return Result<TextureAsset>::failure(
                "Failed to optimize " + subject + ": " +
                firstErrorMessage(decoded.diagnostics, "decode failed"));
        }
        const TextureImage& image = *decoded;
        const int limit = std::max(1, maxDimension);
        int newW = image.width;
        int newH = image.height;
        if (newW > limit || newH > limit) {
            const double scale =
                std::min(static_cast<double>(limit) / static_cast<double>(newW),
                         static_cast<double>(limit) / static_cast<double>(newH));
            newW = std::max(1, std::min(limit, static_cast<int>(
                                                      std::lround(static_cast<double>(newW) * scale))));
            newH = std::max(1, std::min(limit, static_cast<int>(
                                                      std::lround(static_cast<double>(newH) * scale))));
        }

        TextureImage resized;
        const TextureImage* finalImage = &image;
        if (newW != image.width || newH != image.height) {
            resized = resizeImage(image, newW, newH);
            if (!resized.valid()) {
                return Result<TextureAsset>::failure("Failed to optimize " + subject +
                                                     ": image resize failed");
            }
            finalImage = &resized;
        }
        auto encoded = encodePng(*finalImage);
        if (!encoded.ok()) {
            return Result<TextureAsset>::failure(
                "Failed to optimize " + subject + ": " +
                firstErrorMessage(encoded.diagnostics, "PNG encoding failed"));
        }

        // Keep the logical name so existing material/texture references stay valid.
        TextureAsset out;
        out.name = asset.name;
        out.originalPath = asset.originalPath;
        out.format = "png";
        out.data = std::move(*encoded);
        out.width = static_cast<uint32_t>(finalImage->width);
        out.height = static_cast<uint32_t>(finalImage->height);
        return Result<TextureAsset>::success(std::move(out));
    } catch (const std::bad_alloc&) {
        return Result<TextureAsset>::failure("Failed to optimize texture: out of memory");
    }
}

} // namespace rme
