#pragma once

#include <QPalette>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>

namespace rme::ui {

/// Static Lua syntax highlighter. Handles short/long strings, line and long
/// comments with block states, numbers, Lua keywords, engine/standard
/// functions, Spring.* APIs and UnitDef field names. Colors are derived from
/// the current palette lightness so they stay readable in dark and light
/// themes.
class LuaHighlighter : public QSyntaxHighlighter {
public:
    explicit LuaHighlighter(QTextDocument* document);

    /// Recomputes formats for the palette and re-highlights the document.
    void applyPalette(const QPalette& palette);

protected:
    void highlightBlock(const QString& text) override;

private:
    enum class Continuation {
        None,
        LongComment,
        LongString,
    };

    void applyPaletteColors(bool dark);
    void highlightNormalText(const QString& text, int start, int end);

    QTextCharFormat keywordFormat_;
    QTextCharFormat builtinFormat_;
    QTextCharFormat stringFormat_;
    QTextCharFormat numberFormat_;
    QTextCharFormat commentFormat_;
    QTextCharFormat fieldFormat_;
};

} // namespace rme::ui
