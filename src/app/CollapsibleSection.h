#pragma once

#include <QString>
#include <QWidget>

class QToolButton;
class QVBoxLayout;

namespace rme::ui {

/// Independently collapsible titled section used by panels with many groups.
/// Header is a flat toggle button; content keeps its own layout. When a
/// settings key is assigned, the expanded state is persisted via QSettings.
class CollapsibleSection : public QWidget {
    Q_OBJECT
public:
    explicit CollapsibleSection(const QString& title, QWidget* parent = nullptr, bool expanded = true);

    QWidget* contentWidget() const noexcept { return content_; }
    QVBoxLayout* contentLayout() const noexcept { return contentLayout_; }
    QString title() const;
    bool isExpanded() const;
    void setExpanded(bool expanded);
    void setHeaderEnabled(bool enabled);

    /// Enables persistence of the expanded state under the given QSettings key.
    /// A stored value, if present, is applied immediately without rewriting it.
    void setSettingsKey(const QString& key);
    QString settingsKey() const { return settingsKey_; }

signals:
    void expandedChanged(bool expanded);

private:
    void applyExpanded(bool expanded);
    void updateHeader();

    QToolButton* header_ = nullptr;
    QWidget* content_ = nullptr;
    QVBoxLayout* contentLayout_ = nullptr;
    QString title_;
    QString settingsKey_;
    bool expanded_ = true;
};

} // namespace rme::ui
