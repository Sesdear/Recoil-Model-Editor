#pragma once

#include <QColor>
#include <QString>

class QApplication;

namespace rme::ui {

/// Colors exposed to custom widgets (log panel, dialogs) so they stay in sync
/// with the active application theme.
struct ThemeColors {
    bool dark = true;
    QColor window;
    QColor base;
    QColor text;
    QColor mutedText;
    QColor border;
    QColor accent;
    QColor accentText;
    QColor info;
    QColor warning;
    QColor error;
    QColor success;
};

/// Returns the color set for the requested theme.
ThemeColors themeColors(bool dark);

/// Applies the Fusion style, palette and application stylesheet.
void applyTheme(QApplication& app, bool dark);

} // namespace rme::ui
