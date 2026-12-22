#include "app/TexturePreviewWidget.h"

#include <QBrush>
#include <QEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace rme::ui {

namespace {

constexpr qreal kMinZoom = 0.05;
constexpr qreal kMaxZoom = 32.0;
constexpr qreal kMaxFitZoom = 8.0;
constexpr qreal kKeepVisiblePx = 20.0;
constexpr int kCheckerCell = 12;

/// Two-by-two checkerboard tile, repeated with a textured brush instead of
/// painting thousands of small rectangles for every repaint.
QImage makeCheckerTile() {
    QImage tile(kCheckerCell * 2, kCheckerCell * 2, QImage::Format_RGB32);
    tile.fill(QColor(24, 26, 30));
    QPainter painter(&tile);
    painter.fillRect(QRect(0, 0, kCheckerCell, kCheckerCell), QColor(35, 38, 44));
    painter.fillRect(QRect(kCheckerCell, kCheckerCell, kCheckerCell, kCheckerCell), QColor(35, 38, 44));
    return tile;
}

/// Builds an opaque grayscale image from one channel of an RGBA8888 image.
QImage grayscaleFromChannel(const QImage& rgba, int offset) {
    QImage out(rgba.size(), QImage::Format_RGB32);
    for (int y = 0; y < rgba.height(); ++y) {
        const uchar* in = rgba.constScanLine(y);
        auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < rgba.width(); ++x) {
            const int value = in[x * 4 + offset];
            line[x] = qRgb(value, value, value);
        }
    }
    return out;
}

} // namespace

TexturePreviewWidget::TexturePreviewWidget(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setCursor(Qt::OpenHandCursor);
    resize(320, 240);
}

QSize TexturePreviewWidget::sizeHint() const {
    return QSize(320, 240);
}

QSize TexturePreviewWidget::minimumSizeHint() const {
    return QSize(120, 80);
}

void TexturePreviewWidget::setImage(const QImage& image) {
    const bool sizeChanged = source_.size() != image.size();
    source_ = image;
    displayCache_ = QImage();
    // Keep the user's zoom/pan while switching display modes or refreshing the
    // same image; refit only when the image dimensions actually change.
    if (sizeChanged || fit_ || source_.isNull()) {
        fitToWindow();
    } else {
        clampPan();
        update();
    }
}

void TexturePreviewWidget::setMode(Mode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    displayCache_ = QImage();
    update();
}

void TexturePreviewWidget::setCheckerboard(bool enabled) {
    checkerboard_ = enabled;
    update();
}

void TexturePreviewWidget::setTeamColor(const QColor& color) {
    teamColor_ = color;
    update();
}

void TexturePreviewWidget::fitToWindow() {
    fit_ = true;
    pan_ = QPointF(0.0, 0.0);
    if (source_.isNull()) {
        zoom_ = 1.0;
        update();
        return;
    }
    const qreal viewW = std::max(1, width());
    const qreal viewH = std::max(1, height());
    const qreal scaleX = viewW / std::max(1, source_.width());
    const qreal scaleY = viewH / std::max(1, source_.height());
    zoom_ = std::min({scaleX, scaleY, kMaxFitZoom});
    update();
}

void TexturePreviewWidget::zoomToOriginal() {
    fit_ = false;
    zoom_ = 1.0;
    pan_ = QPointF(0.0, 0.0);
    update();
}

void TexturePreviewWidget::resetView() {
    fitToWindow();
}

void TexturePreviewWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    const QRect area = rect();
    painter.fillRect(area, QColor(24, 26, 30));

    if (checkerboard_) {
        if (checkerTile_.isNull()) checkerTile_ = makeCheckerTile();
        painter.fillRect(area, QBrush(checkerTile_));
    }

    const QImage display = displayImage();
    if (!display.isNull()) {
        // Smooth when minifying; nearest-neighbour keeps texels crisp when
        // zoomed in for pixel inspection.
        painter.setRenderHint(QPainter::SmoothPixmapTransform, zoom_ < 1.0);
        painter.drawImage(imageRect(), display);
    }

    painter.setPen(QColor(68, 72, 80));
    painter.drawRect(area.adjusted(0, 0, -1, -1));
}

void TexturePreviewWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (fit_) {
        fitToWindow();
    } else {
        clampPan();
    }
}

void TexturePreviewWidget::wheelEvent(QWheelEvent* event) {
    if (source_.isNull()) {
        event->ignore();
        return;
    }
    const int steps = event->angleDelta().y();
    if (steps == 0) {
        event->ignore();
        return;
    }

    const qreal factor = std::pow(1.25, steps / 120.0);
    // Fit zoom may legitimately sit below kMinZoom for very large textures;
    // never let a zoom-out request flip into a zoom-in there.
    const qreal minZoom = std::min(kMinZoom, zoom_);
    const qreal newZoom = std::clamp(zoom_ * factor, minZoom, kMaxZoom);
    if (qFuzzyCompare(newZoom, zoom_)) {
        event->accept();
        return;
    }

    // Keep the texel under the cursor fixed while zooming.
    const QPointF cursor = event->position();
    const QSizeF imageSize(source_.size());
    const QPointF originBefore((width() - imageSize.width() * zoom_) / 2.0,
                              (height() - imageSize.height() * zoom_) / 2.0);
    const QPointF local((cursor.x() - originBefore.x() - pan_.x()) / zoom_,
                        (cursor.y() - originBefore.y() - pan_.y()) / zoom_);

    zoom_ = newZoom;
    fit_ = false;

    const QPointF originAfter((width() - imageSize.width() * zoom_) / 2.0,
                              (height() - imageSize.height() * zoom_) / 2.0);
    pan_ = cursor - originAfter - QPointF(local.x() * zoom_, local.y() * zoom_);
    clampPan();

    update();
    emit zoomChanged(zoom_);
    event->accept();
}

void TexturePreviewWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        panning_ = true;
        lastMouse_ = event->position();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void TexturePreviewWidget::mouseMoveEvent(QMouseEvent* event) {
    const QPointF pos = event->position();

    if (panning_) {
        pan_ += pos - lastMouse_;
        lastMouse_ = pos;
        clampPan();
        update();
    }

    const QPoint pixel = imagePixelAt(pos);
    if (pixel.x() >= 0 && pixel.y() >= 0) {
        emit pixelHovered(pixel.x(), pixel.y(), source_.pixelColor(pixel));
    } else {
        emit pixelLeft();
    }
    event->accept();
}

void TexturePreviewWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (panning_ && (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton)) {
        panning_ = false;
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void TexturePreviewWidget::leaveEvent(QEvent* event) {
    emit pixelLeft();
    QWidget::leaveEvent(event);
}

QImage TexturePreviewWidget::displayedImage() const {
    return displayImage();
}

QImage TexturePreviewWidget::displayImage() const {
    if (source_.isNull()) return {};
    if (!displayCache_.isNull()) return displayCache_;

    const QImage rgba = source_.convertToFormat(QImage::Format_RGBA8888);
    if (rgba.isNull()) return {};

    QImage result;
    switch (mode_) {
        case Mode::Rgba:
            result = rgba;
            break;
        case Mode::Rgb: {
            // Alpha is ignored as transparency: texels are composited over black.
            result = QImage(rgba.size(), QImage::Format_RGB32);
            for (int y = 0; y < rgba.height(); ++y) {
                const uchar* in = rgba.constScanLine(y);
                auto* line = reinterpret_cast<QRgb*>(result.scanLine(y));
                for (int x = 0; x < rgba.width(); ++x) {
                    const int alpha = in[x * 4 + 3];
                    const int r = (in[x * 4] * alpha + 127) / 255;
                    const int g = (in[x * 4 + 1] * alpha + 127) / 255;
                    const int b = (in[x * 4 + 2] * alpha + 127) / 255;
                    line[x] = qRgb(r, g, b);
                }
            }
            break;
        }
        case Mode::Red:
            result = grayscaleFromChannel(rgba, 0);
            break;
        case Mode::Green:
            result = grayscaleFromChannel(rgba, 1);
            break;
        case Mode::Blue:
            result = grayscaleFromChannel(rgba, 2);
            break;
        case Mode::Alpha:
        case Mode::TeamColorMask:
            result = grayscaleFromChannel(rgba, 3);
            break;
    }
    if (result.isNull()) result = rgba;
    displayCache_ = result;
    return displayCache_;
}

QRectF TexturePreviewWidget::imageRect() const {
    if (source_.isNull()) return {};
    const qreal w = source_.width() * zoom_;
    const qreal h = source_.height() * zoom_;
    const QPointF topLeft((width() - w) / 2.0 + pan_.x(), (height() - h) / 2.0 + pan_.y());
    return QRectF(topLeft, QSizeF(w, h));
}

QPoint TexturePreviewWidget::imagePixelAt(const QPointF& widgetPos) const {
    const QRectF target = imageRect();
    if (source_.isNull() || target.isEmpty() || !target.contains(widgetPos)) return QPoint(-1, -1);

    const qreal u = (widgetPos.x() - target.left()) / target.width();
    const qreal v = (widgetPos.y() - target.top()) / target.height();
    const int x = std::clamp(static_cast<int>(u * source_.width()), 0, source_.width() - 1);
    const int y = std::clamp(static_cast<int>(v * source_.height()), 0, source_.height() - 1);
    return QPoint(x, y);
}

void TexturePreviewWidget::clampPan() {
    if (source_.isNull()) {
        pan_ = QPointF(0.0, 0.0);
        return;
    }
    const QSizeF scaled(source_.width() * zoom_, source_.height() * zoom_);

    const auto clampAxis = [](qreal pan, qreal view, qreal content) {
        if (content <= view) return qreal(0.0); // Center when the image fits.
        const qreal origin = (view - content) / 2.0;
        const qreal margin = std::min(kKeepVisiblePx, content);
        const qreal lo = margin - origin - content;
        const qreal hi = view - margin - origin;
        if (lo > hi) return qreal(0.0);
        return std::clamp(pan, lo, hi);
    };

    pan_.setX(clampAxis(pan_.x(), width(), scaled.width()));
    pan_.setY(clampAxis(pan_.y(), height(), scaled.height()));
}

} // namespace rme::ui
