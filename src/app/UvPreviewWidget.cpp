#include "app/UvPreviewWidget.h"

#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace rme::ui {

namespace {

constexpr qreal kMinZoom = 0.25;
constexpr qreal kMaxZoom = 16.0;
constexpr qreal kZoomStep = 1.25;
constexpr qreal kKeepVisiblePx = 32.0;
constexpr int kCheckerCell = 12;

// Margins reserved for the V labels on the left and the U labels below.
constexpr qreal kMarginLeft = 26.0;
constexpr qreal kMarginRight = 10.0;
constexpr qreal kMarginTop = 10.0;
constexpr qreal kMarginBottom = 24.0;

} // namespace

UvPreviewWidget::UvPreviewWidget(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    resize(320, 260);
    setCursor(Qt::OpenHandCursor);
    emptyText_ = QStringLiteral("Нет треугольников для отображения.");
}

void UvPreviewWidget::setBackground(const QImage& image) {
    background_ = image;
    update();
}

void UvPreviewWidget::setLines(QVector<QLineF> otherLines, QVector<QLineF> activeLines) {
    otherLines_ = std::move(otherLines);
    activeLines_ = std::move(activeLines);
    update();
}

void UvPreviewWidget::setEmptyText(const QString& text) {
    emptyText_ = text;
    update();
}

void UvPreviewWidget::fitToView() {
    fit_ = true;
    zoom_ = 1.0;
    pan_ = QPointF(0.0, 0.0);
    update();
}

QSize UvPreviewWidget::sizeHint() const { return QSize(320, 260); }

QSize UvPreviewWidget::minimumSizeHint() const { return QSize(160, 160); }

QRectF UvPreviewWidget::viewArea() const {
    const qreal w = std::max(40.0, width() - kMarginLeft - kMarginRight);
    const qreal h = std::max(40.0, height() - kMarginTop - kMarginBottom);
    return QRectF(kMarginLeft, kMarginTop, w, h);
}

qreal UvPreviewWidget::fitSide() const {
    const QRectF area = viewArea();
    return std::max(1.0, std::min(area.width(), area.height()));
}

QRectF UvPreviewWidget::uvSquare() const {
    const QRectF area = viewArea();
    const qreal side = fitSide() * zoom_;
    const QPointF center = area.center() + pan_;
    return QRectF(center.x() - side / 2.0, center.y() - side / 2.0, side, side);
}

void UvPreviewWidget::clampPan() {
    if (fit_) {
        pan_ = QPointF(0.0, 0.0);
        return;
    }
    const QRectF area = viewArea();
    const qreal side = fitSide() * zoom_;
    const auto clampAxis = [](qreal pan, qreal view, qreal content, qreal base) {
        if (content <= view) {
            // The square fits: keep it completely inside the viewport.
            const qreal lo = content / 2.0 - base;
            const qreal hi = view - content / 2.0 - base;
            if (lo > hi) return qreal(0.0);
            return std::clamp(pan, lo, hi);
        }
        // The square is larger than the viewport: keep a margin visible.
        const qreal keep = std::min(kKeepVisiblePx, content);
        const qreal lo = keep - content / 2.0 - base;
        const qreal hi = view - keep + content / 2.0 - base;
        if (lo > hi) return qreal(0.0);
        return std::clamp(pan, lo, hi);
    };
    pan_.setX(clampAxis(pan_.x(), width(), side, area.center().x()));
    pan_.setY(clampAxis(pan_.y(), height(), side, area.center().y()));
}

void UvPreviewWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(22, 24, 28));

    const QRectF box = uvSquare();
    if (box.isEmpty()) return;

    painter.fillRect(box, QColor(29, 32, 37));
    if (!background_.isNull()) {
        painter.save();
        painter.setOpacity(0.38);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawImage(box, background_);
        painter.restore();
    } else {
        painter.save();
        painter.setClipRect(box);
        const QRectF visible = box.intersected(QRectF(rect()));
        if (!visible.isEmpty()) {
            // Only iterate over checker cells that can actually be seen; the
            // square may be many times larger than the viewport when zoomed.
            const int firstRow =
                std::max(0, static_cast<int>(std::floor((visible.top() - box.top()) / kCheckerCell)));
            const int lastRow = static_cast<int>(std::ceil((visible.bottom() - box.top()) / kCheckerCell));
            const int firstCol =
                std::max(0, static_cast<int>(std::floor((visible.left() - box.left()) / kCheckerCell)));
            const int lastCol = static_cast<int>(std::ceil((visible.right() - box.left()) / kCheckerCell));
            for (int row = firstRow; row < lastRow; ++row) {
                int col = firstCol;
                if (((row + col) & 1) != 0) ++col;
                for (; col < lastCol; col += 2) {
                    painter.fillRect(QRectF(box.left() + col * kCheckerCell, box.top() + row * kCheckerCell,
                                            kCheckerCell, kCheckerCell),
                                     QColor(36, 39, 45));
                }
            }
        }
        painter.restore();
    }

    // Quarter grid.
    painter.setPen(QPen(QColor(255, 255, 255, 30), 1));
    for (int i = 1; i < 4; ++i) {
        const qreal t = i / 4.0;
        painter.drawLine(QPointF(box.left() + t * box.width(), box.top()),
                         QPointF(box.left() + t * box.width(), box.bottom()));
        painter.drawLine(QPointF(box.left(), box.top() + t * box.height()),
                         QPointF(box.right(), box.top() + t * box.height()));
    }

    if (otherLines_.isEmpty() && activeLines_.isEmpty()) {
        painter.setPen(QColor(214, 218, 226));
        const QRectF textRect = box.width() > 20.0 ? box.adjusted(8, 8, -8, -8) : box;
        painter.drawText(textRect, Qt::AlignCenter | Qt::TextWordWrap, emptyText_);
    } else {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.translate(box.topLeft());
        painter.scale(box.width(), box.height());
        if (!otherLines_.isEmpty()) {
            QPen pen(QColor(84, 222, 255, 175));
            pen.setCosmetic(true);
            pen.setWidthF(1.0);
            painter.setPen(pen);
            painter.drawLines(otherLines_);
        }
        if (!activeLines_.isEmpty()) {
            QPen pen(QColor(255, 150, 40, 240));
            pen.setCosmetic(true);
            pen.setWidthF(1.4);
            painter.setPen(pen);
            painter.drawLines(activeLines_);
        }
        painter.restore();
    }

    painter.setPen(QPen(QColor(128, 134, 146), 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(box);

    QFont font = painter.font();
    if (font.pointSizeF() > 7.5) font.setPointSizeF(font.pointSizeF() - 1.0);
    painter.setFont(font);
    painter.setPen(QColor(192, 198, 208));
    const QFontMetricsF fm(painter.font());
    const qreal baseline = box.bottom() + fm.ascent() + 3.0;
    painter.drawText(QPointF(box.left(), baseline), QStringLiteral("0"));
    painter.drawText(QPointF(box.right() - fm.horizontalAdvance(QStringLiteral("1")), baseline),
                     QStringLiteral("1"));
    painter.drawText(QPointF(box.center().x() - fm.horizontalAdvance(QStringLiteral("U")) / 2.0, baseline),
                     QStringLiteral("U"));
    const qreal labelX = box.left() - 4.0;
    painter.drawText(QPointF(labelX - fm.horizontalAdvance(QStringLiteral("0")), box.top() + fm.ascent()),
                     QStringLiteral("0"));
    painter.drawText(QPointF(labelX - fm.horizontalAdvance(QStringLiteral("1")), box.bottom() - 1.0),
                     QStringLiteral("1"));
    painter.drawText(QPointF(labelX - fm.horizontalAdvance(QStringLiteral("V")),
                             box.center().y() + fm.ascent() / 2.0),
                     QStringLiteral("V"));
}

void UvPreviewWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (!fit_) clampPan();
}

void UvPreviewWidget::wheelEvent(QWheelEvent* event) {
    const int delta = event->angleDelta().y();
    if (delta == 0) {
        event->ignore();
        return;
    }

    const qreal factor = std::pow(kZoomStep, delta / 120.0);
    const qreal newZoom = std::clamp(zoom_ * factor, kMinZoom, kMaxZoom);
    if (qFuzzyCompare(newZoom, zoom_)) {
        event->accept();
        return;
    }

    // Keep the UV point under the cursor fixed while zooming.
    const QRectF before = uvSquare();
    const qreal oldSide = before.width();
    const QPointF cursor = event->position();
    const QPointF uv((cursor.x() - before.left()) / oldSide, (cursor.y() - before.top()) / oldSide);

    const QRectF area = viewArea();
    const qreal newSide = fitSide() * newZoom;
    const QPointF center = cursor - QPointF((uv.x() - 0.5) * newSide, (uv.y() - 0.5) * newSide);

    zoom_ = newZoom;
    fit_ = false;
    pan_ = center - area.center();
    clampPan();
    update();
    event->accept();
}

void UvPreviewWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        panning_ = true;
        lastMouse_ = event->position();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void UvPreviewWidget::mouseMoveEvent(QMouseEvent* event) {
    if (panning_) {
        const QPointF pos = event->position();
        const QPointF delta = pos - lastMouse_;
        if (!delta.isNull()) {
            fit_ = false;
            pan_ += delta;
            lastMouse_ = pos;
            clampPan();
            update();
        }
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void UvPreviewWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (panning_ && (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton)) {
        panning_ = false;
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

} // namespace rme::ui
