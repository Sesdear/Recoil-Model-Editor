#pragma once

#include "materials/Texture.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rme {

/// Preset channel values for a generated Texture2 (S3O second texture).
/// Recoil semantics: R = self-illumination/glow, G = reflectivity,
/// B = reserved for compatibility/custom materials, A = 1-bit opacity
/// (the engine discards fragments with A < 0.5).
enum class Texture2Preset { Neutral, Matte, Reflective, Glow, Custom };

struct Texture2PresetSettings {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;
    /// Preferred default size for the preset: fixed 16x16 for Neutral,
    /// otherwise the size of the main texture.
    bool useMainTextureSize = false;
    int width = 16;
    int height = 16;
};

Texture2PresetSettings texture2PresetSettings(Texture2Preset preset);

/// Alpha-channel statistics used by the Team Color editor.
struct AlphaStats {
    int min = 255;
    int max = 0;
    double average = 0.0;
    size_t transparentPixels = 0; // alpha == 0
    size_t opaquePixels = 0;      // alpha == 255
    size_t partialPixels = 0;     // 0 < alpha < 255
    size_t totalPixels = 0;

    bool hasTransparency() const noexcept { return min < 255; }
    bool fullyOpaque() const noexcept { return totalPixels > 0 && min == 255; }
};

AlphaStats alphaStats(const TextureImage& image);

/// Creates a solid RGBA image. Returns an invalid image for non-positive
/// dimensions or sizes beyond the texture safety limits.
TextureImage makeSolidImage(int width, int height, uint8_t r, uint8_t g, uint8_t b, uint8_t a);

/// Same as makeSolidImage; kept separate so Texture2 generation is explicit
/// in the UI code.
TextureImage makeTexture2Image(int width, int height, uint8_t r, uint8_t g, uint8_t b, uint8_t a);

/// Returns a copy with every alpha value replaced. RGB is preserved exactly.
TextureImage fillAlpha(const TextureImage& image, uint8_t alpha);

/// Returns a copy with alpha inverted (255 - a). RGB is preserved exactly.
TextureImage invertAlpha(const TextureImage& image);

/// Applies a mask image to the alpha channel of image, preserving RGB.
/// The mask is resized bilinearly to the image size when necessary. If the
/// mask has any non-opaque alpha it is taken from the alpha channel,
/// otherwise the mask luminance is used.
TextureImage applyAlphaMask(const TextureImage& image, const TextureImage& mask);

/// Extracts the alpha channel as an opaque grayscale RGBA image.
TextureImage alphaMaskImage(const TextureImage& image);

/// Visual approximation of the Recoil S3O model shader for the "final
/// material" preview: diffuse RGB mixed with the team colour by texture1
/// alpha, plus texture2 glow (R). texture2 may be nullptr. The result is
/// opaque unless texture2 provides a 1-bit alpha cutout.
TextureImage makeFinalMaterialPreview(const TextureImage& texture1, const TextureImage* texture2,
                                      const Vec3& teamColor);

/// Lower-case extension of a texture name without the dot ("png", "tga", ...).
std::string textureNameExtension(const std::string& name);

/// Encodes an image in the requested format. Supported: "png" and "tga"
/// (TGA is written as 24-bit RGB when the image is opaque and 32-bit RGBA
/// otherwise, without RLE). Any other format fails with a diagnostic.
Result<std::vector<uint8_t>> encodeTextureImage(const TextureImage& image, const std::string& format);

/// Decodes the embedded bytes of an asset (uses decodeTexture with name hint).
Result<TextureImage> decodeTextureAsset(const TextureAsset& asset);

/// Creates a texture asset from pixels. The encoded format is the requested
/// one; if the name extension does not match it, the extension is replaced so
/// the S3O reference and the actual bytes stay consistent. sourcePath is kept
/// verbatim as the local path (it may not exist yet).
Result<TextureAsset> createTextureAsset(const std::string& name, const TextureImage& image,
                                        const std::string& format, const std::string& sourcePath = {});

/// Replaces the pixels of an asset. PNG/TGA assets keep their format and name;
/// assets of any other format are re-encoded as PNG and their name extension is
/// changed to .png (the caller is responsible for updating model references).
Result<TextureAsset> replaceTextureAssetImage(const TextureAsset& asset, const TextureImage& image);

} // namespace rme
