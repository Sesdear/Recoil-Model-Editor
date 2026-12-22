#pragma once

#include <QImage>
#include <QLineF>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QWidget>

namespace rme::ui {

/// UV layout preview: the [0, 1] UV square with an optional dimmed texture
/// background, quarter grid, axis labels and two line layers (inactive and
/// active pieces). The square keeps a 1:1 aspect and fits the widget by
/// default; the wheel zooms around the cursor and dragging pans.
class UvPreviewWidget : public QWidget {
    Q_OBJECT

public:
    explicit UvPreviewWidget(QWidget* parent = nullptr);

    void setBackground(const QImage& image);
    void setLines(QVector<QLineF> otherLines, QVector<QLineF> activeLines);
    void setEmptyText(const QString& text);

    /// Drops manual zoom/pan and re-centers the UV square in the viewport.
    void fitToView();

    /// Zoom relative to the fit scale (1.0 == fit) and pan in widget pixels
    /// from the centered position.
    qreal zoom() const noexcept { return zoom_; }
    QPointF pan() const noexcept { return pan_; }
    bool isFitMode() const noexcept { return fit_; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    /// Widget rect available for the UV square (label margins excluded).
    QRectF viewArea() const;
    /// Side of the UV square at zoom 1.0.
    qreal fitSide() const;
    /// The [0, 1] UV square mapped to widget coordinates.
    QRectF uvSquare() const;
    void clampPan();

    QImage background_;
    QVector<QLineF> otherLines_;
    QVector<QLineF> activeLines_;
    QString emptyText_;
    qreal zoom_ = 1.0;
    QPointF pan_{0.0, 0.0};
    bool fit_ = true;
    bool panning_ = false;
    QPointF lastMouse_;
};

} // namespace rme::ui
