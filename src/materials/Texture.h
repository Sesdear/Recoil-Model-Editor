#pragma once

#include "core/Mesh.h"
#include "core/Result.h"
#include "core/Types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace rme {

class Model;

struct TextureAsset {
    std::string name;         // logical name, e.g. "unittextures/unit_tex1.png"
    std::string originalPath; // path the asset was imported from (may be external)
    std::string format;       // "png", "jpg", "tga", "dds", "bmp", ...
    std::vector<uint8_t> data; // original encoded bytes (embedded in .rmodel)
    uint32_t width = 0;
    uint32_t height = 0;

    bool empty() const noexcept { return data.empty(); }
};

struct TextureImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba; // width * height * 4, top-left origin

    bool valid() const noexcept {
        return width > 0 && height > 0 && rgba.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    }
    Vec4 texel(int x, int y) const;
};

/// Codec support: PNG, JPEG, TGA, BMP via stb_image, plus DDS
/// (uncompressed RGBA/RGB, DXT1/DXT3/DXT5). Output encoding is PNG.
Result<TextureImage> decodeTexture(const uint8_t* data, size_t size, const std::string& hintName = {});
Result<TextureImage> decodeTexture(const std::vector<uint8_t>& bytes, const std::string& hintName = {});
Result<std::vector<uint8_t>> encodePng(const TextureImage& image);

/// Export format selection for S3O package textures (default TGA).
enum class TextureExportFormat { Tga, Png, Original };

/// Target colour depth for TGA conversion. Auto picks 24-bit RGB for opaque
/// images and 32-bit RGBA when an alpha channel is present.
enum class TgaColorDepth { Auto, Rgb24, Rgba32 };

struct TextureExportOptions {
    TextureExportFormat format = TextureExportFormat::Tga;
    TgaColorDepth colorDepth = TgaColorDepth::Auto;
    bool preserveAlpha = true;
    bool rleCompression = false;
};

struct TextureConversionResult {
    std::vector<uint8_t> data;
    std::string format; // "tga", "png" or the original asset format
    uint32_t width = 0;
    uint32_t height = 0;
    int channels = 3;
    bool hasAlpha = false;
    int bitDepth = 24;
    size_t sourceBytes = 0;
};

/// True when any pixel has alpha < 255.
bool textureImageHasAlpha(const TextureImage& image);

/// Encodes a TextureImage as a valid TGA file (24-bit RGB or 32-bit RGBA).
/// Pixels are written top-left origin, BGR(A) per TGA spec; all channels and
/// dimensions are preserved losslessly. RLE is optional and defaults to off.
Result<std::vector<uint8_t>> encodeTga(const TextureImage& image, int bitDepth, bool rleCompression = false);

/// Converts a texture asset according to options. TGA/PNG conversions always
/// decode and re-encode pixel data (no extension-only rename). Original format
/// returns the original embedded bytes unchanged. Diagnostics name the asset
/// on failure.
Result<TextureConversionResult> convertTextureAsset(const TextureAsset& asset,
                                                    const TextureExportOptions& options = {});

/// Lower-case extension (without dot) for an export format; empty for Original.
std::string textureExportExtension(TextureExportFormat format);
Result<TextureAsset> makeTextureAsset(const std::string& name, const TextureImage& image,
                                      const std::string& sourcePath = {});
/// Loads encoded bytes from disk and fills metadata. Fails with a clear diagnostic if unsupported.
Result<TextureAsset> loadTextureAsset(const std::string& filePath, const std::string& logicalName = {});

/// Channel preview helpers used by the texture inspector.
TextureImage extractChannel(const TextureImage& image, int channel); // 0=R,1=G,2=B,3=A
TextureImage makeTeamColorPreview(const TextureImage& image, const Vec3& teamColor);
/// Emissive/reflection preview: opaque black background, RGB boosted 2x and clipped to 1.0.
TextureImage makeGlowPreview(const TextureImage& image);
/// Bilinear resize; invalid input yields an empty image, output dimensions are clamped to >= 1.
TextureImage resizeImage(const TextureImage& image, int newWidth, int newHeight);

struct AtlasOptions {
    int maxSize = 2048;
    int padding = 4;
    bool powerOfTwo = true;
    std::string outputName = "unittextures/atlas.png";
};

struct AtlasBuildResult {
    TextureAsset texture;
    size_t materialsMerged = 0;
    size_t piecesRemapped = 0;
    size_t sourceTextures = 0;
    std::vector<Diagnostic> diagnostics;
};

/// Packs the materials used by the model's pieces into one shelf-packed atlas,
/// rewrites piece UVs, replaces the material list with one "atlas" material and
/// adds the atlas asset(s) to model.textures. On success model.texture1 is set
/// to the atlas name. Original texture assets are kept embedded. On failure the
/// model is left unchanged.
///
/// Conventions:
/// - Material with a non-empty colorTexture resolves it through findTexture;
///   missing/corrupt textures fail with a diagnostic naming the material.
/// - Material with an empty colorTexture becomes a 64x64 solid tile filled with
///   material.diffuse and material.opacity (alpha); its piece UVs collapse to
///   the tile center.
/// - Textured UVs are wrapped with fract into [0,1) (UV 1.0 -> 0.0) and mapped
///   into the tile rect, normalized by atlas dimensions.
/// - If any used material has otherTexture, a second atlas is built with the
///   same dimensions and tile rects, named "<outputName stem>_other<ext>",
///   stored in model.textures and referenced by model.texture2. Tiles without
///   an other texture are neutral opaque black (no emissive/team-color effect).
/// - Tiles are scaled down uniformly when needed to fit maxSize; failure leaves
///   the model untouched if even 1x1 tiles cannot fit.
Result<AtlasBuildResult> buildTextureAtlas(Model& model, const AtlasOptions& options = {});

/// Resizes a texture asset so neither dimension exceeds maxDimension and
/// re-encodes it as PNG. Keeps the logical asset name and originalPath; the
/// asset format is set to "png" regardless of the previous format.
Result<TextureAsset> optimizeTextureAsset(const TextureAsset& asset, int maxDimension);

/// Finds the texture asset whose name matches (exact or by filename).
const TextureAsset* findTexture(const Model& model, const std::string& name);

} // namespace rme
