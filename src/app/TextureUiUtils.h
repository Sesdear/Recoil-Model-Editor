#pragma once

#include "materials/Texture.h"

#include <QImage>

#include <algorithm>

namespace rme::ui {

/// Converts a decoded texture to QImage (RGBA8888, top-left origin).
/// Returns a null image for invalid input.
inline QImage qImageFromTexture(const TextureImage& image) {
    if (!image.valid()) return {};
    return QImage(reinterpret_cast<const uchar*>(image.rgba.data()), image.width, image.height,
                  image.width * 4, QImage::Format_RGBA8888)
        .copy();
}

/// Converts any QImage to the editor's RGBA TextureImage layout.
inline TextureImage textureFromQImage(const QImage& source) {
    TextureImage image;
    if (source.isNull()) return image;
    const QImage rgba = source.convertToFormat(QImage::Format_RGBA8888);
    image.width = rgba.width();
    image.height = rgba.height();
    image.rgba.resize(static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4u);
    for (int y = 0; y < image.height; ++y) {
        const uchar* line = rgba.constScanLine(y);
        std::copy(line, line + static_cast<size_t>(image.width) * 4u,
                  image.rgba.begin() + static_cast<size_t>(y) * static_cast<size_t>(image.width) * 4u);
    }
    return image;
}

/// Small square thumbnail for lists and slot previews.
inline QImage makeThumbnail(const QImage& image, int side = 64) {
    if (image.isNull()) return {};
    return image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

} // namespace rme::ui
