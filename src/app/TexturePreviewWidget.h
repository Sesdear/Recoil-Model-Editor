#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QWidget>

namespace rme::ui {

/// Zoomable/pannable texture preview with channel display modes, optional
/// checkerboard transparency background and per-pixel RGBA readout.
class TexturePreviewWidget : public QWidget {
    Q_OBJECT
public:
    enum class Mode {
        Rgb,           // RGB, alpha ignored (composited over black)
        Rgba,          // RGBA over checkerboard / background
        Red,
        Green,
        Blue,
        Alpha,
        TeamColorMask, // alpha channel presented as the team-colour mask
    };

    explicit TexturePreviewWidget(QWidget* parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    void setImage(const QImage& image);
    const QImage& image() const noexcept { return source_; }

    void setMode(Mode mode);
    Mode mode() const noexcept { return mode_; }

    void setCheckerboard(bool enabled);
    bool checkerboard() const noexcept { return checkerboard_; }

    void setTeamColor(const QColor& color);
    QColor teamColor() const noexcept { return teamColor_; }

    void fitToWindow();
    void zoomToOriginal();
    void resetView();

    /// Image as currently displayed (mode applied). Useful for tests and for
    /// detached views that mirror the rendered result.
    QImage displayedImage() const;

    qreal zoom() const noexcept { return zoom_; }
    QPointF pan() const noexcept { return pan_; }

signals:
    /// Pixel under the cursor; color is the original RGBA texel.
    void pixelHovered(int x, int y, const QColor& color);
    void pixelLeft();
    void zoomChanged(qreal zoom);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QImage displayImage() const;
    QRectF imageRect() const;
    QPoint imagePixelAt(const QPointF& widgetPos) const;
    void clampPan();

    QImage source_;
    /// Mode-applied image; rebuilt lazily after setImage()/setMode().
    mutable QImage displayCache_;
    QImage checkerTile_;
    Mode mode_ = Mode::Rgba;
    bool checkerboard_ = true;
    QColor teamColor_{72, 160, 96};
    qreal zoom_ = 1.0;
    QPointF pan_{0.0, 0.0};
    bool fit_ = true;
    bool panning_ = false;
    QPointF lastMouse_;
};

} // namespace rme::ui
