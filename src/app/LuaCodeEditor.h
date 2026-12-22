#pragma once

#include "core/Model.h"
#include "scripting/ScriptTypes.h"

#include <QPlainTextEdit>
#include <QString>

class QCompleter;
class QTimer;

namespace rme::ui {

/// Embedded Lua code editor: syntax highlighting, line numbers, folding,
/// auto-indent, auto-closing brackets, find/replace, undo/redo, syntax error
/// highlighting, autocompletion and Ctrl+wheel font zoom.
/// Editor-only shortcuts do not conflict with viewport shortcuts because the
/// MainWindow shortcut guard disables window actions while a text input has
/// focus, and the editor consumes its own key/wheel events.
class LuaCodeEditor : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit LuaCodeEditor(QWidget* parent = nullptr);
    ~LuaCodeEditor() override;

    /// Updates completion sources (engine API, UnitDef params, model pieces).
    void setCompletionContext(const rme::Model& model, const rme::ScriptingState& scripting);
    /// Replaces text and resets undo stack/modified flag.
    void setLuaText(const QString& text);
    QString luaText() const;

    /// Syntax status of the current text (first error line, 0 if none).
    int firstSyntaxErrorLine() const { return firstErrorLine_; }
    QString syntaxErrorText() const { return syntaxErrorText_; }

    void setFontPointSizeClamped(qreal points);
    qreal fontPointSize() const;

    /// Folding helpers (also accessible via gutter click).
    bool isLineFoldable(int line) const;
    bool isLineFolded(int line) const;
    void toggleFoldAtLine(int line);
    void unfoldAll();

    /// Opens the non-modal find/replace panel (Ctrl+F / Ctrl+H).
    void showFindPanel(bool withReplace);
    bool findNext(const QString& text, bool backward = false, bool caseSensitive = false,
                  bool wholeWords = false);
    int replaceAll(const QString& find, const QString& replacement, bool caseSensitive = false,
                   bool wholeWords = false);

signals:
    void syntaxStateChanged(const QString& errorText, int line);
    /// Emitted on Ctrl+S while editor focused (parent saves script file).
    void saveRequested();

protected:
    bool event(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    friend class LuaEditorGutter;
    struct Impl;
    Impl* impl_ = nullptr; // internal (owner of implementation details)

    int firstErrorLine_ = 0;
    QString syntaxErrorText_;
};

} // namespace rme::ui
