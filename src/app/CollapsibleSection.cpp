#include "app/CollapsibleSection.h"

#include <QFont>
#include <QSettings>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QToolButton>
#include <QVBoxLayout>

namespace rme::ui {

namespace {

/// QToolButton always centers its label, so paint the section title ourselves:
/// the style still draws the themed panel/border, the text is left aligned.
class SectionHeaderButton : public QToolButton {
public:
    using QToolButton::QToolButton;

protected:
    void paintEvent(QPaintEvent*) override {
        QStylePainter painter(this);
        QStyleOptionToolButton option;
        initStyleOption(&option);
        painter.drawPrimitive(QStyle::PE_PanelButtonTool, option);

        const QPalette::ColorGroup group =
            (option.state & QStyle::State_Enabled) ? QPalette::Active : QPalette::Disabled;
        painter.setPen(option.palette.color(group, QPalette::ButtonText));
        const QString label = option.fontMetrics.elidedText(option.text, Qt::ElideRight, width() - 12);
        painter.drawText(rect().adjusted(6, 0, -6, 0), Qt::AlignLeft | Qt::AlignVCenter, label);
    }
};

} // namespace

CollapsibleSection::CollapsibleSection(const QString& title, QWidget* parent, bool expanded)
    : QWidget(parent), title_(title), expanded_(expanded) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);

    header_ = new SectionHeaderButton(this);
    header_->setObjectName(QStringLiteral("rmeCollapsibleSectionHeader"));
    header_->setCheckable(true);
    header_->setChecked(expanded_);
    header_->setAutoRaise(true);
    header_->setToolButtonStyle(Qt::ToolButtonTextOnly);
    header_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    header_->setCursor(Qt::PointingHandCursor);
    QFont headerFont = header_->font();
    headerFont.setWeight(QFont::DemiBold);
    header_->setFont(headerFont);
    root->addWidget(header_);

    content_ = new QWidget(this);
    content_->setObjectName(QStringLiteral("rmeCollapsibleSectionContent"));
    contentLayout_ = new QVBoxLayout(content_);
    contentLayout_->setContentsMargins(8, 4, 4, 6);
    contentLayout_->setSpacing(4);
    root->addWidget(content_, 1);

    updateHeader();
    content_->setVisible(expanded_);
    setSizePolicy(QSizePolicy::Preferred, expanded_ ? QSizePolicy::Preferred : QSizePolicy::Fixed);

    connect(header_, &QToolButton::toggled, this, [this](bool checked) { setExpanded(checked); });
}

QString CollapsibleSection::title() const {
    return title_;
}

bool CollapsibleSection::isExpanded() const {
    return expanded_;
}

void CollapsibleSection::setExpanded(bool expanded) {
    if (expanded_ == expanded) return;
    applyExpanded(expanded);
    if (!settingsKey_.isEmpty()) {
        QSettings settings;
        settings.setValue(settingsKey_, expanded_);
    }
}

void CollapsibleSection::setSettingsKey(const QString& key) {
    settingsKey_ = key;
    if (settingsKey_.isEmpty()) return;
    QSettings settings;
    applyExpanded(settings.value(settingsKey_, expanded_).toBool());
}

void CollapsibleSection::setHeaderEnabled(bool enabled) {
    header_->setEnabled(enabled);
}

void CollapsibleSection::applyExpanded(bool expanded) {
    if (expanded_ == expanded) return;
    expanded_ = expanded;
    {
        const QSignalBlocker blocker(header_);
        header_->setChecked(expanded_);
    }
    content_->setVisible(expanded_);
    setSizePolicy(QSizePolicy::Preferred, expanded_ ? QSizePolicy::Preferred : QSizePolicy::Fixed);
    updateHeader();
    updateGeometry();
    emit expandedChanged(expanded_);
}

void CollapsibleSection::updateHeader() {
    header_->setText((expanded_ ? QStringLiteral("▾ ") : QStringLiteral("▸ ")) + title_);
}

} // namespace rme::ui
