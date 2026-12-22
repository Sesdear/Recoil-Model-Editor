#include "app/SceneTreePanel.h"

#include "core/Geometry.h"
#include "core/Model.h"
#include "scene/SceneOps.h"

#include <QAbstractItemView>
#include <QAction>
#include <QBrush>
#include <QByteArray>
#include <QCheckBox>
#include <QColor>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFont>
#include <QFontMetrics>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QIcon>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QModelIndex>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPointF>
#include <QPolygonF>
#include <QSignalBlocker>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <QVariant>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rme::ui {
namespace {

// ---------------------------------------------------------------------------
// Painted icons (16x16 logical, rendered at 2x for crisp HiDPI output)
// ---------------------------------------------------------------------------

enum class ToolIcon {
    AddPiece,
    AddMarker,
    Duplicate,
    Delete,
    Merge,
    Split,
    EyeOpen,
    EyeSlash,
    LockClosed,
    LockOpen,
    Search,
    Count,
};

enum class BaseIcon {
    Root = 0,
    Cube = 1,
    Marker = 2,
    Empty = 3,
};

template <typename DrawFn>
QPixmap makePixmap16(DrawFn&& draw) {
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    pm.setDevicePixelRatio(2.0);
    QPainter painter(&pm);
    painter.setRenderHint(QPainter::Antialiasing, true);
    draw(painter);
    return pm;
}

QPolygonF makePolygon(std::initializer_list<QPointF> points) {
    QPolygonF polygon;
    for (const QPointF& point : points) polygon.append(point);
    return polygon;
}

void drawCube(QPainter& p, double scale = 1.0, const QPointF& offset = QPointF(0.0, 0.0)) {
    auto pt = [&](double x, double y) { return QPointF(offset.x() + x * scale, offset.y() + y * scale); };
    QPen pen(QColor(24, 46, 82, 210), std::max(0.8, 0.9 * scale));
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(QColor(126, 178, 255));
    p.drawPolygon(makePolygon({pt(8.0, 1.2), pt(14.6, 4.8), pt(8.0, 8.4), pt(1.4, 4.8)}));
    p.setBrush(QColor(62, 124, 214));
    p.drawPolygon(makePolygon({pt(1.4, 4.8), pt(8.0, 8.4), pt(8.0, 15.0), pt(1.4, 11.4)}));
    p.setBrush(QColor(43, 92, 166));
    p.drawPolygon(makePolygon({pt(8.0, 8.4), pt(14.6, 4.8), pt(14.6, 11.4), pt(8.0, 15.0)}));
}

void drawHierarchy(QPainter& p) {
    QPen connector(QColor(92, 110, 136), 1.25, Qt::SolidLine, Qt::RoundCap);
    p.setPen(connector);
    p.drawLine(QPointF(8.0, 5.4), QPointF(8.0, 7.8));
    p.drawLine(QPointF(3.9, 7.8), QPointF(12.1, 7.8));
    p.drawLine(QPointF(3.9, 7.8), QPointF(3.9, 10.0));
    p.drawLine(QPointF(12.1, 7.8), QPointF(12.1, 10.0));
    auto drawBox = [&](const QRectF& rect, const QColor& fill) {
        p.setPen(QPen(fill.darker(165), 0.9));
        p.setBrush(fill);
        p.drawRoundedRect(rect, 1.2, 1.2);
    };
    drawBox(QRectF(5.1, 1.2, 5.8, 4.2), QColor(112, 168, 250));
    drawBox(QRectF(1.3, 10.0, 5.2, 4.6), QColor(67, 181, 158));
    drawBox(QRectF(9.5, 10.0, 5.2, 4.6), QColor(93, 143, 224));
}

void drawMarkerStar(QPainter& p, double scale = 1.0, const QPointF& offset = QPointF(0.0, 0.0)) {
    auto pt = [&](double x, double y) { return QPointF(offset.x() + x * scale, offset.y() + y * scale); };
    QPen pen(QColor(146, 86, 12), std::max(0.8, 0.9 * scale));
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(QColor(246, 172, 58));
    p.drawPolygon(makePolygon({pt(8.0, 1.2), pt(10.1, 5.9), pt(14.8, 8.0), pt(10.1, 10.1),
                               pt(8.0, 14.8), pt(5.9, 10.1), pt(1.2, 8.0), pt(5.9, 5.9)}));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 248, 225));
    p.drawEllipse(pt(8.0, 8.0), 1.35 * scale, 1.35 * scale);
}

void drawEmptyDiamond(QPainter& p) {
    QPen pen(QColor(142, 151, 164), 1.35);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(QColor(160, 170, 184, 42));
    p.drawPolygon(makePolygon({QPointF(8.0, 1.5), QPointF(14.4, 8.0), QPointF(8.0, 14.5), QPointF(1.6, 8.0)}));
}

void drawPlusBadge(QPainter& p, const QPointF& center, double radius = 3.4) {
    p.setPen(QPen(QColor(255, 255, 255), 0.9));
    p.setBrush(QColor(46, 156, 78));
    p.drawEllipse(center, radius, radius);
    p.setPen(QPen(Qt::white, 1.55, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(center.x() - radius * 0.52, center.y()), QPointF(center.x() + radius * 0.52, center.y()));
    p.drawLine(QPointF(center.x(), center.y() - radius * 0.52), QPointF(center.x(), center.y() + radius * 0.52));
}

void drawHiddenBadge(QPainter& p, double x, double y) {
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(26, 30, 37, 232));
    p.drawRoundedRect(QRectF(x, y, 7.0, 7.0), 1.6, 1.6);
    QPainterPath eye;
    eye.moveTo(x + 1.15, y + 3.5);
    eye.quadTo(x + 3.5, y + 1.2, x + 5.85, y + 3.5);
    eye.quadTo(x + 3.5, y + 5.8, x + 1.15, y + 3.5);
    p.setPen(QPen(QColor(232, 236, 242), 0.85));
    p.setBrush(Qt::NoBrush);
    p.drawPath(eye);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(232, 236, 242));
    p.drawEllipse(QPointF(x + 3.5, y + 3.5), 0.85, 0.85);
    p.setPen(QPen(QColor(255, 104, 104), 1.25, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(x + 1.2, y + 5.9), QPointF(x + 5.8, y + 1.1));
}

void drawLockBadge(QPainter& p, double x, double y) {
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(26, 30, 37, 232));
    p.drawRoundedRect(QRectF(x, y, 7.0, 7.0), 1.6, 1.6);
    p.setPen(QPen(QColor(246, 193, 67), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawArc(QRectF(x + 2.1, y + 1.0, 2.8, 4.4), 0, 180 * 16);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(246, 193, 67));
    p.drawRoundedRect(QRectF(x + 1.25, y + 3.15, 4.5, 3.2), 0.8, 0.8);
    p.setBrush(QColor(74, 52, 14));
    p.drawEllipse(QPointF(x + 3.5, y + 4.65), 0.65, 0.65);
}

void drawEyeShape(QPainter& p, const QColor& stroke, bool slash) {
    QPainterPath eye;
    eye.moveTo(1.2, 8.0);
    eye.quadTo(8.0, 1.7, 14.8, 8.0);
    eye.quadTo(8.0, 14.3, 1.2, 8.0);
    QColor fill = stroke;
    fill.setAlpha(36);
    p.setPen(QPen(stroke, 1.35));
    p.setBrush(fill);
    p.drawPath(eye);
    p.setPen(QPen(stroke.darker(145), 1.0));
    p.setBrush(QColor(248, 250, 255));
    p.drawEllipse(QPointF(8.0, 8.0), 2.75, 2.75);
    p.setPen(Qt::NoPen);
    p.setBrush(stroke.darker(160));
    p.drawEllipse(QPointF(8.0, 8.0), 1.45, 1.45);
    p.setBrush(QColor(255, 255, 255));
    p.drawEllipse(QPointF(8.65, 7.35), 0.5, 0.5);
    if (slash) {
        p.setPen(QPen(QColor(214, 68, 64), 1.75, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(2.1, 13.7), QPointF(13.9, 2.3));
    }
}

void drawPadlockShape(QPainter& p, bool open) {
    const QColor gold(232, 178, 69);
    const QColor goldDark(141, 100, 22);
    p.setPen(QPen(gold.darker(108), 1.65, Qt::SolidLine, Qt::RoundCap));
    p.setBrush(Qt::NoBrush);
    if (!open) {
        p.drawArc(QRectF(4.5, 1.9, 7.0, 9.2), 0, 180 * 16);
        p.drawLine(QPointF(4.5, 6.5), QPointF(4.5, 7.8));
        p.drawLine(QPointF(11.5, 6.5), QPointF(11.5, 7.8));
    } else {
        QPainterPath path;
        path.moveTo(4.5, 7.8);
        path.lineTo(4.5, 5.4);
        path.cubicTo(4.5, 1.7, 11.6, 1.6, 11.4, 5.0);
        p.drawPath(path);
    }
    p.setPen(QPen(goldDark, 1.05));
    p.setBrush(gold);
    p.drawRoundedRect(QRectF(2.9, 6.8, 10.2, 7.6), 1.6, 1.6);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(77, 55, 16));
    p.drawEllipse(QPointF(8.0, 9.9), 1.35, 1.35);
    p.drawRoundedRect(QRectF(7.5, 10.0, 1.0, 2.5), 0.45, 0.45);
}

QPixmap makePiecePixmap(BaseIcon base, bool hidden, bool locked) {
    return makePixmap16([=](QPainter& p) {
        switch (base) {
            case BaseIcon::Root: drawHierarchy(p); break;
            case BaseIcon::Cube: drawCube(p); break;
            case BaseIcon::Marker: drawMarkerStar(p); break;
            case BaseIcon::Empty: drawEmptyDiamond(p); break;
        }
        if (hidden) drawHiddenBadge(p, 0.4, 8.6);
        if (locked) drawLockBadge(p, 8.6, 8.6);
    });
}

QPixmap makeToolPixmap(ToolIcon icon) {
    return makePixmap16([icon](QPainter& p) {
        switch (icon) {
            case ToolIcon::AddPiece:
                drawCube(p, 0.82);
                drawPlusBadge(p, QPointF(12.3, 12.3), 3.3);
                break;
            case ToolIcon::AddMarker:
                drawMarkerStar(p, 0.86);
                drawPlusBadge(p, QPointF(12.3, 12.3), 3.3);
                break;
            case ToolIcon::Duplicate:
                p.setPen(QPen(QColor(47, 95, 168), 1.15));
                p.setBrush(QColor(176, 207, 250));
                p.drawRoundedRect(QRectF(1.8, 1.8, 8.2, 8.2), 1.6, 1.6);
                p.setPen(QPen(QColor(30, 67, 128), 1.15));
                p.setBrush(QColor(70, 132, 224));
                p.drawRoundedRect(QRectF(5.9, 5.9, 8.2, 8.2), 1.6, 1.6);
                p.setPen(QPen(QColor(235, 244, 255), 1.2, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(8.6, 10.0), QPointF(11.4, 10.0));
                p.drawLine(QPointF(10.0, 8.6), QPointF(10.0, 11.4));
                break;
            case ToolIcon::Delete:
                p.setPen(QPen(QColor(190, 62, 58), 1.3, Qt::SolidLine, Qt::RoundCap));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(QRectF(5.9, 2.0, 4.2, 2.4), 0.8, 0.8);
                p.setPen(QPen(QColor(190, 62, 58), 1.6, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(2.4, 4.3), QPointF(13.6, 4.3));
                p.setPen(QPen(QColor(150, 42, 40), 0.95));
                p.setBrush(QColor(224, 86, 80));
                p.drawPolygon(makePolygon({QPointF(3.7, 5.4), QPointF(12.3, 5.4),
                                           QPointF(11.5, 14.1), QPointF(4.5, 14.1)}));
                p.setPen(QPen(QColor(255, 240, 238), 1.1, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(6.6, 7.3), QPointF(7.0, 12.3));
                p.drawLine(QPointF(9.4, 7.3), QPointF(9.0, 12.3));
                break;
            case ToolIcon::Merge:
                p.setPen(QPen(QColor(35, 88, 160), 0.95));
                p.setBrush(QColor(86, 147, 230));
                p.drawRoundedRect(QRectF(1.5, 2.0, 5.4, 5.2), 1.2, 1.2);
                p.setPen(QPen(QColor(25, 108, 92), 0.95));
                p.setBrush(QColor(67, 181, 158));
                p.drawRoundedRect(QRectF(1.5, 8.8, 5.4, 5.2), 1.2, 1.2);
                p.setPen(QPen(QColor(42, 150, 84), 1.7, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(11.0, 4.8), QPointF(11.0, 11.6));
                p.drawLine(QPointF(7.6, 8.2), QPointF(14.4, 8.2));
                break;
            case ToolIcon::Split: {
                p.setPen(QPen(QColor(92, 110, 136), 1.25, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(8.0, 5.8), QPointF(8.0, 7.9));
                p.drawLine(QPointF(3.9, 7.9), QPointF(12.1, 7.9));
                p.drawLine(QPointF(3.9, 7.9), QPointF(3.9, 10.3));
                p.drawLine(QPointF(12.1, 7.9), QPointF(12.1, 10.3));
                auto drawBox = [&](const QRectF& rect, const QColor& fill) {
                    p.setPen(QPen(fill.darker(160), 0.9));
                    p.setBrush(fill);
                    p.drawRoundedRect(rect, 1.2, 1.2);
                };
                drawBox(QRectF(5.4, 1.3, 5.2, 4.5), QColor(112, 168, 250));
                drawBox(QRectF(1.4, 10.1, 4.9, 4.5), QColor(67, 181, 158));
                drawBox(QRectF(9.7, 10.1, 4.9, 4.5), QColor(93, 143, 224));
                break;
            }
            case ToolIcon::EyeOpen:
                drawEyeShape(p, QColor(56, 128, 216), false);
                break;
            case ToolIcon::EyeSlash:
                drawEyeShape(p, QColor(104, 120, 146), true);
                break;
            case ToolIcon::LockClosed:
                drawPadlockShape(p, false);
                break;
            case ToolIcon::LockOpen:
                drawPadlockShape(p, true);
                break;
            case ToolIcon::Search:
                p.setPen(QPen(QColor(125, 136, 152), 1.6, Qt::SolidLine, Qt::RoundCap));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(QPointF(7.0, 7.0), 4.2, 4.2);
                p.setPen(QPen(QColor(125, 136, 152), 1.9, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(10.2, 10.2), QPointF(13.8, 13.8));
                break;
            case ToolIcon::Count:
                break;
        }
    });
}

// ---------------------------------------------------------------------------
// Custom tree widget: paints its own drop indicator, starts drags with a
// custom mime type and never lets QTreeWidget move/remove items natively.
// ---------------------------------------------------------------------------

class PieceTreeWidget : public QTreeWidget {
public:
    enum class DropPos { OnItem, AboveItem, BelowItem };

    explicit PieceTreeWidget(QWidget* parent = nullptr) : QTreeWidget(parent) {}

    std::function<QPixmap()> dragStarted;
    std::function<bool(QTreeWidgetItem*, DropPos)> canDropAt;
    std::function<bool(QTreeWidgetItem*, DropPos)> dropAt;
    std::function<void()> dragFinished;

protected:
    void startDrag(Qt::DropActions) override {
        if (!dragStarted) return;
        const QPixmap pixmap = dragStarted();
        if (pixmap.isNull()) return;
        auto* drag = new QDrag(this);
        auto* mime = new QMimeData();
        mime->setData(mimeType(), QByteArrayLiteral("rme-pieces"));
        drag->setMimeData(mime);
        drag->setPixmap(pixmap);
        drag->setHotSpot(QPoint(std::min(12, pixmap.width() / 2), pixmap.height() / 2));
        indicatorActive_ = false;
        drag->exec(Qt::MoveAction, Qt::MoveAction);
        indicatorActive_ = false;
        if (dragFinished) dragFinished();
        viewport()->update();
        drag->deleteLater();
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->source() == this && event->mimeData() && event->mimeData()->hasFormat(mimeType())) {
            event->setDropAction(Qt::MoveAction);
            event->accept();
        } else {
            event->ignore();
        }
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        if (event->source() != this || !event->mimeData() || !event->mimeData()->hasFormat(mimeType()) || !canDropAt) {
            indicatorActive_ = false;
            event->ignore();
            viewport()->update();
            return;
        }
        const QPoint pos = event->position().toPoint();
        QTreeWidgetItem* item = itemAt(pos);
        const DropPos dropPos = dropPosFor(item, pos);
        if (canDropAt(item, dropPos)) {
            event->setDropAction(Qt::MoveAction);
            event->accept();
            if (item) {
                indicatorActive_ = true;
                indicatorPos_ = dropPos;
                indicatorRect_ = visualItemRect(item);
            } else {
                indicatorActive_ = false;
            }
        } else {
            indicatorActive_ = false;
            event->ignore();
        }
        viewport()->update();
    }

    void dragLeaveEvent(QDragLeaveEvent* event) override {
        indicatorActive_ = false;
        event->accept();
        viewport()->update();
    }

    void dropEvent(QDropEvent* event) override {
        indicatorActive_ = false;
        const bool internal = event->source() == this && event->mimeData() && event->mimeData()->hasFormat(mimeType());
        if (!internal || !dropAt) {
            event->ignore();
            viewport()->update();
            return;
        }
        const QPoint pos = event->position().toPoint();
        QTreeWidgetItem* item = itemAt(pos);
        const DropPos dropPos = dropPosFor(item, pos);
        const bool accepted = dropAt(item, dropPos);
        if (accepted) {
            event->setDropAction(Qt::MoveAction);
            event->accept();
        } else {
            event->ignore();
        }
        viewport()->update();
    }

    bool edit(const QModelIndex& index, QAbstractItemView::EditTrigger trigger, QEvent* event) override {
        if (!index.isValid()) return false;
        if (index.column() == 0) return QTreeWidget::edit(index, trigger, event);
        const QModelIndex firstColumn = index.sibling(index.row(), 0);
        if (!firstColumn.isValid()) return false;
        return QTreeWidget::edit(firstColumn, trigger, event);
    }

    void paintEvent(QPaintEvent* event) override {
        QTreeWidget::paintEvent(event);
        if (!indicatorActive_) return;
        const QRect visibleRect = indicatorRect_.intersected(viewport()->rect());
        if (visibleRect.isEmpty()) return;
        QPainter painter(viewport());
        const QColor accent = palette().color(QPalette::Highlight);
        if (indicatorPos_ == DropPos::OnItem) {
            QColor fill = accent;
            fill.setAlpha(48);
            painter.fillRect(visibleRect.adjusted(1, 1, -1, -1), fill);
            painter.setPen(QPen(accent, 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(visibleRect.adjusted(1, 1, -2, -2));
        } else {
            const int y = indicatorPos_ == DropPos::AboveItem ? visibleRect.top() + 1 : visibleRect.bottom() - 1;
            painter.setPen(QPen(accent, 2));
            painter.drawLine(visibleRect.left() + 4, y, visibleRect.right() - 4, y);
        }
    }

private:
    static QString mimeType() { return QStringLiteral("application/x-rme-scene-pieces"); }

    DropPos dropPosFor(QTreeWidgetItem* item, const QPoint& pos) const {
        if (!item) return DropPos::OnItem;
        const QRect rect = visualItemRect(item);
        const int height = rect.height();
        const int relativeY = pos.y() - rect.top();
        if (height > 0 && relativeY < height / 4) return DropPos::AboveItem;
        if (height > 0 && relativeY >= height - height / 4) return DropPos::BelowItem;
        return DropPos::OnItem;
    }

    bool indicatorActive_ = false;
    DropPos indicatorPos_ = DropPos::OnItem;
    QRect indicatorRect_;
};

} // namespace

// ---------------------------------------------------------------------------
// SceneTreePanel::Impl
// ---------------------------------------------------------------------------

struct SceneTreePanel::Impl {
    SceneTreePanel* q = nullptr;
    EditorContext* context = nullptr;

    QLineEdit* search = nullptr;
    PieceTreeWidget* tree = nullptr;
    QCheckBox* keepWorldCheck = nullptr;
    QToolButton* addPieceButton = nullptr;
    QToolButton* addMarkerButton = nullptr;
    QToolButton* duplicateButton = nullptr;
    QToolButton* deleteButton = nullptr;
    QToolButton* mergeButton = nullptr;
    QToolButton* splitButton = nullptr;
    QToolButton* visibilityButton = nullptr;
    QToolButton* lockButton = nullptr;
    QLabel* hint = nullptr;

    std::array<QIcon, static_cast<size_t>(ToolIcon::Count)> toolIcons;
    std::array<std::array<std::array<QIcon, 2>, 2>, 4> pieceIcons;

    QHash<PieceId, QTreeWidgetItem*> itemById;
    std::unordered_set<PieceId> expandedIds;
    std::vector<PieceId> dragIds;
    PieceId lastRootId = kInvalidPiece;
    bool updating = false;

    struct ResolvedDrop {
        bool valid = false;
        PieceId newParent = kInvalidPiece;
        QString reason;
    };

    Impl(SceneTreePanel* panel, EditorContext* ctx) : q(panel), context(ctx) {
        initIcons();
        buildUi();
        if (context) connectSignals();
        rebuild();
    }

    ~Impl() {
        if (tree) {
            tree->dragStarted = nullptr;
            tree->canDropAt = nullptr;
            tree->dropAt = nullptr;
            tree->dragFinished = nullptr;
        }
        if (context && q) QObject::disconnect(context, nullptr, q, nullptr);
    }

    static QString tr(const char* sourceText, const char* disambiguation = nullptr, int n = -1) {
        return SceneTreePanel::tr(sourceText, disambiguation, n);
    }

    // -- icons --------------------------------------------------------------

    void initIcons() {
        for (size_t i = 0; i < toolIcons.size(); ++i) {
            toolIcons[i] = QIcon(makeToolPixmap(static_cast<ToolIcon>(i)));
        }
        for (size_t base = 0; base < pieceIcons.size(); ++base) {
            for (size_t hidden = 0; hidden < 2; ++hidden) {
                for (size_t locked = 0; locked < 2; ++locked) {
                    pieceIcons[base][hidden][locked] =
                        QIcon(makePiecePixmap(static_cast<BaseIcon>(base), hidden != 0, locked != 0));
                }
            }
        }
    }

    const QIcon& toolIcon(ToolIcon icon) const { return toolIcons[static_cast<size_t>(icon)]; }

    const QIcon& pieceIcon(BaseIcon base, bool hidden, bool locked) const {
        return pieceIcons[static_cast<size_t>(base)][hidden ? 1u : 0u][locked ? 1u : 0u];
    }

    // -- UI construction ----------------------------------------------------

    QToolButton* makeToolButton(const QString& text, ToolIcon icon, const QString& tooltip, bool checkable = false) {
        auto* button = new QToolButton(q);
        button->setText(text);
        button->setIcon(toolIcon(icon));
        button->setIconSize(QSize(16, 16));
        button->setToolButtonStyle(Qt::ToolButtonIconOnly);
        button->setAutoRaise(true);
        button->setFixedSize(24, 24);
        button->setToolTip(tooltip);
        button->setAccessibleName(text);
        button->setAccessibleDescription(tooltip);
        button->setCheckable(checkable);
        return button;
    }

    void buildUi() {
        q->setObjectName(QStringLiteral("SceneTreePanel"));
        q->setMinimumWidth(220);

        auto* rootLayout = new QVBoxLayout(q);
        rootLayout->setContentsMargins(6, 6, 6, 6);
        rootLayout->setSpacing(4);

        search = new QLineEdit(q);
        search->setObjectName(QStringLiteral("sceneTreeSearch"));
        search->setPlaceholderText(tr("Поиск частей..."));
        search->setClearButtonEnabled(true);
        search->setToolTip(tr("Фильтр частей по имени (без учёта регистра)"));
        search->addAction(toolIcon(ToolIcon::Search), QLineEdit::LeadingPosition);
        rootLayout->addWidget(search);

        auto* toolbar = new QHBoxLayout();
        toolbar->setContentsMargins(0, 0, 0, 0);
        toolbar->setSpacing(1);

        addPieceButton = makeToolButton(tr("Часть"), ToolIcon::AddPiece,
                                        tr("Часть — добавить дочернюю часть к выбранной части или к корню"));
        addMarkerButton = makeToolButton(tr("Маркер"), ToolIcon::AddMarker,
                                         tr("Маркер — добавить пустой маркер в выбранную часть или в корень"));
        duplicateButton = makeToolButton(tr("Дублировать"), ToolIcon::Duplicate,
                                         tr("Дублировать — создать копии выбранных частей (кроме корня); копии будут разблокированы"));
        deleteButton = makeToolButton(tr("Удалить"), ToolIcon::Delete,
                                      tr("Удалить — удалить выбранные части с потомками (корень, заблокированные части и ветки с блокировками удалить нельзя)"));
        mergeButton = makeToolButton(tr("Объединить"), ToolIcon::Merge,
                                     tr("Объединить — слить выбранные части (не менее двух, кроме корня) в одну"));
        splitButton = makeToolButton(tr("Разделить"), ToolIcon::Split,
                                     tr("Разделить — разбить активную часть на отдельные связные компоненты"));
        visibilityButton = makeToolButton(tr("Скрыть"), ToolIcon::EyeSlash,
                                          tr("Скрыть — скрыть выбранные части в редакторе (они останутся в модели)"));
        lockButton = makeToolButton(tr("Блок"), ToolIcon::LockClosed,
                                    tr("Заблокировать — запретить изменение и удаление выбранных частей"), true);

        toolbar->addWidget(addPieceButton);
        toolbar->addWidget(addMarkerButton);
        toolbar->addWidget(duplicateButton);
        toolbar->addWidget(deleteButton);
        toolbar->addWidget(mergeButton);
        toolbar->addWidget(splitButton);
        toolbar->addWidget(visibilityButton);
        toolbar->addWidget(lockButton);
        toolbar->addStretch(1);
        rootLayout->addLayout(toolbar);

        keepWorldCheck = new QCheckBox(tr("Сохранять мировое положение"), q);
        keepWorldCheck->setObjectName(QStringLiteral("sceneTreeKeepWorld"));
        keepWorldCheck->setChecked(true);
        keepWorldCheck->setToolTip(tr("При смене родителя сохранять мировое положение части. Если выключено, часть сохраняет локальный трансформ относительно нового родителя."));
        rootLayout->addWidget(keepWorldCheck);

        tree = new PieceTreeWidget(q);
        tree->setObjectName(QStringLiteral("sceneTree"));
        tree->setHeaderLabels({tr("Часть"), tr("Треугольники"), tr("Блок")});
        tree->headerItem()->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        tree->headerItem()->setTextAlignment(2, Qt::AlignCenter);
        tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
        tree->setSelectionBehavior(QAbstractItemView::SelectRows);
        tree->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
        tree->setExpandsOnDoubleClick(false);
        tree->setIconSize(QSize(16, 16));
        tree->setUniformRowHeights(true);
        tree->setDragEnabled(true);
        tree->setAcceptDrops(true);
        tree->setDropIndicatorShown(true);
        tree->setDragDropMode(QAbstractItemView::DragDrop);
        tree->setDefaultDropAction(Qt::MoveAction);
        tree->setContextMenuPolicy(Qt::CustomContextMenu);
        tree->setTextElideMode(Qt::ElideRight);
        rootLayout->addWidget(tree, 1);

        QHeaderView* header = tree->header();
        header->setSectionsClickable(false);
        header->setHighlightSections(false);
        header->setStretchLastSection(false);
        header->setMinimumSectionSize(28);
        header->setSectionResizeMode(0, QHeaderView::Stretch);
        header->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        header->setSectionResizeMode(2, QHeaderView::Fixed);
        header->resizeSection(2, 48);

        hint = new QLabel(tr("F2 — переименовать · Перетаскивание — сменить родителя"), q);
        hint->setWordWrap(true);
        QPalette hintPalette = hint->palette();
        hintPalette.setColor(QPalette::WindowText, hintPalette.color(QPalette::Disabled, QPalette::WindowText));
        hint->setPalette(hintPalette);
        rootLayout->addWidget(hint);

        tree->dragStarted = [this] { return prepareDrag(); };
        tree->canDropAt = [this](QTreeWidgetItem* item, PieceTreeWidget::DropPos pos) {
            return resolveDrop(item, pos).valid;
        };
        tree->dropAt = [this](QTreeWidgetItem* item, PieceTreeWidget::DropPos pos) {
            return performDrop(item, pos);
        };
        tree->dragFinished = [this] { dragIds.clear(); };
    }

    void connectSignals() {
        QObject::connect(search, &QLineEdit::textChanged, q, [this](const QString&) { rebuild(); });

        QObject::connect(addPieceButton, &QToolButton::clicked, q, [this](bool) { addPieceUnder(parentForAdd(), false); });
        QObject::connect(addMarkerButton, &QToolButton::clicked, q, [this](bool) { addPieceUnder(parentForAdd(), true); });
        QObject::connect(duplicateButton, &QToolButton::clicked, q, [this](bool) { duplicateSelection(); });
        QObject::connect(deleteButton, &QToolButton::clicked, q, [this](bool) { deleteSelection(); });
        QObject::connect(mergeButton, &QToolButton::clicked, q, [this](bool) { mergeSelection(); });
        QObject::connect(splitButton, &QToolButton::clicked, q, [this](bool) { splitActivePiece(); });
        QObject::connect(visibilityButton, &QToolButton::clicked, q, [this](bool) { toggleVisibilitySelection(); });
        QObject::connect(lockButton, &QToolButton::clicked, q, [this](bool) { toggleLockSelection(); });

        QObject::connect(tree, &QTreeWidget::itemSelectionChanged, q, [this] { syncTreeToContext(); });
        QObject::connect(tree, &QTreeWidget::currentItemChanged, q, [this](QTreeWidgetItem*, QTreeWidgetItem*) {
            syncTreeToContext();
        });
        QObject::connect(tree, &QTreeWidget::itemChanged, q, [this](QTreeWidgetItem* item, int column) {
            onItemChanged(item, column);
        });
        QObject::connect(tree, &QTreeWidget::itemExpanded, q, [this](QTreeWidgetItem* item) {
            onExpansionChanged(item, true);
        });
        QObject::connect(tree, &QTreeWidget::itemCollapsed, q, [this](QTreeWidgetItem* item) {
            onExpansionChanged(item, false);
        });
        QObject::connect(tree, &QWidget::customContextMenuRequested, q, [this](const QPoint& pos) {
            showContextMenu(pos);
        });

        QObject::connect(context, &EditorContext::modelChanged, q, [this] { rebuild(); });
        QObject::connect(context, &EditorContext::selectionChanged, q, [this] { onContextSelectionChanged(); });
    }

    // -- small model helpers ------------------------------------------------

    static QString displayName(const Piece& piece) {
        return QString::fromStdString(normalizePieceName(piece.name));
    }

    QString displayNameOf(const Model& model, PieceId id) const {
        const Piece* piece = model.findPiece(id);
        return piece ? displayName(*piece) : tr("(нет части)");
    }

    static PieceId findRootId(const Model& model) {
        if (model.findPiece(kRootPieceId)) return kRootPieceId;
        for (const Piece& piece : model.pieces) {
            if (piece.isRoot()) return piece.id;
        }
        return kInvalidPiece;
    }

    static PieceId itemId(const QTreeWidgetItem* item) {
        if (!item) return kInvalidPiece;
        return static_cast<PieceId>(item->data(0, Qt::UserRole).toUInt());
    }

    QString diagnosticsText(const std::vector<Diagnostic>& diagnostics, const QString& fallback) const {
        QStringList errors;
        QStringList others;
        for (const Diagnostic& diagnostic : diagnostics) {
            const QString message = QString::fromStdString(diagnostic.message).trimmed();
            if (message.isEmpty()) continue;
            if (diagnostic.severity == Severity::Error) errors.push_back(message);
            else others.push_back(message);
        }
        if (!errors.isEmpty()) return errors.join(QStringLiteral("; "));
        if (!others.isEmpty()) return others.join(QStringLiteral("; "));
        return fallback;
    }

    QTreeWidgetItem* itemForPiece(PieceId id) const {
        return itemById.value(id, nullptr);
    }

    bool subtreeHasLocked(const Model& model, PieceId id) const {
        std::vector<PieceId> stack{id};
        std::unordered_set<PieceId> seen;
        while (!stack.empty()) {
            const PieceId current = stack.back();
            stack.pop_back();
            if (!seen.insert(current).second) continue;
            const Piece* piece = model.findPiece(current);
            if (!piece) continue;
            if (piece->locked) return true;
            for (PieceId child : piece->children) stack.push_back(child);
        }
        return false;
    }

    PieceId parentForAdd() const {
        if (!context) return kInvalidPiece;
        const Model& model = context->document().model();
        const Piece* active = model.findPiece(context->activePiece());
        if (active && !active->locked) return active->id;
        const PieceId rootId = findRootId(model);
        const Piece* root = model.findPiece(rootId);
        if (root && !root->locked) return rootId;
        return kInvalidPiece;
    }

    bool hasNonRootSelection(const Model& model, const std::vector<PieceId>& ids) const {
        for (PieceId id : ids) {
            const Piece* piece = model.findPiece(id);
            if (piece && !piece->isRoot()) return true;
        }
        return false;
    }

    bool canDeleteSelection(const Model& model, const std::vector<PieceId>& ids, QString* reason) const {
        bool any = false;
        for (PieceId id : ids) {
            const Piece* piece = model.findPiece(id);
            if (!piece) continue;
            any = true;
            if (piece->isRoot()) {
                if (reason) *reason = tr("Корень нельзя удалить.");
                return false;
            }
            if (piece->locked) {
                if (reason) *reason = tr("Нельзя удалить «%1»: часть заблокирована.").arg(displayName(*piece));
                return false;
            }
            if (subtreeHasLocked(model, id)) {
                if (reason) *reason = tr("Нельзя удалить «%1»: в ней есть заблокированные потомки.").arg(displayName(*piece));
                return false;
            }
        }
        if (!any) {
            if (reason) *reason = tr("Не выбраны части для удаления.");
            return false;
        }
        return true;
    }

    bool selectionAnyHidden(const Model& model, const std::vector<PieceId>& ids) const {
        for (PieceId id : ids) {
            const Piece* piece = model.findPiece(id);
            if (piece && !piece->visible) return true;
        }
        return false;
    }

    bool selectionAllLocked(const Model& model, const std::vector<PieceId>& ids) const {
        bool any = false;
        for (PieceId id : ids) {
            const Piece* piece = model.findPiece(id);
            if (!piece) continue;
            any = true;
            if (!piece->locked) return false;
        }
        return any;
    }

    bool mergeAllowed(const Model& model, const std::vector<PieceId>& ids) const {
        if (ids.size() < 2) return false;
        for (PieceId id : ids) {
            const Piece* piece = model.findPiece(id);
            if (!piece || piece->isRoot()) return false;
        }
        return true;
    }

    bool splitAllowed(const Model& model, PieceId active) const {
        const Piece* piece = model.findPiece(active);
        if (!piece || piece->isRoot() || piece->locked || piece->marker) return false;
        if (piece->mesh.empty() || piece->mesh.triangleCount() == 0) return false;
        const Piece* parent = model.findPiece(piece->parent);
        return parent && !parent->locked;
    }

    std::vector<PieceId> duplicateCandidates(const Model& model, const std::vector<PieceId>& selected) const {
        std::vector<PieceId> nonRoot;
        for (PieceId id : selected) {
            const Piece* piece = model.findPiece(id);
            if (!piece || piece->isRoot()) continue;
            if (std::find(nonRoot.begin(), nonRoot.end(), id) == nonRoot.end()) nonRoot.push_back(id);
        }
        std::unordered_set<PieceId> selectedSet(nonRoot.begin(), nonRoot.end());
        std::vector<PieceId> result;
        for (PieceId id : nonRoot) {
            const Piece* piece = model.findPiece(id);
            bool hasSelectedAncestor = false;
            std::unordered_set<PieceId> seen;
            PieceId parent = piece ? piece->parent : kInvalidPiece;
            while (parent != kInvalidPiece && seen.insert(parent).second) {
                if (selectedSet.contains(parent)) {
                    hasSelectedAncestor = true;
                    break;
                }
                const Piece* parentPiece = model.findPiece(parent);
                if (!parentPiece) break;
                parent = parentPiece->parent;
            }
            if (!hasSelectedAncestor) result.push_back(id);
        }
        return result;
    }

    void collectHierarchy(const Model& model, PieceId id, int depth, std::unordered_set<PieceId>& visited,
                          std::vector<std::pair<PieceId, int>>& out) const {
        if (id == kInvalidPiece || visited.contains(id)) return;
        const Piece* piece = model.findPiece(id);
        if (!piece) return;
        visited.insert(id);
        out.emplace_back(id, depth);
        for (PieceId child : piece->children) collectHierarchy(model, child, depth + 1, visited, out);
    }

    // -- tree building ------------------------------------------------------

    void configureItem(QTreeWidgetItem* item, const Piece& piece, const Model& model, bool isRoot, const QString& name) {
        const bool hidden = !piece.visible;
        const bool locked = piece.locked;

        BaseIcon base = BaseIcon::Empty;
        if (isRoot) base = BaseIcon::Root;
        else if (piece.marker) base = BaseIcon::Marker;
        else if (!piece.mesh.empty() && piece.mesh.triangleCount() > 0) base = BaseIcon::Cube;

        item->setData(0, Qt::UserRole, QVariant::fromValue<quint32>(static_cast<quint32>(piece.id)));
        item->setText(0, name);
        item->setIcon(0, pieceIcon(base, hidden, locked));

        QString trianglesText;
        if (piece.marker) trianglesText = tr("маркер");
        else if (piece.mesh.empty() || piece.mesh.triangleCount() == 0) trianglesText = QStringLiteral("—");
        else trianglesText = QString::number(static_cast<qulonglong>(piece.mesh.triangleCount()));
        item->setText(1, trianglesText);
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        item->setIcon(2, locked ? toolIcon(ToolIcon::LockClosed) : QIcon());
        item->setTextAlignment(2, Qt::AlignCenter);

        Qt::ItemFlags flags = Qt::ItemIsSelectable | Qt::ItemIsEnabled;
        if (!locked) {
            flags |= Qt::ItemIsEditable;
            flags |= Qt::ItemIsDropEnabled;
            if (!isRoot) flags |= Qt::ItemIsDragEnabled;
        }
        item->setFlags(flags);

        const QPalette pal = tree->palette();
        const QBrush normalText = pal.brush(QPalette::Text);
        const QBrush dimText = pal.brush(QPalette::Disabled, QPalette::Text);
        QFont nameFont = tree->font();
        if (hidden) {
            nameFont.setItalic(true);
            item->setFont(0, nameFont);
            item->setForeground(0, dimText);
            item->setForeground(1, dimText);
            item->setForeground(2, dimText);
        } else {
            item->setForeground(0, normalText);
            item->setForeground(1, dimText);
        }

        QStringList tips;
        tips << name;
        if (!isRoot) {
            if (const Piece* parent = model.findPiece(piece.parent)) {
                tips << tr("Родитель: %1").arg(displayName(*parent));
            }
        } else {
            tips << tr("Корень модели");
        }
        tips << tr("ID: %1").arg(piece.id);
        if (piece.marker) tips << tr("Маркер (пустой объект)");
        else if (!piece.mesh.empty() && piece.mesh.triangleCount() > 0) {
            tips << tr("Треугольников: %1").arg(static_cast<qulonglong>(piece.mesh.triangleCount()));
        } else {
            tips << tr("Нет геометрии");
        }
        if (hidden) tips << tr("Скрыта");
        if (locked) tips << tr("Заблокирована");
        const QString tooltip = tips.join(QLatin1Char('\n'));
        for (int column = 0; column < 3; ++column) item->setToolTip(column, tooltip);
    }

    QTreeWidgetItem* buildNode(const Model& model, PieceId id, PieceId rootId, const QString& needle, bool filtering,
                               std::unordered_set<PieceId>& visited) {
        if (id == kInvalidPiece) return nullptr;
        if (!visited.insert(id).second) return nullptr; // guards cycles and repeated references
        const Piece* piece = model.findPiece(id);
        if (!piece) return nullptr;

        std::vector<QTreeWidgetItem*> childItems;
        for (PieceId childId : piece->children) {
            if (QTreeWidgetItem* child = buildNode(model, childId, rootId, needle, filtering, visited)) {
                childItems.push_back(child);
            }
        }

        const bool isRoot = (id == rootId);
        const QString name = displayName(*piece);
        const bool selfMatches = !filtering || name.contains(needle, Qt::CaseInsensitive);
        if (filtering && !selfMatches && childItems.empty()) return nullptr;

        auto* item = new QTreeWidgetItem();
        configureItem(item, *piece, model, isRoot, name);
        for (QTreeWidgetItem* child : childItems) item->addChild(child);
        return item;
    }

    void rebuild() {
        if (!tree || !context) return;
        const Model& model = context->document().model();
        const PieceId rootId = findRootId(model);
        if (rootId != lastRootId) {
            lastRootId = rootId;
            if (rootId != kInvalidPiece) expandedIds.insert(rootId);
        }

        const QString needle = search ? search->text().trimmed() : QString();
        const bool filtering = !needle.isEmpty();

        {
            QSignalBlocker blocker(tree);
            updating = true;
            tree->clear();
            itemById.clear();

            if (rootId != kInvalidPiece) {
                std::unordered_set<PieceId> visited;
                visited.reserve(model.pieces.size() * 2 + 1);
                QTreeWidgetItem* rootItem = buildNode(model, rootId, rootId, needle, filtering, visited);
                if (rootItem) {
                    tree->addTopLevelItem(rootItem);
                    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
                        const PieceId id = itemId(*it);
                        if (id != kInvalidPiece) itemById.insert(id, *it);
                    }
                    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
                        QTreeWidgetItem* item = *it;
                        if (item->childCount() == 0) continue;
                        const PieceId id = itemId(item);
                        item->setExpanded(filtering ? true : expandedIds.contains(id));
                    }
                }
            }
            applySelectionToTreeLocked();
            updating = false;
        }
        updateActions();
    }

    // -- selection sync -----------------------------------------------------

    std::vector<PieceId> collectTreeSelection() const {
        std::vector<PieceId> ids;
        if (!tree) return ids;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            QTreeWidgetItem* item = *it;
            if (!item->isSelected()) continue;
            const PieceId id = itemId(item);
            if (id != kInvalidPiece && (ids.empty() || ids.back() != id)) ids.push_back(id);
        }
        return ids;
    }

    void applySelectionToTreeLocked() {
        if (!tree || !context) return;
        QSignalBlocker blocker(tree);
        QTreeWidgetItem* activeItem = nullptr;
        QTreeWidgetItem* firstSelected = nullptr;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            QTreeWidgetItem* item = *it;
            const PieceId id = itemId(item);
            const bool selected = id != kInvalidPiece && context->isSelected(id);
            if (selected && !firstSelected) firstSelected = item;
            if (selected && id == context->activePiece()) activeItem = item;
        }
        QTreeWidgetItem* current = activeItem ? activeItem : firstSelected;
        if (current) {
            for (QTreeWidgetItem* parent = current->parent(); parent; parent = parent->parent()) {
                if (!parent->isExpanded()) {
                    parent->setExpanded(true);
                    const PieceId parentId = itemId(parent);
                    if (parentId != kInvalidPiece) expandedIds.insert(parentId);
                }
            }
            // NoUpdate keeps the current selection while moving the current item.
            tree->setCurrentItem(current, 0, QItemSelectionModel::NoUpdate);
        } else {
            tree->setCurrentItem(nullptr);
        }
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            QTreeWidgetItem* item = *it;
            const PieceId id = itemId(item);
            const bool selected = id != kInvalidPiece && context->isSelected(id);
            if (item->isSelected() != selected) item->setSelected(selected);
        }
        if (current) tree->scrollToItem(current, QAbstractItemView::EnsureVisible);
    }

    void syncTreeToContext() {
        if (updating || !tree || !context) return;
        const std::vector<PieceId> ids = collectTreeSelection();
        PieceId active = kInvalidPiece;
        QTreeWidgetItem* current = tree->currentItem();
        if (current && current->isSelected()) active = itemId(current);
        if (active == kInvalidPiece ||
            std::find(ids.begin(), ids.end(), active) == ids.end()) {
            active = ids.empty() ? kInvalidPiece : ids.back();
        }
        if (ids == context->selection() && active == context->activePiece()) return;

        updating = true;
        context->setSelection(ids, active);
        applySelectionToTreeLocked();
        updating = false;
        updateActions();
    }

    void onContextSelectionChanged() {
        if (updating) return;
        updating = true;
        applySelectionToTreeLocked();
        updating = false;
        updateActions();
    }

    void onExpansionChanged(QTreeWidgetItem* item, bool expanded) {
        if (updating || !item) return;
        if (search && !search->text().trimmed().isEmpty()) return;
        const PieceId id = itemId(item);
        if (id == kInvalidPiece) return;
        if (expanded) expandedIds.insert(id);
        else expandedIds.erase(id);
    }

    void onItemChanged(QTreeWidgetItem* item, int column) {
        if (updating || !item || column != 0) return;
        const PieceId id = itemId(item);
        if (id == kInvalidPiece) return;
        const QString text = item->text(0);
        // Defer: rebuilding the tree from inside itemChanged would delete the edited item.
        QTimer::singleShot(0, q, [this, id, text] { commitRename(id, text); });
    }

    void commitRename(PieceId id, const QString& rawText) {
        if (!context) return;
        const Model& model = context->document().model();
        const Piece* piece = model.findPiece(id);
        if (!piece) {
            rebuild();
            return;
        }
        if (piece->locked) {
            context->setStatusMessage(tr("Часть «%1» заблокирована: переименование недоступно.").arg(displayName(*piece)));
            rebuild();
            return;
        }
        const std::string before = piece->name;
        const std::string normalized = normalizePieceName(rawText.toStdString());
        if (normalized == before) {
            rebuild(); // restores normalized spelling if the edit only changed case/spacing
            return;
        }
        const QString desiredFinal = QString::fromStdString(uniquePieceName(model, normalized, id));
        if (desiredFinal == QString::fromStdString(before)) {
            rebuild();
            context->setStatusMessage(tr("Имя «%1» уже занято — часть осталась «%2».")
                                          .arg(QString::fromStdString(normalized), desiredFinal),
                                      6000);
            return;
        }

        QString finalName;
        QString error;
        const bool ok = context->commit(tr("Переименовать часть"), [&](Model& m) {
            const Piece* target = m.findPiece(id);
            if (!target) {
                error = tr("Часть не найдена.");
                return false;
            }
            if (target->locked) {
                error = tr("Часть заблокирована.");
                return false;
            }
            if (!renamePiece(m, id, rawText.toStdString(), true)) {
                error = tr("Не удалось переименовать часть.");
                return false;
            }
            const Piece* renamed = m.findPiece(id);
            if (!renamed) {
                error = tr("Часть не найдена.");
                return false;
            }
            finalName = QString::fromStdString(renamed->name);
            if (renamed->name == before) {
                error = tr("Не удалось изменить имя части.");
                return false;
            }
            return true;
        });

        if (!ok) {
            context->setStatusMessage(error.isEmpty() ? tr("Не удалось переименовать часть.") : error, 6000);
            rebuild();
            return;
        }
        if (finalName != QString::fromStdString(normalized)) {
            context->setStatusMessage(tr("Имя «%1» уже занято — часть переименована в «%2».")
                                          .arg(QString::fromStdString(normalized), finalName),
                                      6000);
        } else {
            context->setStatusMessage(tr("Часть переименована: «%1».").arg(finalName));
        }
    }

    // -- action availability ------------------------------------------------

    void updateActions() {
        if (!tree) return;
        if (!context) return;
        const Model& model = context->document().model();
        const std::vector<PieceId>& selected = context->selection();
        const bool anySelection = !selected.empty();

        const bool canAdd = parentForAdd() != kInvalidPiece;
        addPieceButton->setEnabled(canAdd);
        addMarkerButton->setEnabled(canAdd);
        duplicateButton->setEnabled(hasNonRootSelection(model, selected));
        deleteButton->setEnabled(canDeleteSelection(model, selected, nullptr));
        mergeButton->setEnabled(mergeAllowed(model, selected));
        splitButton->setEnabled(splitAllowed(model, context->activePiece()));

        const bool anyHidden = selectionAnyHidden(model, selected);
        visibilityButton->setEnabled(anySelection);
        visibilityButton->setText(anyHidden ? tr("Показать") : tr("Скрыть"));
        visibilityButton->setIcon(toolIcon(anyHidden ? ToolIcon::EyeOpen : ToolIcon::EyeSlash));
        const QString visibilityTip = anyHidden
            ? tr("Показать — сделать скрытые выбранные части видимыми")
            : tr("Скрыть — скрыть выбранные части в редакторе (они останутся в модели)");
        visibilityButton->setToolTip(visibilityTip);
        visibilityButton->setAccessibleName(visibilityButton->text());
        visibilityButton->setAccessibleDescription(visibilityTip);

        const bool allLocked = selectionAllLocked(model, selected);
        lockButton->setEnabled(anySelection);
        lockButton->setChecked(anySelection && allLocked);
        lockButton->setIcon(toolIcon(allLocked ? ToolIcon::LockOpen : ToolIcon::LockClosed));
        const QString lockTip = allLocked
            ? tr("Разблокировать — снять блокировку с выбранных частей")
            : tr("Заблокировать — запретить изменение и удаление выбранных частей");
        lockButton->setToolTip(lockTip);
        lockButton->setAccessibleName(allLocked ? tr("Разблокировать") : tr("Заблокировать"));
        lockButton->setAccessibleDescription(lockTip);
    }

    // -- drag & drop --------------------------------------------------------

    QPixmap prepareDrag() {
        dragIds.clear();
        if (!tree || !context) return QPixmap();
        const Model& model = context->document().model();
        QString firstText;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            QTreeWidgetItem* item = *it;
            if (!item->isSelected()) continue;
            const PieceId id = itemId(item);
            if (id == kInvalidPiece) continue;
            const Piece* piece = model.findPiece(id);
            if (!piece || piece->isRoot() || piece->locked) continue;
            if (std::find(dragIds.begin(), dragIds.end(), id) == dragIds.end()) dragIds.push_back(id);
            if (firstText.isEmpty()) firstText = item->text(0);
        }
        if (dragIds.empty()) return QPixmap();

        QString text = firstText;
        if (dragIds.size() > 1) text += tr(" (+%1)").arg(static_cast<int>(dragIds.size()) - 1);
        const QFont font = tree->font();
        const QFontMetrics metrics(font);
        const int width = std::clamp(metrics.horizontalAdvance(text) + 38, 96, 260);
        const int height = std::max(24, metrics.height() + 8);
        QPixmap pixmap(width, height);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QPalette pal = tree->palette();
        QColor background = pal.color(QPalette::Highlight);
        background.setAlpha(225);
        const QColor foreground = pal.color(QPalette::HighlightedText);
        QColor border = pal.color(QPalette::Highlight).darker(135);
        border.setAlpha(240);
        painter.setPen(QPen(border, 1.0));
        painter.setBrush(background);
        painter.drawRoundedRect(QRectF(0.5, 0.5, width - 1.0, height - 1.0), 4.0, 4.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(foreground);
        for (int i = 0; i < 3; ++i) {
            painter.drawEllipse(QPointF(10.0, height * 0.5 - 4.5 + i * 4.0), 1.1, 1.1);
        }
        painter.setFont(font);
        painter.setPen(foreground);
        const QString elided = metrics.elidedText(text, Qt::ElideRight, width - 34);
        painter.drawText(QRect(22, 0, width - 28, height), Qt::AlignVCenter | Qt::AlignLeft, elided);
        return pixmap;
    }

    ResolvedDrop resolveDrop(QTreeWidgetItem* target, PieceTreeWidget::DropPos pos) const {
        ResolvedDrop out;
        if (!context) return out;
        const Model& model = context->document().model();
        PieceId newParent = kInvalidPiece;

        if (!target) {
            newParent = findRootId(model);
        } else {
            const PieceId targetId = itemId(target);
            const Piece* targetPiece = model.findPiece(targetId);
            if (!targetPiece) {
                out.reason = tr("Целевая часть не найдена.");
                return out;
            }
            if (targetPiece->locked) {
                out.reason = tr("Нельзя переместить части: цель «%1» заблокирована.").arg(displayName(*targetPiece));
                return out;
            }
            if (pos == PieceTreeWidget::DropPos::OnItem || targetPiece->isRoot()) newParent = targetId;
            else newParent = targetPiece->parent;
        }

        const Piece* parentPiece = model.findPiece(newParent);
        if (!parentPiece) {
            out.reason = tr("Новая родительская часть не найдена.");
            return out;
        }
        if (parentPiece->locked) {
            out.reason = tr("Нельзя переместить части в заблокированную часть «%1».").arg(displayName(*parentPiece));
            return out;
        }
        if (dragIds.empty()) {
            out.reason = tr("Нет частей для перемещения.");
            return out;
        }

        bool anyCandidate = false;
        for (PieceId id : dragIds) {
            const Piece* piece = model.findPiece(id);
            if (!piece || piece->isRoot() || piece->locked) continue;
            if (piece->parent == newParent) continue;
            if (!canReparentPiece(model, id, newParent)) continue;
            anyCandidate = true;
            break;
        }
        if (!anyCandidate) {
            out.reason = tr("Перемещение в «%1» невозможно: выбранные части уже находятся там или являются предками цели.")
                             .arg(displayName(*parentPiece));
            return out;
        }
        out.valid = true;
        out.newParent = newParent;
        return out;
    }

    bool performDrop(QTreeWidgetItem* target, PieceTreeWidget::DropPos pos) {
        const ResolvedDrop resolved = resolveDrop(target, pos);
        const std::vector<PieceId> ids = dragIds;
        dragIds.clear();
        if (!resolved.valid) {
            if (!resolved.reason.isEmpty()) context->setStatusMessage(resolved.reason, 5000);
            return false;
        }
        return reparentPieces(ids, resolved.newParent);
    }

    bool reparentPieces(const std::vector<PieceId>& ids, PieceId newParent) {
        if (!context) return false;
        const Model& model = context->document().model();
        const Piece* parentPiece = model.findPiece(newParent);
        if (!parentPiece) {
            context->setStatusMessage(tr("Новая родительская часть не найдена."));
            return false;
        }
        if (parentPiece->locked) {
            context->setStatusMessage(tr("Нельзя переместить части в заблокированную часть «%1».").arg(displayName(*parentPiece)));
            return false;
        }

        const std::vector<PieceId> topLevel = topLevelSelectedPieces(model, ids);
        int candidateCount = 0;
        for (PieceId id : topLevel) {
            const Piece* piece = model.findPiece(id);
            if (!piece || piece->isRoot()) continue;
            if (piece->parent == newParent) continue;
            if (!canReparentPiece(model, id, newParent)) continue;
            ++candidateCount;
        }
        if (candidateCount == 0) {
            context->setStatusMessage(tr("Перемещение в «%1» невозможно: выбранные части уже находятся там или являются предками цели.")
                                          .arg(displayName(*parentPiece)));
            return false;
        }

        const bool keepWorld = keepWorldCheck && keepWorldCheck->isChecked();
        const bool wasExpanded = expandedIds.contains(newParent);
        expandedIds.insert(newParent);
        int moved = 0;
        const bool ok = context->commit(tr("Изменить родителя"), [&](Model& m) {
            // Core filters selected descendants and rolls back on any failure.
            if (!rme::reparentPieces(m, ids, newParent, keepWorld)) return false;
            moved = candidateCount;
            return true;
        });
        if (!ok) {
            if (!wasExpanded) expandedIds.erase(newParent);
            context->setStatusMessage(tr("Не удалось изменить родителя выбранных частей."), 6000);
            return false;
        }
        context->setStatusMessage(tr("Перемещено частей: %1 → «%2».")
                                      .arg(moved)
                                      .arg(displayNameOf(context->document().model(), newParent)));
        return true;
    }

    // -- undoable operations ------------------------------------------------

    void addPieceUnder(PieceId parentId, bool marker) {
        if (!context) return;
        const Model& model = context->document().model();
        const Piece* parent = model.findPiece(parentId);
        if (!parent) {
            context->setStatusMessage(tr("Родительская часть не найдена."));
            return;
        }
        if (parent->locked) {
            context->setStatusMessage(tr("Нельзя добавить часть в заблокированную часть «%1».").arg(displayName(*parent)));
            return;
        }

        const bool wasExpanded = expandedIds.contains(parentId);
        expandedIds.insert(parentId);
        PieceId newId = kInvalidPiece;
        QString newName;
        QString error;
        bool ok = false;
        if (!marker) {
            ok = context->commit(tr("Добавить часть"), [&](Model& m) {
                auto result = addPiece(m, parentId, std::string{}, Mesh{}, Transform{});
                if (!result) {
                    error = diagnosticsText(result.diagnostics, tr("Не удалось добавить часть."));
                    return false;
                }
                newId = *result;
                if (const Piece* added = m.findPiece(newId)) newName = displayName(*added);
                return true;
            });
        } else {
            ok = context->commit(tr("Добавить маркер"), [&](Model& m) {
                const std::string name = uniquePieceName(m, "marker");
                auto result = addMarker(m, parentId, name);
                if (!result) {
                    error = diagnosticsText(result.diagnostics, tr("Не удалось добавить маркер."));
                    return false;
                }
                newId = *result;
                if (const Piece* added = m.findPiece(newId)) newName = displayName(*added);
                return true;
            });
        }
        if (!ok) {
            if (!wasExpanded) expandedIds.erase(parentId);
            if (error.isEmpty()) error = marker ? tr("Не удалось добавить маркер.") : tr("Не удалось добавить часть.");
            context->setStatusMessage(error, 6000);
            return;
        }
        context->setSelection({newId}, newId);
        context->setStatusMessage(marker ? tr("Добавлен маркер «%1».").arg(newName) : tr("Добавлена часть «%1».").arg(newName));
    }

    void duplicateSelection() {
        if (!context) return;
        const Model& model = context->document().model();
        const std::vector<PieceId> candidates = duplicateCandidates(model, context->selection());
        if (candidates.empty()) {
            context->setStatusMessage(tr("Выберите части, кроме корня, для дублирования."));
            return;
        }
        for (PieceId id : candidates) {
            const Piece* piece = model.findPiece(id);
            if (piece && piece->parent != kInvalidPiece) expandedIds.insert(piece->parent);
        }

        std::vector<PieceId> newIds;
        QString error;
        const bool ok = context->commit(tr("Дублировать части"), [&](Model& m) {
            newIds.clear();
            for (PieceId id : candidates) {
                auto result = duplicatePiece(m, id, true, kInvalidPiece, true);
                if (!result) {
                    error = diagnosticsText(result.diagnostics, tr("Не удалось дублировать часть."));
                    return false;
                }
                newIds.push_back(*result);
            }
            return !newIds.empty();
        });
        if (!ok) {
            context->setStatusMessage(error.isEmpty() ? tr("Не удалось дублировать выбранные части.") : error, 6000);
            return;
        }
        const int count = static_cast<int>(newIds.size());
        const PieceId active = newIds.back();
        context->setSelection(newIds, active);
        context->setStatusMessage(tr("Дублировано частей: %1.").arg(count));
    }

    void deleteSelection() {
        if (!context) return;
        const Model& model = context->document().model();
        const std::vector<PieceId> ids = context->selection();
        QString reason;
        if (!canDeleteSelection(model, ids, &reason)) {
            context->setStatusMessage(reason.isEmpty() ? tr("Удаление невозможно.") : reason);
            return;
        }

        QString error;
        const bool ok = context->commit(tr("Удалить части"), [&](Model& m) {
            int removed = 0;
            for (PieceId id : ids) {
                if (!m.findPiece(id)) continue;
                const QString name = displayNameOf(m, id);
                if (!removePiece(m, id)) {
                    error = tr("Не удалось удалить часть «%1».").arg(name);
                    return false;
                }
                ++removed;
            }
            return removed > 0;
        });
        if (!ok) {
            context->setStatusMessage(error.isEmpty() ? tr("Не удалось удалить выбранные части.") : error, 6000);
            return;
        }
        context->setStatusMessage(tr("Выбранные части удалены."));
    }

    void mergeSelection() {
        if (!context) return;
        const std::vector<PieceId> ids = context->selection();
        const Model& model = context->document().model();
        if (ids.size() < 2) {
            context->setStatusMessage(tr("Для объединения выберите не менее двух частей."));
            return;
        }
        for (PieceId id : ids) {
            const Piece* piece = model.findPiece(id);
            if (!piece) {
                context->setStatusMessage(tr("Выбранная часть не найдена."));
                return;
            }
            if (piece->isRoot()) {
                context->setStatusMessage(tr("Корень нельзя объединять с другими частями."));
                return;
            }
        }

        PieceId newId = kInvalidPiece;
        QString newName;
        QString error;
        const bool ok = context->commit(tr("Объединить части"), [&](Model& m) {
            auto result = mergePieces(m, ids, kInvalidPiece, std::string{});
            if (!result) {
                error = diagnosticsText(result.diagnostics, tr("Не удалось объединить части."));
                return false;
            }
            newId = *result;
            if (const Piece* merged = m.findPiece(newId)) newName = displayName(*merged);
            return true;
        });
        if (!ok) {
            context->setStatusMessage(error.isEmpty() ? tr("Не удалось объединить выбранные части.") : error, 6000);
            return;
        }
        context->setSelection({newId}, newId);
        context->setStatusMessage(newName.isEmpty() ? tr("Части объединены.") : tr("Части объединены: «%1».").arg(newName));
    }

    void splitActivePiece() {
        if (!context) return;
        const PieceId id = context->activePiece();
        const Model& model = context->document().model();
        const Piece* piece = model.findPiece(id);
        if (!piece) {
            context->setStatusMessage(tr("Выберите часть для разделения."));
            return;
        }
        if (piece->isRoot()) {
            context->setStatusMessage(tr("Корень нельзя разделить."));
            return;
        }
        if (piece->locked) {
            context->setStatusMessage(tr("Активная часть «%1» заблокирована.").arg(displayName(*piece)));
            return;
        }
        const Piece* parentPiece = model.findPiece(piece->parent);
        if (!parentPiece) {
            context->setStatusMessage(tr("Родительская часть не найдена."));
            return;
        }
        if (parentPiece->locked) {
            context->setStatusMessage(tr("Нельзя разделить часть «%1»: родительская часть заблокирована.").arg(displayName(*piece)));
            return;
        }
        if (piece->marker || piece->mesh.empty() || piece->mesh.triangleCount() == 0) {
            context->setStatusMessage(tr("У активной части нет геометрии для разделения."));
            return;
        }

        const PieceId expandTarget = piece->parent;
        const bool wasExpanded = expandedIds.contains(expandTarget);
        expandedIds.insert(expandTarget);
        std::vector<PieceId> newIds;
        QString error;
        const bool ok = context->commit(tr("Разделить часть"), [&](Model& m) {
            auto result = splitPieceByLooseParts(m, id);
            if (!result) {
                error = diagnosticsText(result.diagnostics, tr("Не удалось разделить часть."));
                return false;
            }
            if (result->empty()) {
                error = tr("Часть уже является единым связным компонентом.");
                return false;
            }
            newIds = *result;
            return true;
        });
        if (!ok) {
            if (!wasExpanded) expandedIds.erase(expandTarget);
            context->setStatusMessage(error.isEmpty() ? tr("Не удалось разделить часть.") : error, 6000);
            return;
        }
        std::vector<PieceId> parts;
        parts.reserve(1 + newIds.size());
        parts.push_back(id);
        for (PieceId newId : newIds) parts.push_back(newId);
        context->setSelection(parts, id);
        context->setStatusMessage(tr("Часть разделена: частей %1.").arg(static_cast<int>(parts.size())));
    }

    void toggleVisibilitySelection() {
        if (!context) return;
        const std::vector<PieceId> ids = context->selection();
        const Model& model = context->document().model();
        bool any = false;
        for (PieceId id : ids) {
            const Piece* piece = model.findPiece(id);
            if (!piece) continue;
            any = true;
            if (!piece->visible) break;
        }
        if (!any) {
            context->setStatusMessage(tr("Не выбраны части."));
            return;
        }
        // If anything is hidden, show all selected pieces; otherwise hide all.
        const bool makeVisible = selectionAnyHidden(model, ids);
        int changed = 0;
        QString error;
        const bool ok = context->commit(makeVisible ? tr("Показать части") : tr("Скрыть части"), [&](Model& m) {
            changed = 0;
            for (PieceId id : ids) {
                const Piece* piece = m.findPiece(id);
                if (!piece || piece->visible == makeVisible) continue;
                if (!setPieceVisible(m, id, makeVisible)) {
                    error = tr("Не удалось изменить видимость части «%1».").arg(displayNameOf(m, id));
                    return false;
                }
                ++changed;
            }
            return changed > 0;
        });
        if (!ok) {
            context->setStatusMessage(error.isEmpty() ? tr("Не удалось изменить видимость частей.") : error, 6000);
            updateActions();
            return;
        }
        context->setStatusMessage(makeVisible ? tr("Показано частей: %1.").arg(changed) : tr("Скрыто частей: %1.").arg(changed));
    }

    void toggleLockSelection() {
        if (!context) return;
        const std::vector<PieceId> ids = context->selection();
        const Model& model = context->document().model();
        bool any = false;
        bool allLocked = true;
        for (PieceId id : ids) {
            const Piece* piece = model.findPiece(id);
            if (!piece) continue;
            any = true;
            if (!piece->locked) allLocked = false;
        }
        if (!any) {
            context->setStatusMessage(tr("Не выбраны части."));
            updateActions();
            return;
        }
        // Mixed selection: lock everything. All locked: unlock everything.
        const bool targetLocked = !allLocked;
        int changed = 0;
        QString error;
        const bool ok = context->commit(targetLocked ? tr("Заблокировать части") : tr("Разблокировать части"), [&](Model& m) {
            changed = 0;
            for (PieceId id : ids) {
                const Piece* piece = m.findPiece(id);
                if (!piece || piece->locked == targetLocked) continue;
                if (!setPieceLocked(m, id, targetLocked)) {
                    error = tr("Не удалось изменить блокировку части «%1».").arg(displayNameOf(m, id));
                    return false;
                }
                ++changed;
            }
            return changed > 0;
        });
        if (!ok) {
            context->setStatusMessage(error.isEmpty() ? tr("Не удалось изменить блокировку частей.") : error, 6000);
            updateActions();
            return;
        }
        context->setStatusMessage(targetLocked ? tr("Заблокировано частей: %1.").arg(changed)
                                               : tr("Разблокировано частей: %1.").arg(changed));
    }

    // -- expansion helpers --------------------------------------------------

    void expandAllItems() {
        if (!tree) return;
        updating = true;
        {
            QSignalBlocker blocker(tree);
            for (QTreeWidgetItemIterator it(tree); *it; ++it) {
                QTreeWidgetItem* item = *it;
                if (item->childCount() == 0) continue;
                item->setExpanded(true);
                const PieceId id = itemId(item);
                if (id != kInvalidPiece) expandedIds.insert(id);
            }
        }
        updating = false;
    }

    void collapseAllItems() {
        if (!tree) return;
        updating = true;
        {
            QSignalBlocker blocker(tree);
            for (QTreeWidgetItemIterator it(tree); *it; ++it) {
                QTreeWidgetItem* item = *it;
                if (item->childCount() > 0) item->setExpanded(false);
            }
        }
        expandedIds.clear();
        updating = false;
    }

    void collapseToRoot() {
        if (!tree || !context) return;
        const PieceId rootId = findRootId(context->document().model());
        expandedIds.clear();
        if (rootId != kInvalidPiece) expandedIds.insert(rootId);
        updating = true;
        {
            QSignalBlocker blocker(tree);
            for (QTreeWidgetItemIterator it(tree); *it; ++it) {
                QTreeWidgetItem* item = *it;
                if (item->childCount() == 0) continue;
                item->setExpanded(itemId(item) == rootId);
            }
            if (QTreeWidgetItem* rootItem = tree->topLevelItem(0)) {
                tree->scrollToItem(rootItem, QAbstractItemView::PositionAtTop);
            }
        }
        updating = false;
    }

    // -- context menu -------------------------------------------------------

    void showContextMenu(const QPoint& pos) {
        if (!tree || !context || updating) return;
        QTreeWidgetItem* item = tree->itemAt(pos);
        const PieceId clickedId = item ? itemId(item) : kInvalidPiece;
        const QPoint globalPos = tree->viewport()->mapToGlobal(pos);

        if (item && clickedId != kInvalidPiece) {
            const Model& model = context->document().model();
            if (!model.findPiece(clickedId)) return;
            if (!item->isSelected()) {
                updating = true;
                context->setSelection({clickedId}, clickedId);
                applySelectionToTreeLocked();
                updating = false;
                updateActions();
            } else if (context->activePiece() != clickedId) {
                std::vector<PieceId> ids = collectTreeSelection();
                updating = true;
                context->setSelection(ids, clickedId);
                applySelectionToTreeLocked();
                updating = false;
                updateActions();
            }
            showItemMenu(clickedId, globalPos);
        } else {
            showEmptyAreaMenu(globalPos);
        }
    }

    void showItemMenu(PieceId clickedId, const QPoint& globalPos) {
        const Model& model = context->document().model();
        const Piece* target = model.findPiece(clickedId);
        if (!target) return;
        const std::vector<PieceId> selected = context->selection();
        const bool targetUnlocked = !target->locked;
        const bool anySelection = !selected.empty();

        QMenu menu(tree);
        menu.setToolTipsVisible(true);

        QAction* addPart = menu.addAction(toolIcon(ToolIcon::AddPiece), tr("Добавить часть"));
        addPart->setEnabled(targetUnlocked);
        addPart->setToolTip(targetUnlocked ? tr("Добавить новую пустую часть внутрь «%1»").arg(displayName(*target))
                                           : tr("Часть заблокирована"));
        QObject::connect(addPart, &QAction::triggered, q, [this, clickedId] { addPieceUnder(clickedId, false); });

        QAction* addMarker = menu.addAction(toolIcon(ToolIcon::AddMarker), tr("Добавить маркер"));
        addMarker->setEnabled(targetUnlocked);
        addMarker->setToolTip(targetUnlocked ? tr("Добавить пустой маркер внутрь «%1»").arg(displayName(*target))
                                             : tr("Часть заблокирована"));
        QObject::connect(addMarker, &QAction::triggered, q, [this, clickedId] { addPieceUnder(clickedId, true); });

        QAction* rename = menu.addAction(tr("Переименовать"));
        rename->setEnabled(targetUnlocked);
        rename->setToolTip(targetUnlocked ? tr("Переименовать часть (F2 или двойной клик)")
                                          : tr("Часть заблокирована"));
        QObject::connect(rename, &QAction::triggered, q, [this, clickedId] {
            QTreeWidgetItem* item = itemForPiece(clickedId);
            if (!item) return;
            updating = true;
            tree->setCurrentItem(item, 0, QItemSelectionModel::NoUpdate);
            updating = false;
            tree->editItem(item, 0);
        });

        QAction* duplicate = menu.addAction(toolIcon(ToolIcon::Duplicate), tr("Дублировать"));
        const bool duplicateOk = hasNonRootSelection(model, selected);
        duplicate->setEnabled(duplicateOk);
        duplicate->setToolTip(duplicateOk ? tr("Создать копии выбранных частей (копии будут разблокированы)")
                                           : tr("Корень нельзя дублировать"));
        QObject::connect(duplicate, &QAction::triggered, q, [this] { duplicateSelection(); });

        QAction* remove = menu.addAction(toolIcon(ToolIcon::Delete), tr("Удалить"));
        QString deleteReason;
        const bool deleteOk = canDeleteSelection(model, selected, &deleteReason);
        remove->setEnabled(deleteOk);
        remove->setToolTip(deleteOk ? tr("Удалить выбранные части вместе с потомками") : deleteReason);
        QObject::connect(remove, &QAction::triggered, q, [this] { deleteSelection(); });

        menu.addSeparator();

        QMenu* moveMenu = menu.addMenu(tr("Переместить в..."));
        moveMenu->menuAction()->setToolTip(tr("Переместить выбранные части в другую часть (учитывается «Сохранять мировое положение»)"));
        std::vector<PieceId> eligible;
        for (PieceId id : selected) {
            const Piece* piece = model.findPiece(id);
            if (piece && !piece->isRoot() && !piece->locked) eligible.push_back(id);
        }
        std::vector<std::pair<PieceId, int>> hierarchy;
        if (!eligible.empty()) {
            std::unordered_set<PieceId> visited;
            collectHierarchy(model, findRootId(model), 0, visited, hierarchy);
        }
        bool anyParentAction = false;
        for (const auto& [parentId, depth] : hierarchy) {
            const Piece* parentPiece = model.findPiece(parentId);
            if (!parentPiece || parentPiece->locked) continue;
            bool possible = false;
            bool effective = false;
            for (PieceId child : eligible) {
                if (child == parentId) continue;
                if (!canReparentPiece(model, child, parentId)) continue;
                possible = true;
                const Piece* childPiece = model.findPiece(child);
                if (childPiece && childPiece->parent != parentId) {
                    effective = true;
                    break;
                }
            }
            if (!possible) continue;
            const QString label = QString(depth * 2, QLatin1Char(' ')) + displayName(*parentPiece);
            QAction* action = moveMenu->addAction(label);
            action->setEnabled(effective);
            action->setToolTip(effective ? tr("Переместить выбранные части в «%1»").arg(displayName(*parentPiece))
                                         : tr("Выбранные части уже находятся здесь"));
            QObject::connect(action, &QAction::triggered, q, [this, parentId] {
                const std::vector<PieceId> ids = context ? context->selection() : std::vector<PieceId>{};
                reparentPieces(ids, parentId);
            });
            anyParentAction = true;
        }
        moveMenu->menuAction()->setEnabled(anyParentAction);
        if (!anyParentAction) moveMenu->menuAction()->setToolTip(tr("Нет доступных новых родителей для выбранных частей"));

        menu.addSeparator();

        const bool anyHidden = selectionAnyHidden(model, selected);
        QAction* visibility = menu.addAction(toolIcon(anyHidden ? ToolIcon::EyeOpen : ToolIcon::EyeSlash),
                                             anyHidden ? tr("Показать") : tr("Скрыть"));
        visibility->setEnabled(anySelection);
        visibility->setToolTip(anyHidden ? tr("Показать скрытые выбранные части")
                                         : tr("Скрыть выбранные части в редакторе (они останутся в модели)"));
        QObject::connect(visibility, &QAction::triggered, q, [this] { toggleVisibilitySelection(); });

        const bool allLocked = selectionAllLocked(model, selected);
        QAction* lock = menu.addAction(toolIcon(allLocked ? ToolIcon::LockOpen : ToolIcon::LockClosed),
                                       allLocked ? tr("Разблокировать") : tr("Заблокировать"));
        lock->setEnabled(anySelection);
        lock->setToolTip(allLocked ? tr("Снять блокировку с выбранных частей")
                                   : tr("Запретить изменение и удаление выбранных частей"));
        QObject::connect(lock, &QAction::triggered, q, [this] { toggleLockSelection(); });

        menu.addSeparator();

        QAction* merge = menu.addAction(toolIcon(ToolIcon::Merge), tr("Объединить выбранные"));
        const bool mergeOk = mergeAllowed(model, selected);
        merge->setEnabled(mergeOk);
        merge->setToolTip(mergeOk ? tr("Объединить выбранные части в одну (нужны одинаковый материал и отсутствие вложенности)")
                                  : tr("Для объединения выберите не менее двух частей, кроме корня"));
        QObject::connect(merge, &QAction::triggered, q, [this] { mergeSelection(); });

        QAction* split = menu.addAction(toolIcon(ToolIcon::Split), tr("Разделить на части"));
        const bool splitOk = splitAllowed(model, context->activePiece());
        split->setEnabled(splitOk);
        split->setToolTip(splitOk ? tr("Разделить активную часть на отдельные связные компоненты")
                                  : tr("Нужна активная незаблокированная часть с геометрией"));
        QObject::connect(split, &QAction::triggered, q, [this] { splitActivePiece(); });

        menu.addSeparator();

        QAction* expand = menu.addAction(tr("Развернуть всё"));
        QObject::connect(expand, &QAction::triggered, q, [this] { expandAllItems(); });
        QAction* collapse = menu.addAction(tr("Свернуть всё"));
        QObject::connect(collapse, &QAction::triggered, q, [this] { collapseAllItems(); });

        menu.exec(globalPos);
    }

    void showEmptyAreaMenu(const QPoint& globalPos) {
        const Model& model = context->document().model();
        const PieceId rootId = findRootId(model);
        const Piece* root = model.findPiece(rootId);
        const bool rootUnlocked = root && !root->locked;

        QMenu menu(tree);
        menu.setToolTipsVisible(true);

        QAction* addPart = menu.addAction(toolIcon(ToolIcon::AddPiece), tr("Добавить часть"));
        addPart->setEnabled(rootUnlocked);
        addPart->setToolTip(rootUnlocked ? tr("Добавить новую пустую часть в корень модели") : tr("Корень заблокирован"));
        QObject::connect(addPart, &QAction::triggered, q, [this, rootId] { addPieceUnder(rootId, false); });

        QAction* addMarker = menu.addAction(toolIcon(ToolIcon::AddMarker), tr("Добавить маркер"));
        addMarker->setEnabled(rootUnlocked);
        addMarker->setToolTip(rootUnlocked ? tr("Добавить пустой маркер в корень модели") : tr("Корень заблокирован"));
        QObject::connect(addMarker, &QAction::triggered, q, [this, rootId] { addPieceUnder(rootId, true); });

        menu.addSeparator();

        QAction* expand = menu.addAction(tr("Развернуть всё"));
        QObject::connect(expand, &QAction::triggered, q, [this] { expandAllItems(); });
        QAction* collapse = menu.addAction(tr("Свернуть всё"));
        QObject::connect(collapse, &QAction::triggered, q, [this] { collapseAllItems(); });
        QAction* collapseToRootAction = menu.addAction(tr("Свернуть до корня"));
        QObject::connect(collapseToRootAction, &QAction::triggered, q, [this] { collapseToRoot(); });

        menu.exec(globalPos);
    }
};

SceneTreePanel::SceneTreePanel(EditorContext* context, QWidget* parent)
    : QWidget(parent), impl_(std::make_unique<Impl>(this, context)) {}

SceneTreePanel::~SceneTreePanel() = default;

void SceneTreePanel::refresh() {
    if (impl_) impl_->rebuild();
}

} // namespace rme::ui
