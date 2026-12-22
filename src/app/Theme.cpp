#include "app/Theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyle>
#include <QStyleFactory>

namespace rme::ui {

namespace {

struct StyleTokens {
    const char* window;
    const char* base;
    const char* altBase;
    const char* toolbar;
    const char* titleBg;
    const char* menuBg;
    const char* tabBg;
    const char* tabActiveBg;
    const char* button;
    const char* buttonHover;
    const char* pressed;
    const char* hover;
    const char* border;
    const char* borderStrong;
    const char* inputBg;
    const char* inputBorder;
    const char* text;
    const char* muted;
    const char* disabled;
    const char* disabledBg;
    const char* accent;
    const char* accentHover;
    const char* accentPressed;
    const char* accentText;
    const char* scrollHandle;
    const char* scrollHandleHover;
    const char* warning;
    const char* error;
    const char* success;
    const char* info;
    const char* link;
    const char* sectionHeader;
    const char* sectionHeaderHover;
    const char* sectionHeaderBorder;
    const char* sectionText;
    const char* chevronUp;
    const char* chevronDown;
};

const StyleTokens kDarkTokens{
    "#1e1f22", "#2b2d30", "#26282b", "#26282b", "#26282b", "#26282b", "#26282b", "#2b2d30",
    "#35373b", "#3e4147", "#474b52", "#393c41", "#383b40", "#4a4e55", "#2b2d30", "#44484e",
    "#e1e4e8", "#9aa1ab", "#6c717a", "#292b2e", "#3574f0", "#4682f6", "#2a62d4", "#ffffff",
    "#4a4e55", "#646a75", "#e0a04a", "#f06a63", "#63b77f", "#5aa2f7", "#589df6",
    "#2b2d31", "#34363b", "#3b3d42", "#d4d4d4",
    ":/icons/chevron_up_light.png", ":/icons/chevron_down_light.png",
};

const StyleTokens kLightTokens{
    "#f2f3f5", "#ffffff", "#f6f7f9", "#e9ebee", "#e4e7eb", "#ffffff", "#e9ebee", "#ffffff",
    "#e6e8ec", "#dde0e5", "#cfd3da", "#e4e8ee", "#d7dbe0", "#c2c7cf", "#ffffff", "#c9ced6",
    "#1f2328", "#616a76", "#9aa1ac", "#eef0f2", "#2f6fdd", "#3f7ee8", "#255cc0", "#ffffff",
    "#c3c9d1", "#9aa3ad", "#b26a0c", "#c93a33", "#2f8a4c", "#2a6fd6", "#2563eb",
    "#e9ebee", "#dde0e5", "#d7dbe0", "#1f2328",
    ":/icons/chevron_up_dark.png", ":/icons/chevron_down_dark.png",
};

const char* const kStyleSheet = R"QSS(
* { outline: 0; }

QMainWindow { background: %window%; }
QMainWindow::separator { background: %border%; width: 4px; height: 4px; }
QDialog, QMessageBox { background: %window%; }

QMenuBar {
    background: %menuBg%;
    color: %text%;
    border-bottom: 1px solid %border%;
    padding: 2px 4px;
    spacing: 2px;
}
QMenuBar::item { background: transparent; padding: 5px 10px; border-radius: 4px; }
QMenuBar::item:selected { background: %hover%; }
QMenuBar::item:pressed { background: %accent%; color: %accentText%; }

QMenu {
    background: %menuBg%;
    color: %text%;
    border: 1px solid %borderStrong%;
    border-radius: 4px;
    padding: 4px;
}
QMenu::item { padding: 5px 28px 5px 24px; border-radius: 3px; background: transparent; }
QMenu::item:selected { background: %accent%; color: %accentText%; }
QMenu::item:disabled { color: %disabled%; }
QMenu::separator { height: 1px; background: %border%; margin: 4px 8px; }

QToolBar {
    background: %toolbar%;
    border: none;
    border-bottom: 1px solid %border%;
    spacing: 3px;
    padding: 4px 6px;
}
QToolBar::separator { width: 1px; background: %borderStrong%; margin: 5px 5px; }
QToolBar QLabel { color: %muted%; padding: 0 2px 0 4px; background: transparent; }
QToolButton {
    background: transparent;
    color: %text%;
    border: 1px solid transparent;
    border-radius: 5px;
    padding: 4px 8px;
}
QToolButton:hover { background: %hover%; border-color: %border%; }
QToolButton:pressed { background: %pressed%; }
QToolButton:checked { background: %accent%; color: %accentText%; border-color: %accent%; }
QToolButton:checked:hover { background: %accentHover%; border-color: %accentHover%; }
QToolButton:disabled { color: %disabled%; }

/* Collapsible section headers: flat neutral bar, never the accent fill used by
   generic checked tool buttons. */
QToolButton#rmeCollapsibleSectionHeader {
    background: %sectionHeader%;
    color: %sectionText%;
    border: 1px solid %sectionHeaderBorder%;
    border-radius: 3px;
    padding: 2px 6px;
    min-height: 16px;
}
QToolButton#rmeCollapsibleSectionHeader:hover {
    background: %sectionHeaderHover%;
    border-color: %sectionHeaderBorder%;
}
QToolButton#rmeCollapsibleSectionHeader:pressed {
    background: %pressed%;
    border-color: %sectionHeaderBorder%;
}
QToolButton#rmeCollapsibleSectionHeader:checked {
    background: %sectionHeader%;
    color: %sectionText%;
    border-color: %sectionHeaderBorder%;
}
QToolButton#rmeCollapsibleSectionHeader:checked:hover {
    background: %sectionHeaderHover%;
    border-color: %sectionHeaderBorder%;
}
QToolButton#rmeCollapsibleSectionHeader:checked:pressed {
    background: %pressed%;
    border-color: %sectionHeaderBorder%;
}
QToolButton#rmeCollapsibleSectionHeader:focus {
    border-color: %accent%;
}
QToolButton#rmeCollapsibleSectionHeader:disabled {
    background: %disabledBg%;
    color: %disabled%;
    border-color: %border%;
}

QDockWidget { color: %text%; }
QDockWidget::title {
    text-align: left;
    background: %titleBg%;
    color: %text%;
    padding: 6px 10px;
    border: none;
    border-bottom: 1px solid %border%;
}
QDockWidget::close-button, QDockWidget::float-button {
    background: transparent;
    border: none;
    padding: 0;
    width: 16px;
    height: 16px;
}
QDockWidget::close-button:hover, QDockWidget::float-button:hover { background: %hover%; border-radius: 3px; }

QPushButton {
    background: %button%;
    color: %text%;
    border: 1px solid %borderStrong%;
    border-radius: 5px;
    padding: 5px 14px;
}
QPushButton:hover { background: %buttonHover%; border-color: %accent%; }
QPushButton:pressed { background: %pressed%; }
QPushButton:checked { background: %accent%; color: %accentText%; border-color: %accent%; }
QPushButton:focus { border-color: %accent%; }
QPushButton:default { border: 1px solid %accent%; }
QPushButton:disabled { color: %disabled%; background: %disabledBg%; border-color: %border%; }

QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QTextEdit, QPlainTextEdit {
    background: %inputBg%;
    color: %text%;
    border: 1px solid %inputBorder%;
    border-radius: 5px;
    padding: 4px 6px;
    selection-background-color: %accent%;
    selection-color: %accentText%;
}
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus, QTextEdit:focus, QPlainTextEdit:focus {
    border: 1px solid %accent%;
}
QLineEdit:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled, QComboBox:disabled, QTextEdit:disabled, QPlainTextEdit:disabled {
    color: %disabled%;
    background: %disabledBg%;
}
QLineEdit[readOnly="true"] { color: %muted%; }

QComboBox { padding: 4px 8px; min-height: 18px; }
QComboBox::drop-down {
    subcontrol-origin: padding;
    subcontrol-position: top right;
    width: 22px;
    border: none;
    background: transparent;
}
QComboBox::down-arrow { image: url(%chevronDown%); width: 10px; height: 10px; }
QComboBox QAbstractItemView {
    background: %base%;
    color: %text%;
    border: 1px solid %borderStrong%;
    selection-background-color: %accent%;
    selection-color: %accentText%;
    outline: 0;
}

QSpinBox, QDoubleSpinBox { padding-right: 20px; }
QSpinBox::up-button, QDoubleSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::down-button {
    width: 16px;
    background: transparent;
    border: none;
    subcontrol-origin: border;
}
QSpinBox::up-button, QDoubleSpinBox::up-button { subcontrol-position: top right; margin: 2px 2px 0 0; }
QSpinBox::down-button, QDoubleSpinBox::down-button { subcontrol-position: bottom right; margin: 0 2px 2px 0; }
QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover, QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover {
    background: %hover%;
    border-radius: 3px;
}
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: url(%chevronUp%); width: 8px; height: 8px; }
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: url(%chevronDown%); width: 8px; height: 8px; }

QTreeWidget, QTreeView, QListWidget, QListView, QTableWidget, QTableView {
    background: %base%;
    alternate-background-color: %altBase%;
    color: %text%;
    border: 1px solid %border%;
    border-radius: 4px;
    outline: 0;
    selection-background-color: %accent%;
    selection-color: %accentText%;
}
QTreeWidget::item, QTreeView::item, QListWidget::item, QListView::item, QTableWidget::item, QTableView::item {
    padding: 3px 2px;
    border: none;
}
QTreeWidget::item:hover, QTreeView::item:hover, QListWidget::item:hover, QListView::item:hover,
QTableWidget::item:hover, QTableView::item:hover {
    background: %hover%;
}
QTreeWidget::item:selected, QTreeView::item:selected, QListWidget::item:selected, QListView::item:selected,
QTableWidget::item:selected, QTableView::item:selected {
    background: %accent%;
    color: %accentText%;
}

QHeaderView { background: %titleBg%; border: none; }
QHeaderView::section {
    background: %titleBg%;
    color: %muted%;
    padding: 5px 8px;
    border: none;
    border-right: 1px solid %border%;
    border-bottom: 1px solid %border%;
    font-weight: 600;
}
QTableCornerButton::section {
    background: %titleBg%;
    border: none;
    border-right: 1px solid %border%;
    border-bottom: 1px solid %border%;
}

QGroupBox {
    background: transparent;
    border: 1px solid %border%;
    border-radius: 6px;
    margin-top: 12px;
    padding: 10px 10px 8px 10px;
    font-weight: 600;
    color: %text%;
}
QGroupBox::title {
    subcontrol-origin: margin;
    subcontrol-position: top left;
    left: 10px;
    padding: 0 5px;
    color: %muted%;
    background: %window%;
    border-radius: 3px;
}

QTabWidget::pane { border: 1px solid %border%; border-radius: 4px; top: -1px; background: %base%; }
QTabWidget::tab-bar { left: 4px; }
QTabBar { background: transparent; }
QTabBar::tab {
    background: %tabBg%;
    color: %muted%;
    border: 1px solid %border%;
    border-bottom: none;
    border-top-left-radius: 5px;
    border-top-right-radius: 5px;
    padding: 6px 12px;
    margin-right: 2px;
    min-width: 64px;
}
QTabBar::tab:selected { background: %tabActiveBg%; color: %text%; border-bottom: 2px solid %accent%; }
QTabBar::tab:hover:!selected { background: %hover%; color: %text%; }
QTabBar::tab:disabled { color: %disabled%; }

/* Compact tabs for the narrow texture preview: all three tabs must fit a
   ~250 px page without scroll buttons. Colours and borders come from the
   generic QTabBar::tab rule above; only the padding/minimum width change. */
QTabWidget#rmeTexturePreviewTabs::tab-bar { left: 0px; }
QTabWidget#rmeTexturePreviewTabs QTabBar::tab {
    padding: 5px 5px;
    min-width: 0px;
}

QSplitter::handle { background: %border%; }
QSplitter::handle:horizontal { width: 4px; }
QSplitter::handle:vertical { height: 4px; }
QSplitter::handle:hover { background: %accent%; }

QScrollBar:vertical { background: transparent; width: 12px; margin: 0; }
QScrollBar::handle:vertical { background: %scrollHandle%; min-height: 28px; border-radius: 4px; margin: 2px 3px; }
QScrollBar::handle:vertical:hover { background: %scrollHandleHover%; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; background: none; border: none; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 12px; margin: 0; }
QScrollBar::handle:horizontal { background: %scrollHandle%; min-width: 28px; border-radius: 4px; margin: 3px 2px; }
QScrollBar::handle:horizontal:hover { background: %scrollHandleHover%; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; background: none; border: none; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }
QAbstractScrollArea::corner { background: transparent; }

QStatusBar { background: %titleBg%; color: %muted%; border-top: 1px solid %border%; }
QStatusBar::item { border: none; }
QStatusBar QLabel { color: %muted%; padding: 0 8px; }

QSlider::groove:horizontal { height: 4px; background: %borderStrong%; border-radius: 2px; }
QSlider::sub-page:horizontal { background: %accent%; border-radius: 2px; }
QSlider::handle:horizontal {
    background: %text%;
    border: 2px solid %accent%;
    width: 12px;
    height: 12px;
    margin: -6px 0;
    border-radius: 8px;
}
QSlider::handle:horizontal:hover { background: %accent%; }
QSlider::groove:vertical { width: 4px; background: %borderStrong%; border-radius: 2px; }
QSlider::sub-page:vertical { background: %accent%; border-radius: 2px; }
QSlider::handle:vertical {
    background: %text%;
    border: 2px solid %accent%;
    width: 12px;
    height: 12px;
    margin: 0 -6px;
    border-radius: 8px;
}
QSlider::handle:vertical:hover { background: %accent%; }

QCheckBox, QRadioButton { color: %text%; spacing: 7px; background: transparent; }
QCheckBox:disabled, QRadioButton:disabled { color: %disabled%; }
QCheckBox[rmeRole="warning"] { color: %warning%; font-weight: 600; }
QCheckBox[rmeRole="warning"]:disabled { color: %disabled%; }
QCheckBox::indicator, QGroupBox::indicator {
    width: 14px;
    height: 14px;
    border: 1px solid %inputBorder%;
    border-radius: 3px;
    background: %inputBg%;
}
QCheckBox::indicator:hover, QGroupBox::indicator:hover { border-color: %accent%; }
QCheckBox::indicator:checked, QGroupBox::indicator:checked {
    background: %accent%;
    border-color: %accent%;
    image: url(:/icons/check.png);
}
QCheckBox::indicator:checked:hover, QGroupBox::indicator:checked:hover {
    background: %accentHover%;
    border-color: %accentHover%;
}
QCheckBox::indicator:disabled, QGroupBox::indicator:disabled { background: %disabledBg%; border-color: %border%; }
QCheckBox::indicator:checked:disabled, QGroupBox::indicator:checked:disabled {
    background: %borderStrong%;
    border-color: %borderStrong%;
    image: url(:/icons/check.png);
}
QRadioButton::indicator {
    width: 14px;
    height: 14px;
    border: 1px solid %inputBorder%;
    border-radius: 8px;
    background: %inputBg%;
}
QRadioButton::indicator:hover { border-color: %accent%; }
QRadioButton::indicator:checked {
    background: %accent%;
    border-color: %accent%;
    image: url(:/icons/radio_dot.png);
}
QRadioButton::indicator:checked:hover { background: %accentHover%; border-color: %accentHover%; }
QRadioButton::indicator:disabled { background: %disabledBg%; border-color: %border%; }
QRadioButton::indicator:checked:disabled {
    background: %borderStrong%;
    border-color: %borderStrong%;
    image: url(:/icons/radio_dot.png);
}

QLabel { color: %text%; background: transparent; }
QLabel:disabled { color: %disabled%; }
QLabel[rmeRole="hint"] { color: %muted%; }
QLabel[rmeRole="warning"] { color: %warning%; }
QLabel[rmeRole="error"] { color: %error%; }
QLabel[rmeRole="success"] { color: %success%; }
QLabel[rmeRole="title"] { font-size: 16px; font-weight: 700; color: %text%; }
QLabel[rmeRole="subtitle"] { color: %muted%; }

QToolTip {
    background: %base%;
    color: %text%;
    border: 1px solid %borderStrong%;
    padding: 4px 6px;
}
)QSS";

QString buildStyleSheet(const StyleTokens& t) {
    struct Replacement {
        const char* token;
        const char* value;
    };
    const Replacement replacements[] = {
        {"%window%", t.window}, {"%base%", t.base}, {"%altBase%", t.altBase},
        {"%toolbar%", t.toolbar}, {"%titleBg%", t.titleBg}, {"%menuBg%", t.menuBg},
        {"%tabBg%", t.tabBg}, {"%tabActiveBg%", t.tabActiveBg}, {"%button%", t.button},
        {"%buttonHover%", t.buttonHover}, {"%pressed%", t.pressed}, {"%hover%", t.hover},
        {"%border%", t.border}, {"%borderStrong%", t.borderStrong}, {"%inputBg%", t.inputBg},
        {"%inputBorder%", t.inputBorder}, {"%text%", t.text}, {"%muted%", t.muted},
        {"%disabled%", t.disabled}, {"%disabledBg%", t.disabledBg}, {"%accent%", t.accent},
        {"%accentHover%", t.accentHover}, {"%accentPressed%", t.accentPressed},
        {"%accentText%", t.accentText}, {"%scrollHandle%", t.scrollHandle},
        {"%scrollHandleHover%", t.scrollHandleHover}, {"%warning%", t.warning},
        {"%error%", t.error}, {"%success%", t.success}, {"%info%", t.info}, {"%link%", t.link},
        {"%sectionHeader%", t.sectionHeader}, {"%sectionHeaderHover%", t.sectionHeaderHover},
        {"%sectionHeaderBorder%", t.sectionHeaderBorder}, {"%sectionText%", t.sectionText},
        {"%chevronUp%", t.chevronUp}, {"%chevronDown%", t.chevronDown},
    };
    QString sheet = QString::fromUtf8(kStyleSheet);
    for (const Replacement& r : replacements) {
        sheet.replace(QString::fromLatin1(r.token), QString::fromLatin1(r.value));
    }
    return sheet;
}

QPalette buildPalette(bool dark) {
    QPalette p;
    if (dark) {
        p.setColor(QPalette::Window, QColor("#1e1f22"));
        p.setColor(QPalette::WindowText, QColor("#e1e4e8"));
        p.setColor(QPalette::Base, QColor("#2b2d30"));
        p.setColor(QPalette::AlternateBase, QColor("#26282b"));
        p.setColor(QPalette::ToolTipBase, QColor("#2b2d30"));
        p.setColor(QPalette::ToolTipText, QColor("#e1e4e8"));
        p.setColor(QPalette::Text, QColor("#e1e4e8"));
        p.setColor(QPalette::Button, QColor("#35373b"));
        p.setColor(QPalette::ButtonText, QColor("#e1e4e8"));
        p.setColor(QPalette::BrightText, QColor("#ff6b6b"));
        p.setColor(QPalette::Link, QColor("#589df6"));
        p.setColor(QPalette::Highlight, QColor("#3574f0"));
        p.setColor(QPalette::HighlightedText, QColor("#ffffff"));
        p.setColor(QPalette::PlaceholderText, QColor("#7c828c"));
        p.setColor(QPalette::Light, QColor("#494d54"));
        p.setColor(QPalette::Midlight, QColor("#3e4147"));
        p.setColor(QPalette::Mid, QColor("#32353a"));
        p.setColor(QPalette::Dark, QColor("#17181a"));
        p.setColor(QPalette::Shadow, QColor("#0d0e0f"));

        p.setColor(QPalette::Disabled, QPalette::WindowText, QColor("#6c717a"));
        p.setColor(QPalette::Disabled, QPalette::Text, QColor("#6c717a"));
        p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#6c717a"));
        p.setColor(QPalette::Disabled, QPalette::Base, QColor("#292b2e"));
        p.setColor(QPalette::Disabled, QPalette::Button, QColor("#2c2e31"));
        p.setColor(QPalette::Disabled, QPalette::Highlight, QColor("#3b3f45"));
        p.setColor(QPalette::Disabled, QPalette::HighlightedText, QColor("#8b9199"));
    } else {
        p.setColor(QPalette::Window, QColor("#f2f3f5"));
        p.setColor(QPalette::WindowText, QColor("#1f2328"));
        p.setColor(QPalette::Base, QColor("#ffffff"));
        p.setColor(QPalette::AlternateBase, QColor("#f6f7f9"));
        p.setColor(QPalette::ToolTipBase, QColor("#ffffff"));
        p.setColor(QPalette::ToolTipText, QColor("#1f2328"));
        p.setColor(QPalette::Text, QColor("#1f2328"));
        p.setColor(QPalette::Button, QColor("#e6e8ec"));
        p.setColor(QPalette::ButtonText, QColor("#1f2328"));
        p.setColor(QPalette::BrightText, QColor("#c62828"));
        p.setColor(QPalette::Link, QColor("#2563eb"));
        p.setColor(QPalette::Highlight, QColor("#2f6fdd"));
        p.setColor(QPalette::HighlightedText, QColor("#ffffff"));
        p.setColor(QPalette::PlaceholderText, QColor("#8b929c"));
        p.setColor(QPalette::Light, QColor("#ffffff"));
        p.setColor(QPalette::Midlight, QColor("#eef0f2"));
        p.setColor(QPalette::Mid, QColor("#d5d8dd"));
        p.setColor(QPalette::Dark, QColor("#b9bec6"));
        p.setColor(QPalette::Shadow, QColor("#9ba1aa"));

        p.setColor(QPalette::Disabled, QPalette::WindowText, QColor("#9aa1ac"));
        p.setColor(QPalette::Disabled, QPalette::Text, QColor("#9aa1ac"));
        p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#9aa1ac"));
        p.setColor(QPalette::Disabled, QPalette::Base, QColor("#eef0f2"));
        p.setColor(QPalette::Disabled, QPalette::Button, QColor("#eef0f2"));
        p.setColor(QPalette::Disabled, QPalette::Highlight, QColor("#c7d4ea"));
        p.setColor(QPalette::Disabled, QPalette::HighlightedText, QColor("#ffffff"));
    }
    return p;
}

} // namespace

ThemeColors themeColors(bool dark) {
    ThemeColors c;
    c.dark = dark;
    c.window = QColor(dark ? "#1e1f22" : "#f2f3f5");
    c.base = QColor(dark ? "#2b2d30" : "#ffffff");
    c.text = QColor(dark ? "#e1e4e8" : "#1f2328");
    c.mutedText = QColor(dark ? "#9aa1ab" : "#616a76");
    c.border = QColor(dark ? "#383b40" : "#d7dbe0");
    c.accent = QColor(dark ? "#3574f0" : "#2f6fdd");
    c.accentText = QColor("#ffffff");
    c.info = QColor(dark ? "#5aa2f7" : "#2a6fd6");
    c.warning = QColor(dark ? "#e0a04a" : "#b26a0c");
    c.error = QColor(dark ? "#f06a63" : "#c93a33");
    c.success = QColor(dark ? "#63b77f" : "#2f8a4c");
    return c;
}

void applyTheme(QApplication& app, bool dark) {
    if (app.style() == nullptr || app.style()->objectName().compare(QStringLiteral("fusion"), Qt::CaseInsensitive) != 0) {
        if (QStyle* fusion = QStyleFactory::create(QStringLiteral("Fusion"))) {
            app.setStyle(fusion);
        }
    }
    app.setPalette(buildPalette(dark));
    app.setStyleSheet(buildStyleSheet(dark ? kDarkTokens : kLightTokens));
}

} // namespace rme::ui
