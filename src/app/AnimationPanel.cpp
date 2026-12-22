#include "app/AnimationPanel.h"

#include "animation/Animation.h"
#include "core/Model.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QPointF>
#include <QPolygonF>
#include <QPushButton>
#include <QScrollArea>
#include <QSizePolicy>
#include <QString>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <Qt>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace rme::ui {
namespace {

constexpr double kMinAnimationDuration = 0.1;
constexpr double kMaxAnimationDuration = 600.0;
constexpr double kKeyTimeTolerance = 0.02;
constexpr double kSnapSeconds = 0.05;
constexpr double kFrameStep = 1.0 / 30.0;
constexpr int kLabelWidth = 190;
constexpr int kHeaderHeight = 22;
constexpr int kRowHeight = 22;
constexpr int kPadLeft = 8;
constexpr int kPadRight = 10;
constexpr double kKeyHitRadius = 7.0;

QString channelLabelRu(AnimationChannel channel) {
    switch (channel) {
        case AnimationChannel::Position:
            return QStringLiteral("Позиция");
        case AnimationChannel::Rotation:
            return QStringLiteral("Вращение");
        case AnimationChannel::Scale:
            return QStringLiteral("Масштаб");
        case AnimationChannel::Visibility:
            return QStringLiteral("Видимость");
    }
    return QStringLiteral("Вращение");
}

int channelToComboIndex(AnimationChannel channel) {
    switch (channel) {
        case AnimationChannel::Position:
            return 0;
        case AnimationChannel::Rotation:
            return 1;
        case AnimationChannel::Scale:
            return 2;
        case AnimationChannel::Visibility:
            return 3;
    }
    return 1;
}

AnimationChannel comboIndexToChannel(int index) {
    switch (index) {
        case 0:
            return AnimationChannel::Position;
        case 1:
            return AnimationChannel::Rotation;
        case 2:
            return AnimationChannel::Scale;
        case 3:
            return AnimationChannel::Visibility;
        default:
            return AnimationChannel::Rotation;
    }
}

QString pieceDisplayName(const Model& model, PieceId id) {
    const Piece* piece = model.findPiece(id);
    if (!piece) return QStringLiteral("#%1").arg(static_cast<qulonglong>(id));
    const QString name = QString::fromStdString(piece->name);
    if (!name.isEmpty()) return name;
    return QStringLiteral("#%1").arg(static_cast<qulonglong>(id));
}

bool animationNameExists(const Model& model, const std::string& name, int excludeIndex) {
    const int count = static_cast<int>(model.animations.size());
    for (int i = 0; i < count; ++i) {
        if (i == excludeIndex) continue;
        if (model.animations[static_cast<size_t>(i)].name == name) return true;
    }
    return false;
}

std::string uniqueAnimationName(const Model& model, const std::string& base, int excludeIndex = -1) {
    const std::string root = base.empty() ? std::string("animation") : base;
    if (!animationNameExists(model, root, excludeIndex)) return root;
    for (int suffix = 2; suffix < 100000; ++suffix) {
        const std::string candidate = root + "_" + std::to_string(suffix);
        if (!animationNameExists(model, candidate, excludeIndex)) return candidate;
    }
    return root + "_copy";
}

Animation* findAnimationMutable(Model& model, int index, const std::string& name) {
    if (index >= 0 && index < static_cast<int>(model.animations.size()) &&
        model.animations[static_cast<size_t>(index)].name == name) {
        return &model.animations[static_cast<size_t>(index)];
    }
    if (!name.empty()) {
        for (Animation& animation : model.animations) {
            if (animation.name == name) return &animation;
        }
    }
    return nullptr;
}

int nearestKeyIndex(const AnimationTrack& track, double time, double tolerance) {
    const int count = static_cast<int>(track.keyframes.size());
    int best = -1;
    double bestDistance = tolerance + 1e-12;
    for (int i = 0; i < count; ++i) {
        const double distance = std::fabs(track.keyframes[static_cast<size_t>(i)].time - time);
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = i;
        }
    }
    return best;
}

/// Clamps keyframe times into [0, duration], sorts them and merges keys that
/// collapse onto the same time (the later key wins).
void clampKeyframesToDuration(Animation& animation, double duration) {
    for (AnimationTrack& track : animation.tracks) {
        if (track.keyframes.empty()) continue;
        for (Keyframe& keyframe : track.keyframes) {
            keyframe.time = std::clamp(keyframe.time, 0.0, duration);
        }
        std::stable_sort(track.keyframes.begin(), track.keyframes.end(),
                         [](const Keyframe& lhs, const Keyframe& rhs) { return lhs.time < rhs.time; });
        std::vector<Keyframe> merged;
        merged.reserve(track.keyframes.size());
        for (const Keyframe& keyframe : track.keyframes) {
            if (!merged.empty() && std::fabs(merged.back().time - keyframe.time) < 1e-4) {
                merged.back() = keyframe;
            } else {
                merged.push_back(keyframe);
            }
        }
        track.keyframes = std::move(merged);
    }
}

QString formatRulerLabel(double time, double step) {
    int decimals = 0;
    if (step < 1.0) {
        const bool oneDecimal = std::fabs(step * 10.0 - std::round(step * 10.0)) < 1e-6;
        decimals = oneDecimal ? 1 : 2;
    } else {
        decimals = std::fabs(step - std::round(step)) > 1e-6 ? 1 : 0;
    }
    return QString::number(time, 'f', decimals);
}

double chooseRulerStep(double duration, double pixels) {
    if (duration <= 0.0 || pixels <= 1.0) return 1.0;
    const double pixelsPerSecond = pixels / duration;
    static const double kSteps[] = {0.05, 0.1, 0.2, 0.25, 0.5, 1.0, 2.0, 2.5, 5.0,
                                    10.0, 15.0, 20.0, 30.0, 60.0, 120.0, 300.0};
    constexpr int kCount = static_cast<int>(sizeof(kSteps) / sizeof(kSteps[0]));
    for (int i = 0; i < kCount; ++i) {
        if (kSteps[i] * pixelsPerSecond >= 58.0) return kSteps[i];
    }
    return kSteps[kCount - 1];
}

struct TimelineCallbacks {
    std::function<void(double)> onRulerScrub;
    std::function<void(PieceId, AnimationChannel, double)> onRowScrub;
    std::function<void(PieceId, AnimationChannel)> onTrackSelected;
    std::function<void(PieceId, AnimationChannel, int)> onKeySelected;
    std::function<void(PieceId, AnimationChannel, int, double, double)> onKeyMoved;
};

/// Custom timeline: ruler, per-track rows with keyframe markers, playhead.
/// Interacts with the panel exclusively through callbacks.
class TimelineWidget final : public QWidget {
public:
    explicit TimelineWidget(QWidget* parent = nullptr);
    void setCallbacks(TimelineCallbacks callbacks);
    void setAnimationData(const Model* model, const Animation* animation);
    void setInteractionState(PieceId targetPiece, AnimationChannel targetChannel, bool hasSelectedKey,
                             PieceId selectedKeyPiece, AnimationChannel selectedKeyChannel, int selectedKeyIndex,
                             double currentTime);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    struct DragState {
        bool active = false;
        PieceId piece = kInvalidPiece;
        AnimationChannel channel = AnimationChannel::Rotation;
        int index = -1;
        double origTime = 0.0;
        double newTime = 0.0;
        bool moved = false;
    };

    int labelWidth() const;
    int timelineLeft() const;
    int timelineRight() const;
    double duration() const;
    double timeToX(double time) const;
    double xToTime(double x, bool snap) const;
    int rowAt(double y) const;
    int keyAt(const AnimationTrack& track, double x) const;

    TimelineCallbacks callbacks_;
    const Model* model_ = nullptr;
    const Animation* anim_ = nullptr;
    int preferredHeight_ = 64;
    bool scrubbing_ = false;
    DragState drag_;
    PieceId targetPiece_ = kInvalidPiece;
    AnimationChannel targetChannel_ = AnimationChannel::Rotation;
    bool hasSelectedKey_ = false;
    PieceId selectedKeyPiece_ = kInvalidPiece;
    AnimationChannel selectedKeyChannel_ = AnimationChannel::Rotation;
    int selectedKeyIndex_ = -1;
    double currentTime_ = 0.0;
};

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent) {
    setMinimumHeight(64);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setToolTip(QStringLiteral("Лента времени: клик — переход по времени, клик по ромбу — выбор ключа, "
                              "перетаскивание ромба — перенос ключа, двойной клик по строке — выбор трека"));
}

void TimelineWidget::setCallbacks(TimelineCallbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void TimelineWidget::setAnimationData(const Model* model, const Animation* animation) {
    model_ = model;
    anim_ = animation;
    scrubbing_ = false;
    drag_ = DragState{};
    const int rows = anim_ ? std::max(1, static_cast<int>(anim_->tracks.size())) : 0;
    preferredHeight_ = anim_ ? (kHeaderHeight + rows * kRowHeight + 2) : 64;
    if (minimumHeight() != preferredHeight_) setMinimumHeight(preferredHeight_);
    updateGeometry();
    update();
}

void TimelineWidget::setInteractionState(PieceId targetPiece, AnimationChannel targetChannel, bool hasSelectedKey,
                                         PieceId selectedKeyPiece, AnimationChannel selectedKeyChannel,
                                         int selectedKeyIndex, double currentTime) {
    targetPiece_ = targetPiece;
    targetChannel_ = targetChannel;
    hasSelectedKey_ = hasSelectedKey;
    selectedKeyPiece_ = selectedKeyPiece;
    selectedKeyChannel_ = selectedKeyChannel;
    selectedKeyIndex_ = selectedKeyIndex;
    currentTime_ = currentTime;
    update();
}

QSize TimelineWidget::sizeHint() const {
    return QSize(480, preferredHeight_);
}

int TimelineWidget::labelWidth() const {
    return std::min(kLabelWidth, std::max(70, width() / 3));
}

int TimelineWidget::timelineLeft() const {
    return labelWidth() + kPadLeft;
}

int TimelineWidget::timelineRight() const {
    const int right = width() - kPadRight;
    return std::max(timelineLeft() + 1, right);
}

double TimelineWidget::duration() const {
    return anim_ ? std::max(kMinAnimationDuration, anim_->duration) : kMinAnimationDuration;
}

double TimelineWidget::timeToX(double time) const {
    const double dur = duration();
    const double clamped = std::clamp(time, 0.0, dur);
    const double left = static_cast<double>(timelineLeft());
    const double span = static_cast<double>(timelineRight() - timelineLeft());
    return left + clamped / dur * span;
}

double TimelineWidget::xToTime(double x, bool snap) const {
    const double left = static_cast<double>(timelineLeft());
    const double right = static_cast<double>(timelineRight());
    const double dur = duration();
    double time = std::clamp((x - left) / std::max(1.0, right - left), 0.0, 1.0) * dur;
    if (snap) {
        time = std::round(time / kSnapSeconds) * kSnapSeconds;
        time = std::round(time * 10000.0) / 10000.0;
    }
    return std::clamp(time, 0.0, dur);
}

int TimelineWidget::rowAt(double y) const {
    if (!anim_ || y < static_cast<double>(kHeaderHeight)) return -1;
    const int index = static_cast<int>((y - static_cast<double>(kHeaderHeight)) / static_cast<double>(kRowHeight));
    if (index < 0 || index >= static_cast<int>(anim_->tracks.size())) return -1;
    return index;
}

int TimelineWidget::keyAt(const AnimationTrack& track, double x) const {
    int hit = -1;
    double best = kKeyHitRadius + 1e-9;
    const int count = static_cast<int>(track.keyframes.size());
    for (int i = 0; i < count; ++i) {
        const double keyX = timeToX(track.keyframes[static_cast<size_t>(i)].time);
        const double distance = std::fabs(x - keyX);
        if (distance <= best) {
            best = distance;
            hit = i;
        }
    }
    return hit;
}

void TimelineWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    const QPalette pal = palette();
    const QColor windowCol = pal.color(QPalette::Window);
    const QColor baseCol = pal.color(QPalette::Base);
    QColor altCol = pal.color(QPalette::AlternateBase);
    const QColor textCol = pal.color(QPalette::Text);
    const QColor midCol = pal.color(QPalette::Mid);
    QColor mutedCol = textCol;
    mutedCol.setAlpha(150);
    const bool darkBase = baseCol.lightness() < 128;
    if (altCol == baseCol) altCol = darkBase ? baseCol.lighter(108) : baseCol.darker(104);

    painter.fillRect(rect(), windowCol);
    if (!anim_ || !model_) {
        painter.fillRect(rect(), baseCol);
        painter.setPen(mutedCol);
        painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("Нет анимации. Создайте новую или добавьте шаблон."));
        return;
    }

    const int w = width();
    const int h = height();
    const int lw = labelWidth();
    const int left = timelineLeft();
    const int right = timelineRight();
    const double dur = duration();
    const int rowCount = static_cast<int>(anim_->tracks.size());
    const QColor markerOutline = darkBase ? QColor(250, 250, 250) : QColor(25, 25, 25);

    // Timeline canvas and alternating row backgrounds.
    painter.fillRect(QRect(lw, 0, w - lw, h), baseCol);
    for (int i = 0; i < rowCount; ++i) {
        const AnimationTrack& track = anim_->tracks[static_cast<size_t>(i)];
        const int y = kHeaderHeight + i * kRowHeight;
        const bool isTarget = track.piece == targetPiece_ && track.channel == targetChannel_;
        if (i % 2 == 1) painter.fillRect(QRect(lw, y, w - lw, kRowHeight), altCol);
        if (isTarget) {
            QColor highlight = pal.color(QPalette::Highlight);
            QColor labelHighlight = highlight;
            labelHighlight.setAlpha(46);
            painter.fillRect(QRect(0, y, lw, kRowHeight), labelHighlight);
            QColor rowHighlight = highlight;
            rowHighlight.setAlpha(20);
            painter.fillRect(QRect(lw, y, w - lw, kRowHeight), rowHighlight);
        }
    }

    // Ruler background.
    const QColor headerCol = baseCol.darker(112);
    painter.fillRect(QRect(lw, 0, w - lw, kHeaderHeight), headerCol);

    // Major grid lines, ruler ticks and minor ticks.
    const double major = chooseRulerStep(dur, static_cast<double>(right - left));
    const double minor = major / 5.0;
    const int majorCount = static_cast<int>(std::floor(dur / major + 1e-9));
    QColor gridCol = midCol;
    gridCol.setAlpha(70);
    QColor tickCol = textCol;
    tickCol.setAlpha(150);
    QColor minorCol = textCol;
    minorCol.setAlpha(85);
    for (int i = 0; i <= majorCount; ++i) {
        const double t = i * major;
        const double x = timeToX(t);
        painter.setPen(QPen(gridCol, 1.0));
        painter.drawLine(QPointF(x, static_cast<double>(kHeaderHeight)), QPointF(x, static_cast<double>(h)));
        painter.setPen(QPen(tickCol, 1.0));
        painter.drawLine(QPointF(x, static_cast<double>(kHeaderHeight - 7)),
                         QPointF(x, static_cast<double>(kHeaderHeight - 1)));
        if (i < majorCount) {
            painter.setPen(QPen(minorCol, 1.0));
            for (int j = 1; j < 5; ++j) {
                const double tm = t + j * minor;
                if (tm >= dur - 1e-9) break;
                const double mx = timeToX(tm);
                painter.drawLine(QPointF(mx, static_cast<double>(kHeaderHeight - 4)),
                                 QPointF(mx, static_cast<double>(kHeaderHeight - 1)));
            }
        }
    }

    // Ruler labels.
    const QFont baseFont = font();
    QFont rulerFont = baseFont;
    if (rulerFont.pointSizeF() > 0.0) {
        rulerFont.setPointSizeF(std::max(7.0, rulerFont.pointSizeF() - 1.0));
    } else if (rulerFont.pixelSize() > 0) {
        rulerFont.setPixelSize(std::max(9, rulerFont.pixelSize() - 2));
    }
    painter.setFont(rulerFont);
    painter.setPen(textCol);
    for (int i = 0; i <= majorCount; ++i) {
        const double t = i * major;
        const double lx = timeToX(t);
        QRectF labelRect(lx - 40.0, 0.0, 80.0, static_cast<double>(kHeaderHeight - 7));
        if (labelRect.left() < static_cast<double>(lw) + 1.0) labelRect.moveLeft(static_cast<double>(lw) + 1.0);
        if (labelRect.right() > static_cast<double>(w) - 1.0) labelRect.moveRight(static_cast<double>(w) - 1.0);
        painter.drawText(labelRect, Qt::AlignHCenter | Qt::AlignVCenter, formatRulerLabel(t, major));
    }
    painter.setFont(baseFont);

    // Label column header and separators.
    painter.setPen(mutedCol);
    painter.drawText(QRect(8, 0, lw - 16, kHeaderHeight), Qt::AlignVCenter | Qt::AlignLeft,
                     QStringLiteral("Время, с"));
    QColor sepCol = midCol;
    sepCol.setAlpha(120);
    painter.setPen(QPen(sepCol, 1.0));
    painter.drawLine(QPointF(0.0, static_cast<double>(kHeaderHeight) - 0.5),
                     QPointF(static_cast<double>(w), static_cast<double>(kHeaderHeight) - 0.5));
    painter.drawLine(QPointF(static_cast<double>(lw) + 0.5, 0.0),
                     QPointF(static_cast<double>(lw) + 0.5, static_cast<double>(h)));

    // Row labels, separators and empty-state hints.
    QColor rowSep = midCol;
    rowSep.setAlpha(65);
    if (rowCount == 0) {
        painter.setPen(mutedCol);
        painter.drawText(QRect(lw, kHeaderHeight, w - lw, kRowHeight), Qt::AlignCenter,
                         QStringLiteral("Добавьте ключевой кадр"));
        painter.setPen(QPen(rowSep, 1.0));
        painter.drawLine(QPointF(static_cast<double>(lw), static_cast<double>(kHeaderHeight + kRowHeight) + 0.5),
                         QPointF(static_cast<double>(w), static_cast<double>(kHeaderHeight + kRowHeight) + 0.5));
    } else {
        for (int i = 0; i < rowCount; ++i) {
            const AnimationTrack& track = anim_->tracks[static_cast<size_t>(i)];
            const int y = kHeaderHeight + i * kRowHeight;
            const bool isTarget = track.piece == targetPiece_ && track.channel == targetChannel_;
            QFont labelFont = baseFont;
            labelFont.setBold(isTarget);
            painter.setFont(labelFont);
            painter.setPen(textCol);
            const QString labelText =
                pieceDisplayName(*model_, track.piece) + QStringLiteral(" · ") + channelLabelRu(track.channel);
            const QString shown = QFontMetrics(labelFont).elidedText(labelText, Qt::ElideRight, lw - 18);
            painter.drawText(QRect(8, y, lw - 16, kRowHeight), Qt::AlignVCenter | Qt::AlignLeft, shown);
            painter.setFont(baseFont);
            painter.setPen(QPen(rowSep, 1.0));
            painter.drawLine(QPointF(0.0, static_cast<double>(y + kRowHeight) + 0.5),
                             QPointF(static_cast<double>(w), static_cast<double>(y + kRowHeight) + 0.5));
        }
    }

    // Keyframe markers.
    painter.setRenderHint(QPainter::Antialiasing, true);
    for (int i = 0; i < rowCount; ++i) {
        const AnimationTrack& track = anim_->tracks[static_cast<size_t>(i)];
        const double cy = static_cast<double>(kHeaderHeight) + (static_cast<double>(i) + 0.5) * kRowHeight;
        const bool isTarget = track.piece == targetPiece_ && track.channel == targetChannel_;
        const bool square = track.channel == AnimationChannel::Visibility;
        const int keyCount = static_cast<int>(track.keyframes.size());
        for (int k = 0; k < keyCount; ++k) {
            const bool dragged = drag_.active && drag_.piece == track.piece && drag_.channel == track.channel &&
                                 drag_.index == k;
            const double t = dragged ? drag_.newTime : track.keyframes[static_cast<size_t>(k)].time;
            const bool selected =
                dragged || (hasSelectedKey_ && selectedKeyPiece_ == track.piece &&
                            selectedKeyChannel_ == track.channel && selectedKeyIndex_ == k);
            const QPointF center(timeToX(t), cy);
            const QColor fill =
                selected ? QColor(255, 122, 0) : (isTarget ? QColor(243, 156, 18) : QColor(47, 128, 237));
            const double r = square ? 5.0 : 6.5;
            QPolygonF polygon;
            if (square) {
                polygon << QPointF(center.x() - r, center.y() - r) << QPointF(center.x() + r, center.y() - r)
                        << QPointF(center.x() + r, center.y() + r) << QPointF(center.x() - r, center.y() + r);
            } else {
                polygon << QPointF(center.x(), center.y() - r) << QPointF(center.x() + r, center.y())
                        << QPointF(center.x(), center.y() + r) << QPointF(center.x() - r, center.y());
            }
            painter.setBrush(fill);
            if (selected) {
                painter.setPen(QPen(markerOutline, 2.0));
            } else {
                QColor outline = markerOutline;
                outline.setAlpha(150);
                painter.setPen(QPen(outline, 1.0));
            }
            painter.drawPolygon(polygon);
        }
    }

    // Guide line for the keyframe being dragged.
    if (drag_.active && drag_.moved) {
        const double gx = timeToX(drag_.newTime);
        painter.setPen(QPen(QColor(255, 140, 0, 200), 1.2, Qt::DashLine));
        painter.drawLine(QPointF(gx, static_cast<double>(kHeaderHeight)), QPointF(gx, static_cast<double>(h)));
    }

    // Playhead with a draggable handle in the ruler.
    const double px = timeToX(currentTime_);
    const QColor playCol(255, 77, 79);
    painter.setPen(QPen(playCol, 1.4));
    painter.drawLine(QPointF(px, 2.0), QPointF(px, static_cast<double>(h)));
    QPolygonF handle;
    handle << QPointF(px - 5.5, 0.0) << QPointF(px + 5.5, 0.0) << QPointF(px + 5.5, 12.0)
           << QPointF(px, 17.5) << QPointF(px - 5.5, 12.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(playCol);
    painter.drawPolygon(handle);
    painter.setRenderHint(QPainter::Antialiasing, false);
}

void TimelineWidget::mousePressEvent(QMouseEvent* event) {
    if (!anim_ || !model_ || event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    const QPointF pos = event->position();
    const double lw = static_cast<double>(labelWidth());
    const bool snap = !event->modifiers().testFlag(Qt::AltModifier);

    if (pos.y() < static_cast<double>(kHeaderHeight)) {
        if (pos.x() >= lw && callbacks_.onRulerScrub) {
            scrubbing_ = true;
            callbacks_.onRulerScrub(xToTime(pos.x(), snap));
        }
        event->accept();
        return;
    }

    const int row = rowAt(pos.y());
    if (row < 0) {
        if (pos.x() >= lw && callbacks_.onRulerScrub) {
            scrubbing_ = true;
            callbacks_.onRulerScrub(xToTime(pos.x(), snap));
        }
        event->accept();
        return;
    }

    const AnimationTrack& track = anim_->tracks[static_cast<size_t>(row)];
    const PieceId piece = track.piece;
    const AnimationChannel channel = track.channel;
    if (pos.x() < lw) {
        if (callbacks_.onTrackSelected) callbacks_.onTrackSelected(piece, channel);
        event->accept();
        return;
    }

    const int keyIndex = keyAt(track, pos.x());
    if (keyIndex >= 0 && keyIndex < static_cast<int>(track.keyframes.size())) {
        const double keyTime = track.keyframes[static_cast<size_t>(keyIndex)].time;
        if (callbacks_.onKeySelected) callbacks_.onKeySelected(piece, channel, keyIndex);
        drag_ = DragState{};
        drag_.active = true;
        drag_.piece = piece;
        drag_.channel = channel;
        drag_.index = keyIndex;
        drag_.origTime = keyTime;
        drag_.newTime = keyTime;
        scrubbing_ = false;
        update();
        event->accept();
        return;
    }

    if (callbacks_.onRowScrub) {
        scrubbing_ = true;
        callbacks_.onRowScrub(piece, channel, xToTime(pos.x(), snap));
    }
    event->accept();
}

void TimelineWidget::mouseMoveEvent(QMouseEvent* event) {
    if (drag_.active) {
        if (!(event->buttons() & Qt::LeftButton)) return;
        const bool snap = !event->modifiers().testFlag(Qt::AltModifier);
        const double t = xToTime(event->position().x(), snap);
        if (std::fabs(t - drag_.newTime) > 1e-9) {
            drag_.newTime = t;
            drag_.moved = std::fabs(t - drag_.origTime) > 1e-4;
            update();
        }
        event->accept();
        return;
    }
    if (scrubbing_) {
        if (!(event->buttons() & Qt::LeftButton)) return;
        const bool snap = !event->modifiers().testFlag(Qt::AltModifier);
        if (callbacks_.onRulerScrub) callbacks_.onRulerScrub(xToTime(event->position().x(), snap));
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void TimelineWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    if (drag_.active) {
        const DragState finished = drag_;
        drag_ = DragState{};
        update();
        if (finished.moved && std::fabs(finished.newTime - finished.origTime) > 1e-4 && callbacks_.onKeyMoved) {
            callbacks_.onKeyMoved(finished.piece, finished.channel, finished.index, finished.origTime,
                                  finished.newTime);
        }
        event->accept();
        return;
    }
    if (scrubbing_) {
        scrubbing_ = false;
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void TimelineWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (!anim_ || !model_ || event->button() != Qt::LeftButton) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    scrubbing_ = false;
    drag_ = DragState{};
    const QPointF pos = event->position();
    const double lw = static_cast<double>(labelWidth());
    const bool snap = !event->modifiers().testFlag(Qt::AltModifier);

    if (pos.y() < static_cast<double>(kHeaderHeight)) {
        if (pos.x() >= lw && callbacks_.onRulerScrub) callbacks_.onRulerScrub(xToTime(pos.x(), snap));
        event->accept();
        return;
    }
    const int row = rowAt(pos.y());
    if (row < 0) {
        if (pos.x() >= lw && callbacks_.onRulerScrub) callbacks_.onRulerScrub(xToTime(pos.x(), snap));
        event->accept();
        return;
    }
    const AnimationTrack& track = anim_->tracks[static_cast<size_t>(row)];
    const PieceId piece = track.piece;
    const AnimationChannel channel = track.channel;
    if (pos.x() < lw) {
        if (callbacks_.onTrackSelected) callbacks_.onTrackSelected(piece, channel);
        event->accept();
        return;
    }
    if (callbacks_.onRowScrub) callbacks_.onRowScrub(piece, channel, xToTime(pos.x(), snap));
    event->accept();
}

struct UiGuard {
    bool& flag;
    bool previous;
    explicit UiGuard(bool& f) : flag(f), previous(f) { flag = true; }
    ~UiGuard() { flag = previous; }
    UiGuard(const UiGuard&) = delete;
    UiGuard& operator=(const UiGuard&) = delete;
};

} // namespace

struct AnimationPanel::Impl {
    struct StateSnapshot {
        std::string animName;
        int animIndex = -1;
        double time = 0.0;
        bool previewActive = false;
        bool playing = false;
        bool hasKey = false;
        PieceId keyPiece = kInvalidPiece;
        AnimationChannel keyChannel = AnimationChannel::Rotation;
        int keyIndex = -1;
        double keyTime = 0.0;
        PieceId targetPiece = kInvalidPiece;
        AnimationChannel targetChannel = AnimationChannel::Rotation;
        bool targetFollows = true;
    };

    AnimationPanel* q = nullptr;
    EditorContext* ctx = nullptr;

    // Top row: animation management.
    QComboBox* animCombo = nullptr;
    QPushButton* newBtn = nullptr;
    QPushButton* renameBtn = nullptr;
    QPushButton* deleteBtn = nullptr;
    QDoubleSpinBox* durationSpin = nullptr;
    QCheckBox* loopCheck = nullptr;
    QDoubleSpinBox* speedSpin = nullptr;

    // Second row: transport and templates.
    QPushButton* playBtn = nullptr;
    QPushButton* stopBtn = nullptr;
    QPushButton* prevFrameBtn = nullptr;
    QPushButton* nextFrameBtn = nullptr;
    QLabel* timeLabel = nullptr;
    QComboBox* templateCombo = nullptr;
    QPushButton* addTemplateBtn = nullptr;
    QWidget* vectorSpinsWidget = nullptr;
    QWidget* visWidget = nullptr;

    // Timeline.
    TimelineWidget* timeline = nullptr;
    QScrollArea* timelineScroll = nullptr;

    // Bottom row: keyframe controls.
    QComboBox* pieceCombo = nullptr;
    QComboBox* channelCombo = nullptr;
    QDoubleSpinBox* valueSpin[3] = {nullptr, nullptr, nullptr};
    QCheckBox* visibleCheck = nullptr;
    QPushButton* setKeyBtn = nullptr;
    QPushButton* deleteKeyBtn = nullptr;
    QPushButton* clearTrackBtn = nullptr;

    std::vector<AnimationTemplate> templates;

    // Playback state (preview only, never stored in the model).
    QTimer timer;
    QElapsedTimer clock;
    double currentTime = 0.0;
    double speed = 1.0;
    bool playing = false;
    bool previewActive = false;

    // Selection state.
    std::string currentAnimName;
    int currentAnimIndex = -1;
    int forceSelectIndex = -1;
    PieceId targetPiece = kInvalidPiece;
    AnimationChannel targetChannel = AnimationChannel::Rotation;
    bool targetFollowsActive = true;
    bool hasSelectedKey = false;
    PieceId selectedKeyPiece = kInvalidPiece;
    AnimationChannel selectedKeyChannel = AnimationChannel::Rotation;
    int selectedKeyIndex = -1;
    double selectedKeyTime = 0.0;

    bool updatingUi = false;

    // --- UI construction ---------------------------------------------------

    void buildUi() {
        auto* root = new QVBoxLayout(q);
        root->setContentsMargins(6, 4, 6, 4);
        root->setSpacing(4);

        // Row 1: animation selection, management and basic settings.
        auto* row1 = new QHBoxLayout();
        row1->setSpacing(6);
        auto* animLabel = new QLabel(QStringLiteral("Анимация:"), q);
        animCombo = new QComboBox(q);
        animCombo->setMinimumWidth(180);
        animCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        animCombo->setToolTip(QStringLiteral("Текущая анимация модели"));
        newBtn = new QPushButton(QStringLiteral("Новая"), q);
        newBtn->setToolTip(QStringLiteral("Создать новую анимацию"));
        renameBtn = new QPushButton(QStringLiteral("Переименовать"), q);
        renameBtn->setToolTip(QStringLiteral("Переименовать текущую анимацию"));
        deleteBtn = new QPushButton(QStringLiteral("Удалить"), q);
        deleteBtn->setToolTip(QStringLiteral("Удалить текущую анимацию (можно отменить)"));
        auto* durationLabel = new QLabel(QStringLiteral("Длительность:"), q);
        durationSpin = new QDoubleSpinBox(q);
        durationSpin->setRange(kMinAnimationDuration, kMaxAnimationDuration);
        durationSpin->setSingleStep(0.1);
        durationSpin->setDecimals(2);
        durationSpin->setSuffix(QStringLiteral(" с"));
        durationSpin->setKeyboardTracking(false);
        durationSpin->setValue(2.0);
        durationSpin->setMinimumWidth(88);
        durationSpin->setToolTip(QStringLiteral("Длительность текущей анимации в секундах"));
        loopCheck = new QCheckBox(QStringLiteral("Цикл"), q);
        loopCheck->setChecked(true);
        loopCheck->setToolTip(QStringLiteral("Зациклить воспроизведение"));
        auto* speedLabel = new QLabel(QStringLiteral("Скорость:"), q);
        speedSpin = new QDoubleSpinBox(q);
        speedSpin->setRange(0.1, 4.0);
        speedSpin->setSingleStep(0.05);
        speedSpin->setDecimals(2);
        speedSpin->setSuffix(QStringLiteral("x"));
        speedSpin->setKeyboardTracking(false);
        speedSpin->setValue(1.0);
        speedSpin->setMinimumWidth(76);
        speedSpin->setToolTip(QStringLiteral("Скорость воспроизведения (предпросмотр, не сохраняется в модели)"));

        row1->addWidget(animLabel);
        row1->addWidget(animCombo, 1);
        row1->addWidget(newBtn);
        row1->addWidget(renameBtn);
        row1->addWidget(deleteBtn);
        row1->addSpacing(6);
        row1->addWidget(durationLabel);
        row1->addWidget(durationSpin);
        row1->addWidget(loopCheck);
        row1->addSpacing(6);
        row1->addWidget(speedLabel);
        row1->addWidget(speedSpin);
        root->addLayout(row1);

        // Row 2: transport, time readout and templates.
        auto* row2 = new QHBoxLayout();
        row2->setSpacing(6);
        playBtn = new QPushButton(QStringLiteral("▶ Играть"), q);
        playBtn->setToolTip(QStringLiteral("Воспроизвести или приостановить предпросмотр"));
        stopBtn = new QPushButton(QStringLiteral("⏹ Стоп"), q);
        stopBtn->setToolTip(QStringLiteral("Остановить воспроизведение, сбросить время и очистить предпросмотр"));
        prevFrameBtn = new QPushButton(QStringLiteral("◀ Кадр"), q);
        prevFrameBtn->setToolTip(QStringLiteral("Шаг назад на 1/30 с"));
        nextFrameBtn = new QPushButton(QStringLiteral("Кадр ▶"), q);
        nextFrameBtn->setToolTip(QStringLiteral("Шаг вперёд на 1/30 с"));
        timeLabel = new QLabel(QStringLiteral("0.00 / 0.00 с"), q);
        timeLabel->setAlignment(Qt::AlignCenter);
        timeLabel->setMinimumWidth(124);
        timeLabel->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        timeLabel->setToolTip(QStringLiteral("Текущее время / длительность"));
        auto* templateLabel = new QLabel(QStringLiteral("Шаблон:"), q);
        templateCombo = new QComboBox(q);
        templateCombo->setMinimumWidth(200);
        templateCombo->setMaximumWidth(360);
        templateCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        templateCombo->setToolTip(QStringLiteral("Готовый шаблон анимации"));
        addTemplateBtn = new QPushButton(QStringLiteral("Добавить шаблон"), q);
        addTemplateBtn->setToolTip(
            QStringLiteral("Создать анимацию по выбранному шаблону для активной детали"));

        row2->addWidget(playBtn);
        row2->addWidget(stopBtn);
        row2->addWidget(prevFrameBtn);
        row2->addWidget(nextFrameBtn);
        row2->addWidget(timeLabel);
        row2->addStretch(1);
        row2->addWidget(templateLabel);
        row2->addWidget(templateCombo, 1);
        row2->addWidget(addTemplateBtn);
        root->addLayout(row2);

        // Middle: timeline inside a vertically scrollable area.
        timeline = new TimelineWidget(q);
        timeline->setObjectName(QStringLiteral("rmeAnimationTimeline"));
        timelineScroll = new QScrollArea(q);
        timelineScroll->setObjectName(QStringLiteral("rmeAnimationTimelineScroll"));
        timelineScroll->setWidgetResizable(true);
        timelineScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        timelineScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        timelineScroll->setFrameShape(QFrame::StyledPanel);
        timelineScroll->setWidget(timeline);
        root->addWidget(timelineScroll, 1);

        // Row 4: keyframe controls for the selected piece/channel.
        auto* row4 = new QHBoxLayout();
        row4->setSpacing(6);
        auto* keyLabel = new QLabel(QStringLiteral("Ключ:"), q);
        pieceCombo = new QComboBox(q);
        pieceCombo->setMinimumWidth(120);
        pieceCombo->setMaximumWidth(220);
        pieceCombo->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        pieceCombo->setToolTip(QStringLiteral("Целевая деталь для ключевых кадров"));
        auto* dotLabel = new QLabel(QStringLiteral("·"), q);
        channelCombo = new QComboBox(q);
        channelCombo->setMinimumWidth(104);
        channelCombo->setToolTip(QStringLiteral("Канал анимации"));
        channelCombo->addItem(QStringLiteral("Позиция"), static_cast<int>(AnimationChannel::Position));
        channelCombo->addItem(QStringLiteral("Вращение"), static_cast<int>(AnimationChannel::Rotation));
        channelCombo->addItem(QStringLiteral("Масштаб"), static_cast<int>(AnimationChannel::Scale));
        channelCombo->addItem(QStringLiteral("Видимость"), static_cast<int>(AnimationChannel::Visibility));
        channelCombo->setCurrentIndex(channelToComboIndex(AnimationChannel::Rotation));

        vectorSpinsWidget = new QWidget(q);
        auto* spinLayout = new QHBoxLayout(vectorSpinsWidget);
        spinLayout->setContentsMargins(0, 0, 0, 0);
        spinLayout->setSpacing(4);
        const char* prefixes[3] = {"X: ", "Y: ", "Z: "};
        for (int i = 0; i < 3; ++i) {
            valueSpin[i] = new QDoubleSpinBox(q);
            valueSpin[i]->setRange(-100000.0, 100000.0);
            valueSpin[i]->setSingleStep(0.1);
            valueSpin[i]->setDecimals(3);
            valueSpin[i]->setPrefix(QString::fromLatin1(prefixes[i]));
            valueSpin[i]->setMinimumWidth(92);
            valueSpin[i]->setToolTip(QStringLiteral("Значение канала (для вращения — градусы)"));
            spinLayout->addWidget(valueSpin[i]);
        }
        visWidget = new QWidget(q);
        auto* visLayout = new QHBoxLayout(visWidget);
        visLayout->setContentsMargins(0, 0, 0, 0);
        visLayout->setSpacing(0);
        visibleCheck = new QCheckBox(QStringLiteral("Видима"), q);
        visibleCheck->setToolTip(QStringLiteral("Видимость детали в ключевом кадре"));
        visLayout->addWidget(visibleCheck);
        visWidget->setVisible(false);

        setKeyBtn = new QPushButton(QStringLiteral("Поставить ключ"), q);
        setKeyBtn->setToolTip(QStringLiteral("Добавить или обновить ключевой кадр в текущее время"));
        deleteKeyBtn = new QPushButton(QStringLiteral("Удалить ключ"), q);
        deleteKeyBtn->setToolTip(QStringLiteral("Удалить ключевой кадр в текущее время"));
        clearTrackBtn = new QPushButton(QStringLiteral("Очистить трек"), q);
        clearTrackBtn->setToolTip(QStringLiteral("Удалить все ключевые кадры выбранного канала детали"));

        row4->addWidget(keyLabel);
        row4->addWidget(pieceCombo);
        row4->addWidget(dotLabel);
        row4->addWidget(channelCombo);
        row4->addWidget(vectorSpinsWidget);
        row4->addWidget(visWidget);
        row4->addStretch(1);
        row4->addWidget(setKeyBtn);
        row4->addWidget(deleteKeyBtn);
        row4->addWidget(clearTrackBtn);
        root->addLayout(row4);

        templates = allAnimationTemplates();
        for (AnimationTemplate tmpl : templates) {
            templateCombo->addItem(QString::fromUtf8(animationTemplateLabel(tmpl)));
        }
        addTemplateBtn->setEnabled(!templates.empty());
    }

    void wireSignals() {
        QObject::connect(animCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), q,
                         [this](int index) { onAnimComboChanged(index); });
        QObject::connect(newBtn, &QPushButton::clicked, q, [this] { onNewAnimation(); });
        QObject::connect(renameBtn, &QPushButton::clicked, q, [this] { onRenameAnimation(); });
        QObject::connect(deleteBtn, &QPushButton::clicked, q, [this] { onDeleteAnimation(); });
        QObject::connect(durationSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), q,
                         [this](double value) { onDurationChanged(value); });
        QObject::connect(loopCheck, &QCheckBox::toggled, q, [this](bool checked) { onLoopToggled(checked); });
        QObject::connect(speedSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), q,
                         [this](double value) { onSpeedChanged(value); });
        QObject::connect(playBtn, &QPushButton::clicked, q, [this] { onPlayPause(); });
        QObject::connect(stopBtn, &QPushButton::clicked, q, [this] { onStop(); });
        QObject::connect(prevFrameBtn, &QPushButton::clicked, q, [this] { onStepFrame(-1); });
        QObject::connect(nextFrameBtn, &QPushButton::clicked, q, [this] { onStepFrame(1); });
        QObject::connect(addTemplateBtn, &QPushButton::clicked, q, [this] { onAddTemplate(); });
        QObject::connect(pieceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), q,
                         [this](int) { onPieceComboChanged(); });
        QObject::connect(channelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), q,
                         [this](int) { onChannelComboChanged(); });
        for (int i = 0; i < 3; ++i) {
            QObject::connect(valueSpin[i], QOverload<double>::of(&QDoubleSpinBox::valueChanged), q,
                             [this](double) { onTargetValueEdited(); });
        }
        QObject::connect(visibleCheck, &QCheckBox::toggled, q, [this](bool) { onTargetValueEdited(); });
        QObject::connect(setKeyBtn, &QPushButton::clicked, q, [this] { onSetKey(); });
        QObject::connect(deleteKeyBtn, &QPushButton::clicked, q, [this] { onDeleteKey(); });
        QObject::connect(clearTrackBtn, &QPushButton::clicked, q, [this] { onClearTrack(); });

        TimelineCallbacks callbacks;
        callbacks.onRulerScrub = [this](double t) { onRulerScrub(t); };
        callbacks.onRowScrub = [this](PieceId piece, AnimationChannel channel, double t) {
            onRowScrub(piece, channel, t);
        };
        callbacks.onTrackSelected = [this](PieceId piece, AnimationChannel channel) {
            onTrackSelected(piece, channel);
        };
        callbacks.onKeySelected = [this](PieceId piece, AnimationChannel channel, int index) {
            onKeySelected(piece, channel, index);
        };
        callbacks.onKeyMoved = [this](PieceId piece, AnimationChannel channel, int index, double oldTime,
                                      double newTime) { onKeyMoved(piece, channel, index, oldTime, newTime); };
        timeline->setCallbacks(std::move(callbacks));

        timer.setInterval(16);
        timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer, &QTimer::timeout, q, [this] { onTick(); });

        if (ctx) {
            QObject::connect(ctx, &EditorContext::modelChanged, q, [this] { refreshAll(); });
            QObject::connect(ctx, &EditorContext::selectionChanged, q, [this] { onContextSelectionChanged(); });
            QObject::connect(ctx, &QObject::destroyed, q, [this](QObject*) { onContextDestroyed(); });
        }
    }

    void shutdown() {
        timer.stop();
        playing = false;
        previewActive = false;
        if (timeline) timeline->setCallbacks(TimelineCallbacks{});
        if (ctx) {
            QObject::disconnect(ctx, nullptr, q, nullptr);
            ctx->clearAnimationPose();
        }
        QObject::disconnect(&timer, nullptr, q, nullptr);
        QObject* widgets[] = {animCombo,       newBtn,        renameBtn,      deleteBtn,   durationSpin,
                              loopCheck,       speedSpin,     playBtn,        stopBtn,     prevFrameBtn,
                              nextFrameBtn,    templateCombo, addTemplateBtn, pieceCombo,  channelCombo,
                              valueSpin[0],    valueSpin[1],  valueSpin[2],   visibleCheck, setKeyBtn,
                              deleteKeyBtn,    clearTrackBtn};
        for (QObject* widget : widgets) {
            if (widget) QObject::disconnect(widget, nullptr, q, nullptr);
        }
    }

    // --- State helpers -----------------------------------------------------

    const Animation* currentAnimation() const {
        if (!ctx) return nullptr;
        const auto& animations = ctx->document().model().animations;
        if (currentAnimIndex < 0 || currentAnimIndex >= static_cast<int>(animations.size())) return nullptr;
        const Animation& animation = animations[static_cast<size_t>(currentAnimIndex)];
        if (!currentAnimName.empty() && animation.name != currentAnimName) return nullptr;
        return &animation;
    }

    StateSnapshot captureState() const {
        StateSnapshot snapshot;
        snapshot.animName = currentAnimName;
        snapshot.animIndex = currentAnimIndex;
        snapshot.time = currentTime;
        snapshot.previewActive = previewActive;
        snapshot.playing = playing;
        snapshot.hasKey = hasSelectedKey;
        snapshot.keyPiece = selectedKeyPiece;
        snapshot.keyChannel = selectedKeyChannel;
        snapshot.keyIndex = selectedKeyIndex;
        snapshot.keyTime = selectedKeyTime;
        snapshot.targetPiece = targetPiece;
        snapshot.targetChannel = targetChannel;
        snapshot.targetFollows = targetFollowsActive;
        return snapshot;
    }

    void restoreState(const StateSnapshot& snapshot) {
        forceSelectIndex = -1;
        currentAnimName = snapshot.animName;
        currentAnimIndex = snapshot.animIndex;
        currentTime = snapshot.time;
        previewActive = snapshot.previewActive || snapshot.playing;
        playing = false;
        hasSelectedKey = snapshot.hasKey;
        selectedKeyPiece = snapshot.keyPiece;
        selectedKeyChannel = snapshot.keyChannel;
        selectedKeyIndex = snapshot.keyIndex;
        selectedKeyTime = snapshot.keyTime;
        targetPiece = snapshot.targetPiece;
        targetChannel = snapshot.targetChannel;
        targetFollowsActive = snapshot.targetFollows;
    }

    void applyPreviewAtCurrentTime() {
        if (!ctx) return;
        if (const Animation* animation = currentAnimation()) {
            ctx->setAnimationPose(evaluateAnimation(*animation, currentTime));
        } else {
            ctx->clearAnimationPose();
        }
    }

    void pausePlaybackForEdit() {
        if (!playing) return;
        timer.stop();
        playing = false;
        previewActive = true;
        updateTransportUi();
    }

    void updateTransportUi() {
        if (!playBtn) return;
        playBtn->setText(playing ? QStringLiteral("⏸ Пауза") : QStringLiteral("▶ Играть"));
    }

    void updateTimeText() {
        if (!timeLabel) return;
        const Animation* animation = currentAnimation();
        const double duration = animation ? std::max(0.0, animation->duration) : 0.0;
        timeLabel->setText(
            QStringLiteral("%1 / %2 с").arg(currentTime, 0, 'f', 2).arg(duration, 0, 'f', 2));
    }

    void pushTimelineState() {
        if (!timeline) return;
        timeline->setInteractionState(targetPiece, targetChannel, hasSelectedKey, selectedKeyPiece,
                                      selectedKeyChannel, selectedKeyIndex, currentTime);
    }

    void syncTimeWidgets() {
        updateTransportUi();
        updateTimeText();
        pushTimelineState();
    }

    void selectKeyNear(PieceId piece, AnimationChannel channel, double time, double epsilon) {
        hasSelectedKey = false;
        const Animation* animation = currentAnimation();
        if (!animation) return;
        const AnimationTrack* track = findTrack(*animation, piece, channel);
        if (!track) return;
        int best = -1;
        double bestDistance = epsilon + 1e-12;
        const int count = static_cast<int>(track->keyframes.size());
        for (int i = 0; i < count; ++i) {
            const double distance = std::fabs(track->keyframes[static_cast<size_t>(i)].time - time);
            if (distance <= bestDistance) {
                bestDistance = distance;
                best = i;
            }
        }
        if (best < 0) return;
        hasSelectedKey = true;
        selectedKeyPiece = piece;
        selectedKeyChannel = channel;
        selectedKeyIndex = best;
        selectedKeyTime = track->keyframes[static_cast<size_t>(best)].time;
    }

    void beginPreview() {
        if (!ctx) return;
        previewActive = true;
        applyPreviewAtCurrentTime();
        refreshKeyControls(true);
        syncTimeWidgets();
    }

    // --- Refresh -----------------------------------------------------------

    void refreshAll() {
        if (!ctx || !q) return;
        const Model& model = ctx->document().model();
        const auto& animations = model.animations;
        const int animCount = static_cast<int>(animations.size());

        const std::string prevName = currentAnimName;
        const int prevIndex = currentAnimIndex;

        int chosen = -1;
        if (animCount > 0) {
            if (forceSelectIndex >= 0) {
                chosen = std::clamp(forceSelectIndex, 0, animCount - 1);
            } else if (!currentAnimName.empty() && prevIndex >= 0 && prevIndex < animCount &&
                       animations[static_cast<size_t>(prevIndex)].name == currentAnimName) {
                // Keep the exact entry when the name still sits at the same index
                // (also disambiguates loaded duplicates); otherwise look up by name.
                chosen = prevIndex;
            } else {
                if (!currentAnimName.empty()) {
                    for (int i = 0; i < animCount; ++i) {
                        if (animations[static_cast<size_t>(i)].name == currentAnimName) {
                            chosen = i;
                            break;
                        }
                    }
                }
                if (chosen < 0) chosen = 0;
            }
        }
        forceSelectIndex = -1;

        const bool sameAnim =
            chosen >= 0 && prevIndex >= 0 && animations[static_cast<size_t>(chosen)].name == prevName;
        currentAnimIndex = chosen;
        currentAnimName = chosen >= 0 ? animations[static_cast<size_t>(chosen)].name : std::string();

        if (!sameAnim) {
            const bool hadAnim = prevIndex >= 0;
            const bool wasActive = playing || previewActive;
            if (playing) {
                timer.stop();
                playing = false;
            }
            if (hadAnim || wasActive) {
                ctx->clearAnimationPose();
                previewActive = false;
                playing = false;
                currentTime = 0.0;
            }
            hasSelectedKey = false;
        }

        if (chosen >= 0) {
            const double duration = animations[static_cast<size_t>(chosen)].duration;
            currentTime = std::clamp(currentTime, 0.0, std::max(0.0, duration));
        } else {
            currentTime = 0.0;
            previewActive = false;
            if (playing) {
                timer.stop();
                playing = false;
            }
        }

        if (chosen >= 0 && sameAnim) {
            const Animation& animation = animations[static_cast<size_t>(chosen)];
            if (playing) {
                if (!timer.isActive()) {
                    clock.restart();
                    timer.start();
                }
                ctx->setAnimationPose(evaluateAnimation(animation, currentTime));
                previewActive = true;
            } else if (previewActive) {
                ctx->setAnimationPose(evaluateAnimation(animation, currentTime));
            }
        }

        // Resolve the target piece for key controls.
        const PieceId active = ctx->activePiece();
        const bool activeValid = model.findPiece(active) != nullptr;
        if (targetFollowsActive && activeValid) targetPiece = active;
        if (!model.findPiece(targetPiece)) {
            if (activeValid) {
                targetPiece = active;
            } else if (model.findPiece(kRootPieceId)) {
                targetPiece = kRootPieceId;
            } else if (!model.pieces.empty()) {
                targetPiece = model.pieces.front().id;
            } else {
                targetPiece = kInvalidPiece;
            }
            targetFollowsActive = true;
            hasSelectedKey = false;
        }

        // Keep key selection valid across model edits (indices may shift).
        if (hasSelectedKey) {
            const AnimationTrack* track =
                chosen >= 0 ? findTrack(animations[static_cast<size_t>(chosen)], selectedKeyPiece, selectedKeyChannel)
                            : nullptr;
            if (!track) {
                hasSelectedKey = false;
            } else {
                const auto& keys = track->keyframes;
                const int keyCount = static_cast<int>(keys.size());
                if (selectedKeyIndex >= 0 && selectedKeyIndex < keyCount &&
                    std::fabs(keys[static_cast<size_t>(selectedKeyIndex)].time - selectedKeyTime) < 1e-3) {
                    selectedKeyTime = keys[static_cast<size_t>(selectedKeyIndex)].time;
                } else {
                    int best = -1;
                    double bestDistance = 5e-3;
                    for (int i = 0; i < keyCount; ++i) {
                        const double distance = std::fabs(keys[static_cast<size_t>(i)].time - selectedKeyTime);
                        if (distance < bestDistance) {
                            bestDistance = distance;
                            best = i;
                        }
                    }
                    if (best >= 0) {
                        selectedKeyIndex = best;
                        selectedKeyTime = keys[static_cast<size_t>(best)].time;
                    } else {
                        hasSelectedKey = false;
                    }
                }
            }
        }

        // Animation combo.
        {
            UiGuard guard(updatingUi);
            animCombo->clear();
            for (int i = 0; i < animCount; ++i) {
                const Animation& animation = animations[static_cast<size_t>(i)];
                animCombo->addItem(QStringLiteral("%1 (%2 с)")
                                       .arg(QString::fromStdString(animation.name),
                                            QString::number(animation.duration, 'f', 2)));
            }
            animCombo->setCurrentIndex(chosen);
            animCombo->setEnabled(animCount > 0);
        }

        // Piece combo (all model pieces).
        {
            UiGuard guard(updatingUi);
            pieceCombo->clear();
            for (const Piece& piece : model.pieces) {
                pieceCombo->addItem(pieceDisplayName(model, piece.id), static_cast<uint>(piece.id));
            }
            pieceCombo->setEnabled(!model.pieces.empty());
        }

        const bool hasAnim = chosen >= 0;
        {
            UiGuard guard(updatingUi);
            if (hasAnim) {
                const Animation& animation = animations[static_cast<size_t>(chosen)];
                durationSpin->setValue(animation.duration);
                loopCheck->setChecked(animation.loop);
            } else {
                durationSpin->setValue(2.0);
                loopCheck->setChecked(true);
            }
        }
        renameBtn->setEnabled(hasAnim);
        deleteBtn->setEnabled(hasAnim);
        durationSpin->setEnabled(hasAnim);
        loopCheck->setEnabled(hasAnim);
        playBtn->setEnabled(hasAnim);
        prevFrameBtn->setEnabled(hasAnim);
        nextFrameBtn->setEnabled(hasAnim);
        stopBtn->setEnabled(true);
        addTemplateBtn->setEnabled(!templates.empty());

        refreshKeyControls(true);
        updateTransportUi();
        updateTimeText();
        if (timeline) {
            timeline->setAnimationData(&model, hasAnim ? &animations[static_cast<size_t>(chosen)] : nullptr);
        }
        pushTimelineState();
    }

    void refreshKeyControls(bool loadValues) {
        if (!ctx) return;
        const Model& model = ctx->document().model();
        if (!model.findPiece(targetPiece)) {
            const PieceId active = ctx->activePiece();
            if (model.findPiece(active)) {
                targetPiece = active;
            } else if (model.findPiece(kRootPieceId)) {
                targetPiece = kRootPieceId;
            } else if (!model.pieces.empty()) {
                targetPiece = model.pieces.front().id;
            } else {
                targetPiece = kInvalidPiece;
            }
            targetFollowsActive = true;
            hasSelectedKey = false;
        }
        const Animation* animation = currentAnimation();
        const bool hasAnim = animation != nullptr;
        const bool hasPiece = model.findPiece(targetPiece) != nullptr;
        const bool visibility = targetChannel == AnimationChannel::Visibility;

        {
            UiGuard guard(updatingUi);
            int pieceIndex = -1;
            for (int i = 0; i < pieceCombo->count(); ++i) {
                if (pieceCombo->itemData(i).toUInt() == static_cast<uint>(targetPiece)) {
                    pieceIndex = i;
                    break;
                }
            }
            if (pieceCombo->currentIndex() != pieceIndex) pieceCombo->setCurrentIndex(pieceIndex);
            const int channelIndex = channelToComboIndex(targetChannel);
            if (channelCombo->currentIndex() != channelIndex) channelCombo->setCurrentIndex(channelIndex);
            vectorSpinsWidget->setVisible(!visibility);
            visWidget->setVisible(visibility);
            const QString suffix = targetChannel == AnimationChannel::Rotation ? QStringLiteral("°") : QString();
            for (int i = 0; i < 3; ++i) {
                if (valueSpin[i]->suffix() != suffix) valueSpin[i]->setSuffix(suffix);
            }
            if (loadValues) {
                Vec3 value(0.0f);
                if (targetChannel == AnimationChannel::Scale) value = Vec3(1.0f);
                bool visible = true;
                bool haveKey = false;
                if (animation) {
                    if (const AnimationTrack* track = findTrack(*animation, targetPiece, targetChannel)) {
                        const int keyIndex = nearestKeyIndex(*track, currentTime, kKeyTimeTolerance);
                        if (keyIndex >= 0) {
                            value = track->keyframes[static_cast<size_t>(keyIndex)].value;
                            visible = value.x > 0.5f;
                            haveKey = true;
                        }
                    }
                    if (!haveKey) {
                        const AnimationPose pose = evaluateAnimation(*animation, currentTime);
                        const auto it = pose.pieces.find(targetPiece);
                        if (it != pose.pieces.end()) {
                            const PiecePose& piecePose = it->second;
                            switch (targetChannel) {
                                case AnimationChannel::Position:
                                    if (piecePose.hasPosition) value = piecePose.positionDelta;
                                    break;
                                case AnimationChannel::Rotation:
                                    if (piecePose.hasRotation) value = piecePose.rotationDeltaDegrees;
                                    break;
                                case AnimationChannel::Scale:
                                    if (piecePose.hasScale) value = piecePose.scaleMultiplier;
                                    break;
                                case AnimationChannel::Visibility:
                                    if (piecePose.hasVisibility) visible = piecePose.visible;
                                    break;
                            }
                        }
                    }
                }
                if (visibility) {
                    if (visibleCheck->isChecked() != visible) visibleCheck->setChecked(visible);
                } else {
                    valueSpin[0]->setValue(static_cast<double>(value.x));
                    valueSpin[1]->setValue(static_cast<double>(value.y));
                    valueSpin[2]->setValue(static_cast<double>(value.z));
                }
            }
        }

        bool keyAtTime = false;
        bool trackExists = false;
        if (animation && hasPiece) {
            if (const AnimationTrack* track = findTrack(*animation, targetPiece, targetChannel)) {
                trackExists = true;
                keyAtTime = nearestKeyIndex(*track, currentTime, kKeyTimeTolerance) >= 0;
            }
        }
        setKeyBtn->setEnabled(hasAnim && hasPiece);
        deleteKeyBtn->setEnabled(hasAnim && hasPiece && keyAtTime);
        clearTrackBtn->setEnabled(hasAnim && hasPiece && trackExists);
    }

    // --- Context / selection handlers --------------------------------------

    void onContextSelectionChanged() {
        if (!ctx || !q || updatingUi) return;
        if (!targetFollowsActive) return;
        const Model& model = ctx->document().model();
        const PieceId active = ctx->activePiece();
        if (!model.findPiece(active)) return;
        if (active == targetPiece) return;
        targetPiece = active;
        hasSelectedKey = false;
        refreshKeyControls(true);
        pushTimelineState();
    }

    void onContextDestroyed() {
        ctx = nullptr;
        timer.stop();
        playing = false;
        previewActive = false;
        hasSelectedKey = false;
    }

    void onAnimComboChanged(int index) {
        if (updatingUi || !ctx) return;
        const auto& animations = ctx->document().model().animations;
        if (index < 0 || index >= static_cast<int>(animations.size())) return;
        if (index == currentAnimIndex) return;
        const Animation& animation = animations[static_cast<size_t>(index)];
        pausePlaybackForEdit();
        currentAnimIndex = index;
        currentAnimName = animation.name;
        hasSelectedKey = false;
        currentTime = std::clamp(currentTime, 0.0, std::max(0.0, animation.duration));
        previewActive = true;
        refreshAll();
    }

    // --- Animation management ----------------------------------------------

    void onNewAnimation() {
        if (!ctx || !q) return;
        const Model& model = ctx->document().model();
        const std::string unique = uniqueAnimationName(model, "animation");
        const StateSnapshot snapshot = captureState();
        pausePlaybackForEdit();
        currentTime = 0.0;
        hasSelectedKey = false;
        previewActive = false;
        currentAnimIndex = static_cast<int>(model.animations.size());
        currentAnimName = unique;
        const bool ok = ctx->commit(QStringLiteral("Новая анимация"), [&](Model& m) -> bool {
            Animation animation;
            animation.name = unique;
            animation.duration = 2.0;
            animation.loop = true;
            m.animations.push_back(std::move(animation));
            return true;
        });
        if (!ok) {
            restoreState(snapshot);
            refreshAll();
            return;
        }
        currentTime = 0.0;
        beginPreview();
    }

    void onAddTemplate() {
        if (!ctx || !q || templates.empty()) return;
        const int templateIndex = templateCombo->currentIndex();
        if (templateIndex < 0 || templateIndex >= static_cast<int>(templates.size())) return;
        const AnimationTemplate tmpl = templates[static_cast<size_t>(templateIndex)];
        const PieceId target = ctx->activePiece();
        const Model& model = ctx->document().model();
        const char* rawBase = animationTemplateName(tmpl);
        const std::string base = (rawBase && *rawBase) ? std::string(rawBase) : std::string("animation");
        const std::string unique = uniqueAnimationName(model, base);
        const StateSnapshot snapshot = captureState();
        pausePlaybackForEdit();
        currentTime = 0.0;
        hasSelectedKey = false;
        previewActive = false;
        currentAnimIndex = static_cast<int>(model.animations.size());
        currentAnimName = unique;
        const bool ok = ctx->commit(QStringLiteral("Добавить шаблон анимации"), [&](Model& m) -> bool {
            Animation animation = makeAnimationTemplate(tmpl, m, target, 2.0);
            animation.name = unique;
            if (!(animation.duration > 0.0)) animation.duration = 2.0;
            sanitizeAnimation(animation, m);
            m.animations.push_back(std::move(animation));
            return true;
        });
        if (!ok) {
            restoreState(snapshot);
            refreshAll();
            return;
        }
        currentTime = 0.0;
        beginPreview();
    }

    void onDeleteAnimation() {
        if (!ctx || !q) return;
        const Model& model = ctx->document().model();
        const int count = static_cast<int>(model.animations.size());
        if (currentAnimIndex < 0 || currentAnimIndex >= count || !currentAnimation()) {
            refreshAll();
            return;
        }
        const StateSnapshot snapshot = captureState();
        const int deleteIndex = currentAnimIndex;
        const std::string deleteName = currentAnimName;
        pausePlaybackForEdit();
        int nextIndex = -1;
        std::string nextName;
        if (count > 1) {
            nextIndex = std::min(deleteIndex, count - 2);
            const int sourceIndex = nextIndex >= deleteIndex ? nextIndex + 1 : nextIndex;
            nextName = model.animations[static_cast<size_t>(sourceIndex)].name;
        }
        forceSelectIndex = nextIndex;
        currentAnimIndex = nextIndex;
        currentAnimName = nextName;
        currentTime = 0.0;
        previewActive = false;
        hasSelectedKey = false;
        const bool ok = ctx->commit(QStringLiteral("Удалить анимацию"), [&](Model& m) -> bool {
            if (deleteIndex < 0 || deleteIndex >= static_cast<int>(m.animations.size())) return false;
            if (m.animations[static_cast<size_t>(deleteIndex)].name != deleteName) return false;
            m.animations.erase(m.animations.begin() + deleteIndex);
            return true;
        });
        if (!ok) {
            restoreState(snapshot);
            refreshAll();
            return;
        }
        if (currentAnimation()) {
            currentTime = 0.0;
            beginPreview();
        } else {
            previewActive = false;
            playing = false;
            currentTime = 0.0;
            hasSelectedKey = false;
            ctx->clearAnimationPose();
            refreshKeyControls(true);
            syncTimeWidgets();
        }
    }

    void onRenameAnimation() {
        if (!ctx || !q) return;
        const Animation* before = currentAnimation();
        if (!before) {
            refreshAll();
            return;
        }
        bool accepted = false;
        const QString text = QInputDialog::getText(q, QStringLiteral("Переименовать анимацию"),
                                                   QStringLiteral("Новое имя:"), QLineEdit::Normal,
                                                   QString::fromStdString(before->name), &accepted);
        if (!accepted || !ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation) {
            refreshAll();
            return;
        }
        const QString trimmed = text.trimmed();
        if (trimmed.isEmpty()) {
            ctx->setStatusMessage(QStringLiteral("Имя анимации не может быть пустым"), 3000);
            return;
        }
        const Model& model = ctx->document().model();
        const std::string base = trimmed.toStdString();
        if (base == animation->name) return;
        const int animIndex = currentAnimIndex;
        const std::string oldName = currentAnimName;
        const std::string unique = uniqueAnimationName(model, base, animIndex);
        if (unique == oldName) return;
        const StateSnapshot snapshot = captureState();
        currentAnimName = unique;
        const bool ok = ctx->commit(QStringLiteral("Переименовать анимацию"), [&](Model& m) -> bool {
            if (animIndex < 0 || animIndex >= static_cast<int>(m.animations.size())) return false;
            Animation& target = m.animations[static_cast<size_t>(animIndex)];
            if (target.name != oldName || target.name == unique) return false;
            target.name = unique;
            return true;
        });
        if (!ok) {
            restoreState(snapshot);
            refreshAll();
        }
    }

    void onDurationChanged(double value) {
        if (updatingUi || !ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation) {
            refreshAll();
            return;
        }
        const double duration = std::clamp(value, kMinAnimationDuration, kMaxAnimationDuration);
        if (std::fabs(animation->duration - duration) < 1e-9) return;
        const StateSnapshot snapshot = captureState();
        const std::string animName = currentAnimName;
        const int animIndex = currentAnimIndex;
        currentTime = std::clamp(currentTime, 0.0, duration);
        const bool ok = ctx->commit(QStringLiteral("Изменить длительность анимации"), [&](Model& m) -> bool {
            Animation* target = findAnimationMutable(m, animIndex, animName);
            if (!target) return false;
            target->duration = duration;
            clampKeyframesToDuration(*target, duration);
            sanitizeAnimation(*target, m);
            return true;
        });
        if (!ok) {
            restoreState(snapshot);
            refreshAll();
        }
    }

    void onLoopToggled(bool checked) {
        if (updatingUi || !ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation) {
            refreshAll();
            return;
        }
        if (animation->loop == checked) return;
        const StateSnapshot snapshot = captureState();
        const std::string animName = currentAnimName;
        const int animIndex = currentAnimIndex;
        const bool ok = ctx->commit(QStringLiteral("Изменить цикличность анимации"), [&](Model& m) -> bool {
            Animation* target = findAnimationMutable(m, animIndex, animName);
            if (!target) return false;
            target->loop = checked;
            return true;
        });
        if (!ok) {
            restoreState(snapshot);
            refreshAll();
        }
    }

    void onSpeedChanged(double value) {
        if (updatingUi || !q) return;
        speed = std::clamp(value, 0.1, 4.0);
        if (playing) clock.restart();
    }

    // --- Playback ----------------------------------------------------------

    void onPlayPause() {
        if (!ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation) return;
        if (playing) {
            timer.stop();
            playing = false;
            previewActive = true;
            updateTransportUi();
            return;
        }
        const double duration = std::max(0.0, animation->duration);
        if (currentTime >= duration - 1e-9) currentTime = 0.0;
        if (currentTime < 0.0) currentTime = 0.0;
        previewActive = true;
        playing = true;
        updateTransportUi();
        ctx->setAnimationPose(evaluateAnimation(*animation, currentTime));
        refreshKeyControls(true);
        updateTimeText();
        pushTimelineState();
        clock.restart();
        timer.start();
    }

    void onStop() {
        timer.stop();
        playing = false;
        previewActive = false;
        currentTime = 0.0;
        hasSelectedKey = false;
        if (ctx) ctx->clearAnimationPose();
        refreshKeyControls(true);
        syncTimeWidgets();
    }

    void onTick() {
        if (!ctx || !playing) return;
        const Animation* animation = currentAnimation();
        if (!animation) {
            timer.stop();
            playing = false;
            previewActive = false;
            hasSelectedKey = false;
            currentTime = 0.0;
            ctx->clearAnimationPose();
            refreshAll();
            return;
        }
        const double dt = static_cast<double>(clock.nsecsElapsed()) * 1e-9;
        clock.restart();
        const double duration = std::max(0.0, animation->duration);
        currentTime += dt * speed;
        if (currentTime > duration) {
            if (animation->loop && duration > 1e-9) {
                currentTime = std::fmod(currentTime, duration);
                if (currentTime < 0.0) currentTime += duration;
            } else {
                currentTime = duration;
                playing = false;
                timer.stop();
                updateTransportUi();
            }
        }
        previewActive = true;
        ctx->setAnimationPose(evaluateAnimation(*animation, currentTime));
        refreshKeyControls(true);
        updateTimeText();
        pushTimelineState();
    }

    void onStepFrame(int direction) {
        if (!ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation) return;
        pausePlaybackForEdit();
        const double duration = std::max(0.0, animation->duration);
        double time = currentTime + (direction >= 0 ? kFrameStep : -kFrameStep);
        time = std::round(time * 10000.0) / 10000.0;
        currentTime = std::clamp(time, 0.0, duration);
        hasSelectedKey = false;
        previewActive = true;
        applyPreviewAtCurrentTime();
        refreshKeyControls(true);
        syncTimeWidgets();
    }

    // --- Timeline interactions ---------------------------------------------

    void scrubToTime(double time, bool clearKeySelection) {
        if (!ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation) return;
        pausePlaybackForEdit();
        currentTime = std::clamp(time, 0.0, std::max(0.0, animation->duration));
        if (clearKeySelection) hasSelectedKey = false;
        previewActive = true;
        applyPreviewAtCurrentTime();
        refreshKeyControls(true);
        syncTimeWidgets();
    }

    void onRulerScrub(double time) {
        scrubToTime(time, true);
    }

    void onRowScrub(PieceId piece, AnimationChannel channel, double time) {
        if (!ctx) return;
        if (!currentAnimation()) return;
        targetPiece = piece;
        targetChannel = channel;
        targetFollowsActive = false;
        hasSelectedKey = false;
        scrubToTime(time, true);
    }

    void onTrackSelected(PieceId piece, AnimationChannel channel) {
        if (!ctx || !currentAnimation()) return;
        targetPiece = piece;
        targetChannel = channel;
        targetFollowsActive = false;
        hasSelectedKey = false;
        refreshKeyControls(true);
        pushTimelineState();
    }

    void onKeySelected(PieceId piece, AnimationChannel channel, int keyIndex) {
        if (!ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation) return;
        const AnimationTrack* track = findTrack(*animation, piece, channel);
        if (!track || keyIndex < 0 || keyIndex >= static_cast<int>(track->keyframes.size())) return;
        pausePlaybackForEdit();
        const Keyframe& key = track->keyframes[static_cast<size_t>(keyIndex)];
        targetPiece = piece;
        targetChannel = channel;
        targetFollowsActive = false;
        hasSelectedKey = true;
        selectedKeyPiece = piece;
        selectedKeyChannel = channel;
        selectedKeyIndex = keyIndex;
        selectedKeyTime = key.time;
        currentTime = std::clamp(key.time, 0.0, std::max(0.0, animation->duration));
        previewActive = true;
        applyPreviewAtCurrentTime();
        refreshKeyControls(true);
        syncTimeWidgets();
    }

    void onKeyMoved(PieceId piece, AnimationChannel channel, int keyIndex, double oldTime, double newTime) {
        (void)keyIndex;
        if (!ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation) {
            refreshAll();
            return;
        }
        const double clampedNew = std::clamp(newTime, 0.0, std::max(0.0, animation->duration));
        if (std::fabs(clampedNew - oldTime) < 1e-4) {
            refreshKeyControls(true);
            pushTimelineState();
            return;
        }
        const StateSnapshot snapshot = captureState();
        const std::string animName = currentAnimName;
        const int animIndex = currentAnimIndex;
        pausePlaybackForEdit();
        previewActive = true;
        hasSelectedKey = false;
        const bool ok = ctx->commit(QStringLiteral("Переместить ключевой кадр"), [&](Model& m) -> bool {
            Animation* target = findAnimationMutable(m, animIndex, animName);
            if (!target) return false;
            const AnimationTrack* track = findTrack(*target, piece, channel);
            if (!track) return false;
            int found = -1;
            double best = 5e-3;
            const int keyCount = static_cast<int>(track->keyframes.size());
            for (int i = 0; i < keyCount; ++i) {
                const double distance = std::fabs(track->keyframes[static_cast<size_t>(i)].time - oldTime);
                if (distance < best) {
                    best = distance;
                    found = i;
                }
            }
            if (found < 0) return false;
            const double keyTime = track->keyframes[static_cast<size_t>(found)].time;
            const Vec3 value = track->keyframes[static_cast<size_t>(found)].value;
            if (!removeKeyframe(*target, piece, channel, keyTime, 1e-4)) return false;
            setKeyframe(*target, piece, channel, clampedNew, value);
            sanitizeAnimation(*target, m);
            return true;
        });
        if (!ok) {
            restoreState(snapshot);
            refreshAll();
            return;
        }
        targetPiece = piece;
        targetChannel = channel;
        targetFollowsActive = false;
        currentTime = clampedNew;
        selectKeyNear(piece, channel, clampedNew, 5e-3);
        previewActive = true;
        applyPreviewAtCurrentTime();
        refreshKeyControls(true);
        syncTimeWidgets();
    }

    // --- Keyframe controls -------------------------------------------------

    void onTargetValueEdited() {
        if (updatingUi || !q) return;
        pausePlaybackForEdit();
    }

    void onPieceComboChanged() {
        if (updatingUi || !ctx) return;
        const QVariant data = pieceCombo->currentData();
        if (!data.isValid()) return;
        const PieceId id = static_cast<PieceId>(data.toUInt());
        if (id == targetPiece) return;
        if (!ctx->document().model().findPiece(id)) return;
        targetPiece = id;
        targetFollowsActive = false;
        hasSelectedKey = false;
        refreshKeyControls(true);
        pushTimelineState();
    }

    void onChannelComboChanged() {
        if (updatingUi || !ctx) return;
        const int index = channelCombo->currentIndex();
        if (index < 0) return;
        const AnimationChannel channel = comboIndexToChannel(channelCombo->itemData(index).toInt());
        if (channel == targetChannel) return;
        targetChannel = channel;
        hasSelectedKey = false;
        refreshKeyControls(true);
        pushTimelineState();
    }

    void onSetKey() {
        if (!ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation || !ctx->document().model().findPiece(targetPiece)) {
            refreshAll();
            return;
        }
        const PieceId piece = targetPiece;
        const AnimationChannel channel = targetChannel;
        const Vec3 value =
            channel == AnimationChannel::Visibility
                ? Vec3(visibleCheck->isChecked() ? 1.0f : 0.0f, 0.0f, 0.0f)
                : Vec3(static_cast<float>(valueSpin[0]->value()), static_cast<float>(valueSpin[1]->value()),
                       static_cast<float>(valueSpin[2]->value()));
        const double time = std::clamp(currentTime, 0.0, std::max(0.0, animation->duration));
        const std::string animName = currentAnimName;
        const int animIndex = currentAnimIndex;
        const StateSnapshot snapshot = captureState();
        previewActive = true;
        hasSelectedKey = false;
        const bool ok = ctx->commit(QStringLiteral("Поставить ключевой кадр"), [&](Model& m) -> bool {
            if (!m.findPiece(piece)) return false;
            Animation* target = findAnimationMutable(m, animIndex, animName);
            if (!target) return false;
            setKeyframe(*target, piece, channel, time, value);
            sanitizeAnimation(*target, m);
            return true;
        });
        if (!ok) {
            restoreState(snapshot);
            refreshAll();
            return;
        }
        currentTime = time;
        targetPiece = piece;
        targetChannel = channel;
        selectKeyNear(piece, channel, time, 5e-3);
        previewActive = true;
        applyPreviewAtCurrentTime();
        refreshKeyControls(true);
        syncTimeWidgets();
    }

    void onDeleteKey() {
        if (!ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation) {
            refreshAll();
            return;
        }
        const AnimationTrack* track = findTrack(*animation, targetPiece, targetChannel);
        if (!track) {
            refreshKeyControls(true);
            pushTimelineState();
            return;
        }
        const int keyIndex = nearestKeyIndex(*track, currentTime, kKeyTimeTolerance);
        if (keyIndex < 0) {
            refreshKeyControls(true);
            return;
        }
        const double keyTime = track->keyframes[static_cast<size_t>(keyIndex)].time;
        const PieceId piece = targetPiece;
        const AnimationChannel channel = targetChannel;
        const std::string animName = currentAnimName;
        const int animIndex = currentAnimIndex;
        const StateSnapshot snapshot = captureState();
        previewActive = true;
        if (hasSelectedKey && selectedKeyPiece == piece && selectedKeyChannel == channel &&
            std::fabs(selectedKeyTime - keyTime) < 1e-3) {
            hasSelectedKey = false;
        }
        const bool ok = ctx->commit(QStringLiteral("Удалить ключевой кадр"), [&](Model& m) -> bool {
            Animation* target = findAnimationMutable(m, animIndex, animName);
            if (!target) return false;
            if (!findTrack(*target, piece, channel)) return false;
            if (!removeKeyframe(*target, piece, channel, keyTime, 1e-3)) return false;
            pruneEmptyTracks(*target);
            sanitizeAnimation(*target, m);
            return true;
        });
        if (!ok) {
            restoreState(snapshot);
            refreshAll();
            return;
        }
        refreshKeyControls(true);
        syncTimeWidgets();
    }

    void onClearTrack() {
        if (!ctx) return;
        const Animation* animation = currentAnimation();
        if (!animation) {
            refreshAll();
            return;
        }
        if (!findTrack(*animation, targetPiece, targetChannel)) {
            refreshKeyControls(true);
            return;
        }
        const PieceId piece = targetPiece;
        const AnimationChannel channel = targetChannel;
        const std::string animName = currentAnimName;
        const int animIndex = currentAnimIndex;
        const StateSnapshot snapshot = captureState();
        previewActive = true;
        if (hasSelectedKey && selectedKeyPiece == piece && selectedKeyChannel == channel) hasSelectedKey = false;
        const bool ok = ctx->commit(QStringLiteral("Очистить трек"), [&](Model& m) -> bool {
            Animation* target = findAnimationMutable(m, animIndex, animName);
            if (!target) return false;
            if (!findTrack(*target, piece, channel)) return false;
            removeTrack(*target, piece, channel);
            sanitizeAnimation(*target, m);
            return true;
        });
        if (!ok) {
            restoreState(snapshot);
            refreshAll();
            return;
        }
        refreshKeyControls(true);
        syncTimeWidgets();
    }
};

AnimationPanel::AnimationPanel(EditorContext* context, QWidget* parent)
    : QWidget(parent), impl_(std::make_unique<Impl>()) {
    impl_->q = this;
    impl_->ctx = context;
    impl_->buildUi();
    impl_->wireSignals();
    refresh();
}

AnimationPanel::~AnimationPanel() {
    if (impl_) impl_->shutdown();
}

void AnimationPanel::refresh() {
    if (impl_) impl_->refreshAll();
}

QWidget* AnimationPanel::takeTimelineWidget() {
    if (!impl_ || !impl_->timelineScroll) return nullptr;
    QWidget* widget = impl_->timelineScroll;
    impl_->timelineScroll = nullptr;
    if (QWidget* parent = widget->parentWidget()) {
        if (QLayout* layout = parent->layout()) layout->removeWidget(widget);
    }
    widget->setParent(nullptr);
    connect(widget, &QObject::destroyed, this, [this]() {
        if (!impl_) return;
        impl_->timelineScroll = nullptr;
        impl_->timeline = nullptr;
    });
    return widget;
}

} // namespace rme::ui
