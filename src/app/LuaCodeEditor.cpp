#include "app/LuaCodeEditor.h"

#include "app/LuaHighlighter.h"
#include "scripting/LuaCompletion.h"
#include "scripting/LuaSyntax.h"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QCompleter>
#include <QCoreApplication>
#include <QEvent>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPolygonF>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QStringListModel>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtGlobal>

#include <algorithm>

namespace rme::ui {

class LuaEditorGutter;

namespace {

bool isWordCharacter(QChar ch) {
    return ch.isLetterOrNumber() || ch == QLatin1Char('_');
}

bool isIdentifierStart(QChar ch) {
    return ch.isLetter() || ch == QLatin1Char('_');
}

bool isIdentifierPart(QChar ch) {
    return ch.isLetterOrNumber() || ch == QLatin1Char('_');
}

QChar matchingCloser(QChar open) {
    switch (open.unicode()) {
    case '(':
        return QLatin1Char(')');
    case '[':
        return QLatin1Char(']');
    case '{':
        return QLatin1Char('}');
    case '"':
        return QLatin1Char('"');
    case '\'':
        return QLatin1Char('\'');
    default:
        return QChar();
    }
}

bool isMatchingPair(QChar open, QChar close) {
    return !open.isNull() && matchingCloser(open) == close;
}

int luaLongBracketOpenLength(const QString& text, int pos, int* eqCount) {
    if (pos < 0 || pos >= text.size() || text.at(pos) != QLatin1Char('[')) {
        return -1;
    }
    int j = pos + 1;
    while (j < text.size() && text.at(j) == QLatin1Char('=')) {
        ++j;
    }
    if (j < text.size() && text.at(j) == QLatin1Char('[')) {
        if (eqCount != nullptr) {
            *eqCount = j - pos - 1;
        }
        return j - pos + 1;
    }
    return -1;
}

QString longBracketCloser(int eqCount) {
    return QStringLiteral("]") + QString(eqCount, QLatin1Char('=')) + QLatin1Char(']');
}

struct LexState {
    bool inLineComment = false;
    bool inLongComment = false;
    bool inLongString = false;
    bool inShortString = false;
    int longEq = 0;
    QChar quote;
};

/// Scans Lua source before the cursor to determine whether the cursor is
/// inside a comment or string. Used to avoid spurious completions.
LexState scanLuaState(const QString& text) {
    LexState state;
    int i = 0;
    const int n = text.size();
    while (i < n) {
        const QChar ch = text.at(i);
        if (state.inLineComment) {
            if (ch == QLatin1Char('\n')) {
                state.inLineComment = false;
            }
            ++i;
            continue;
        }
        if (state.inLongComment || state.inLongString) {
            const QString closer = longBracketCloser(state.longEq);
            const int p = text.indexOf(closer, i);
            if (p < 0) {
                return state;
            }
            i = p + closer.size();
            state.inLongComment = false;
            state.inLongString = false;
            state.longEq = 0;
            continue;
        }
        if (state.inShortString) {
            if (ch == QLatin1Char('\\')) {
                i += 2;
                continue;
            }
            if (ch == state.quote) {
                state.inShortString = false;
                state.quote = QChar();
                ++i;
                continue;
            }
            if (ch == QLatin1Char('\n')) {
                state.inShortString = false;
                state.quote = QChar();
                ++i;
                continue;
            }
            ++i;
            continue;
        }
        if (ch == QLatin1Char('-') && i + 1 < n && text.at(i + 1) == QLatin1Char('-')) {
            int eq = 0;
            const int openLen = luaLongBracketOpenLength(text, i + 2, &eq);
            if (openLen > 0) {
                state.inLongComment = true;
                state.longEq = eq;
                i += 2 + openLen;
                continue;
            }
            state.inLineComment = true;
            i += 2;
            continue;
        }
        if (ch == QLatin1Char('[')) {
            int eq = 0;
            const int openLen = luaLongBracketOpenLength(text, i, &eq);
            if (openLen > 0) {
                state.inLongString = true;
                state.longEq = eq;
                i += openLen;
                continue;
            }
            ++i;
            continue;
        }
        if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
            state.inShortString = true;
            state.quote = ch;
            ++i;
            continue;
        }
        ++i;
    }
    return state;
}

QString stripLuaLineComment(const QString& line) {
    QChar quote;
    bool escaped = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar ch = line.at(i);
        if (!quote.isNull()) {
            if (escaped) {
                escaped = false;
            } else if (ch == QLatin1Char('\\')) {
                escaped = true;
            } else if (ch == quote) {
                quote = QChar();
            }
            continue;
        }
        if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
            quote = ch;
            continue;
        }
        if (ch == QLatin1Char('-') && i + 1 < line.size() && line.at(i + 1) == QLatin1Char('-')) {
            return line.left(i);
        }
    }
    return line;
}

bool startsWithWord(const QString& text, const QString& word) {
    if (!text.startsWith(word)) {
        return false;
    }
    if (text.size() == word.size()) {
        return true;
    }
    return !isIdentifierPart(text.at(word.size()));
}

bool endsWithWord(const QString& text, const QString& word) {
    if (!text.endsWith(word)) {
        return false;
    }
    if (text.size() == word.size()) {
        return true;
    }
    return !isIdentifierPart(text.at(text.size() - word.size() - 1));
}

bool containsWord(const QString& text, const QString& word) {
    int from = 0;
    while (true) {
        const int idx = text.indexOf(word, from);
        if (idx < 0) {
            return false;
        }
        const bool leftOk = idx == 0 || !isIdentifierPart(text.at(idx - 1));
        const bool rightOk = idx + word.size() >= text.size() || !isIdentifierPart(text.at(idx + word.size()));
        if (leftOk && rightOk) {
            return true;
        }
        from = idx + 1;
    }
}

QString dedentOneLevel(QString indent) {
    if (indent.endsWith(QLatin1Char('\t'))) {
        indent.chop(1);
        return indent;
    }
    int removed = 0;
    while (removed < 4 && indent.endsWith(QLatin1Char(' '))) {
        indent.chop(1);
        ++removed;
    }
    return indent;
}

void appendUnique(QStringList& list, const QString& value) {
    if (!value.isEmpty() && !list.contains(value)) {
        list.append(value);
    }
}

const QStringList& luaKeywordCandidates() {
    static const QStringList list = {
        QStringLiteral("and"),      QStringLiteral("break"),  QStringLiteral("do"),
        QStringLiteral("else"),     QStringLiteral("elseif"), QStringLiteral("end"),
        QStringLiteral("false"),    QStringLiteral("for"),    QStringLiteral("function"),
        QStringLiteral("goto"),     QStringLiteral("if"),     QStringLiteral("in"),
        QStringLiteral("local"),    QStringLiteral("nil"),    QStringLiteral("not"),
        QStringLiteral("or"),       QStringLiteral("repeat"), QStringLiteral("return"),
        QStringLiteral("then"),     QStringLiteral("true"),   QStringLiteral("until"),
        QStringLiteral("while"),
    };
    return list;
}

const QStringList& engineFunctionCandidates() {
    static const QStringList list = {
        QStringLiteral("Move"),          QStringLiteral("Turn"),
        QStringLiteral("Scale"),         QStringLiteral("Show"),
        QStringLiteral("Hide"),          QStringLiteral("Sleep"),
        QStringLiteral("Signal"),        QStringLiteral("StartThread"),
        QStringLiteral("SetSignalMask"), QStringLiteral("WaitForMove"),
        QStringLiteral("WaitForTurn"),   QStringLiteral("WaitForScale"),
        QStringLiteral("StopMoving"),    QStringLiteral("StopMovingRaw"),
        QStringLiteral("StopSpin"),      QStringLiteral("Spin"),
        QStringLiteral("piece"),         QStringLiteral("Flare"),
        QStringLiteral("Explode"),       QStringLiteral("SmokeUnit"),
        QStringLiteral("EmitSfx"),       QStringLiteral("PlaySound"),
        QStringLiteral("SetUnitValue"),  QStringLiteral("GetUnitValue"),
        QStringLiteral("SetUnitMoveGoal"), QStringLiteral("AimWeapon"),
        QStringLiteral("AimShore"),      QStringLiteral("AimFromWeapon"),
        QStringLiteral("QueryWeapon"),   QStringLiteral("QueryLandingPad"),
        QStringLiteral("Shot"),          QStringLiteral("BlockShot"),
        QStringLiteral("TargetCleared"), QStringLiteral("MoveDone"),
        QStringLiteral("TurnDone"),      QStringLiteral("ScaleDone"),
        QStringLiteral("MotionDone"),
    };
    return list;
}

const QStringList& stdlibCandidates() {
    static const QStringList list = {
        QStringLiteral("assert"),       QStringLiteral("collectgarbage"),
        QStringLiteral("dofile"),       QStringLiteral("error"),
        QStringLiteral("getmetatable"), QStringLiteral("ipairs"),
        QStringLiteral("load"),         QStringLiteral("loadstring"),
        QStringLiteral("next"),         QStringLiteral("pairs"),
        QStringLiteral("pcall"),        QStringLiteral("print"),
        QStringLiteral("rawequal"),     QStringLiteral("rawget"),
        QStringLiteral("rawlen"),       QStringLiteral("rawset"),
        QStringLiteral("require"),      QStringLiteral("select"),
        QStringLiteral("setmetatable"), QStringLiteral("tonumber"),
        QStringLiteral("tostring"),     QStringLiteral("type"),
        QStringLiteral("unpack"),       QStringLiteral("xpcall"),
        QStringLiteral("coroutine"),    QStringLiteral("debug"),
        QStringLiteral("io"),           QStringLiteral("math"),
        QStringLiteral("os"),           QStringLiteral("package"),
        QStringLiteral("string"),       QStringLiteral("table"),
        QStringLiteral("_G"),           QStringLiteral("_VERSION"),
    };
    return list;
}

const QStringList& springApiNames() {
    static const QStringList list = {
        QStringLiteral("Echo"),               QStringLiteral("GetGameFrame"),
        QStringLiteral("GetGameSeconds"),     QStringLiteral("GetGameTime"),
        QStringLiteral("GetGameSpeed"),       QStringLiteral("GetUnitID"),
        QStringLiteral("GetUnitDefID"),       QStringLiteral("GetUnitPosition"),
        QStringLiteral("GetUnitVelocity"),    QStringLiteral("GetUnitHealth"),
        QStringLiteral("GetUnitMaxHealth"),   QStringLiteral("GetUnitDirection"),
        QStringLiteral("GetUnitHeading"),     QStringLiteral("GetUnitSpeed"),
        QStringLiteral("GetUnitTeam"),        QStringLiteral("GetUnitAllyTeam"),
        QStringLiteral("GetUnitRadius"),      QStringLiteral("GetUnitHeight"),
        QStringLiteral("GetUnitMatrix"),      QStringLiteral("GetUnitPieceMatrix"),
        QStringLiteral("GetUnitPiecePosition"), QStringLiteral("GetUnitPieceDirection"),
        QStringLiteral("GetUnitPieceCollisionVolumeData"),
        QStringLiteral("SetUnitPieceCollisionVolumeData"),
        QStringLiteral("SetUnitCollisionVolumeData"),
        QStringLiteral("SetUnitSelectionVolumeData"),
        QStringLiteral("GetUnitCollisionVolumeData"),
        QStringLiteral("GetUnitSelectionVolumeData"),
        QStringLiteral("CreateUnit"),         QStringLiteral("DestroyUnit"),
        QStringLiteral("UnitScript"),         QStringLiteral("GetConfigInt"),
        QStringLiteral("GetConfigString"),    QStringLiteral("GetConfigBool"),
        QStringLiteral("GetModOptions"),      QStringLiteral("GetMapOptions"),
        QStringLiteral("GetTeamInfo"),        QStringLiteral("GetPlayerInfo"),
        QStringLiteral("GetMyTeamID"),        QStringLiteral("GetMyAllyTeamID"),
        QStringLiteral("GetSpectatingState"), QStringLiteral("GetSelectedUnits"),
        QStringLiteral("GetUnitCommands"),    QStringLiteral("GetGroundHeight"),
        QStringLiteral("GetGroundNormal"),    QStringLiteral("GetMapWidth"),
        QStringLiteral("GetMapHeight"),       QStringLiteral("IsPosInMap"),
        QStringLiteral("ValidUnitID"),        QStringLiteral("IsUnitInWater"),
        QStringLiteral("IsUnitOnGround"),     QStringLiteral("IsUnitInAir"),
        QStringLiteral("GetWind"),            QStringLiteral("GetTidalStrength"),
        QStringLiteral("GetSolarStrength"),
    };
    return list;
}

const QStringList& unitDefFieldCandidates() {
    static const QStringList list = {
        QStringLiteral("id"),           QStringLiteral("name"),
        QStringLiteral("humanName"),    QStringLiteral("description"),
        QStringLiteral("objectname"),   QStringLiteral("script"),
        QStringLiteral("buildPic"),     QStringLiteral("category"),
        QStringLiteral("maxDamage"),    QStringLiteral("health"),
        QStringLiteral("metalCost"),    QStringLiteral("energyCost"),
        QStringLiteral("buildTime"),    QStringLiteral("buildSpeed"),
        QStringLiteral("workertime"),   QStringLiteral("buildDistance"),
        QStringLiteral("footprintX"),   QStringLiteral("footprintZ"),
        QStringLiteral("sightDistance"), QStringLiteral("maxVelocity"),
        QStringLiteral("speed"),        QStringLiteral("turnRate"),
        QStringLiteral("turnInPlace"),  QStringLiteral("canMove"),
        QStringLiteral("canAttack"),    QStringLiteral("canGuard"),
        QStringLiteral("canPatrol"),    QStringLiteral("builder"),
        QStringLiteral("reclaimable"),  QStringLiteral("repairable"),
        QStringLiteral("movementClass"), QStringLiteral("yardMap"),
        QStringLiteral("maxWaterDepth"), QStringLiteral("minWaterDepth"),
        QStringLiteral("collisionVolumeType"), QStringLiteral("collisionVolumeScale"),
        QStringLiteral("collisionVolumeOffsets"),
        QStringLiteral("selectionVolumeType"), QStringLiteral("selectionVolumeScale"),
        QStringLiteral("selectionVolumeOffsets"),
        QStringLiteral("customParams"),
    };
    return list;
}

QStringList fallbackCandidates() {
    QStringList list;
    const auto addAll = [&list](const QStringList& source) {
        for (const QString& item : source) {
            appendUnique(list, item);
        }
    };
    addAll(luaKeywordCandidates());
    addAll(engineFunctionCandidates());
    addAll(stdlibCandidates());
    appendUnique(list, QStringLiteral("Spring"));
    appendUnique(list, QStringLiteral("UnitDef"));
    appendUnique(list, QStringLiteral("UnitDefs"));
    appendUnique(list, QStringLiteral("Game"));
    return list;
}

QFont pickMonospaceFont() {
    const QStringList preferred = {
        QStringLiteral("Liberation Mono"), QStringLiteral("DejaVu Sans Mono"),
        QStringLiteral("JetBrains Mono"),   QStringLiteral("Adwaita Mono"),
        QStringLiteral("Source Code Pro"),  QStringLiteral("Noto Sans Mono"),
        QStringLiteral("Courier New"),      QStringLiteral("Courier 10 Pitch"),
    };
    const QStringList installed = QFontDatabase::families();
    for (const QString& family : preferred) {
        if (!installed.contains(family)) {
            continue;
        }
        QFont font(family);
        font.setStyleHint(QFont::Monospace);
        font.setFixedPitch(true);
        const QFontInfo info(font);
        if (info.fixedPitch() && info.family().compare(family, Qt::CaseInsensitive) == 0) {
            return font;
        }
    }
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    fixed.setStyleHint(QFont::Monospace);
    fixed.setFixedPitch(true);
    if (!QFontInfo(fixed).fixedPitch()) {
        for (const QString& family : installed) {
            QFont candidate(family);
            candidate.setStyleHint(QFont::Monospace);
            candidate.setFixedPitch(true);
            const QFontInfo info(candidate);
            if (info.fixedPitch() && info.family().compare(family, Qt::CaseInsensitive) == 0) {
                return candidate;
            }
        }
    }
    return fixed;
}

} // namespace

class LuaCodeEditor::Impl {
public:
    explicit Impl(LuaCodeEditor* editor);
    ~Impl();

    LuaCodeEditor* q = nullptr;
    LuaEditorGutter* gutter = nullptr;
    LuaHighlighter* highlighter = nullptr;
    QTimer* syntaxTimer = nullptr;
    int gutterWidth = 0;

    struct FoldRange {
        int startLine = 0;
        int endLine = 0;
    };
    QList<FoldRange> foldRanges;
    QSet<int> foldedLines;
    QList<int> errorLines;
    int autoDedentedElseLine = -1;

    QCompleter* completer = nullptr;
    QStringListModel* completionListModel = nullptr;
    bool hasCompletionContext = false;
    Model completionModelData;
    ScriptingState completionScriptingData;
    int completionStart = -1;
    QString completionBarePrefix;
    bool completionPieceContext = false;
    QHash<QString, QString> insertionByLabel;

    QFrame* findPanel = nullptr;
    QLineEdit* findEdit = nullptr;
    QLineEdit* replaceEdit = nullptr;
    QCheckBox* caseCheck = nullptr;
    QCheckBox* wholeCheck = nullptr;
    QPushButton* findNextButton = nullptr;
    QPushButton* findPrevButton = nullptr;
    QPushButton* replaceButton = nullptr;
    QPushButton* replaceAllButton = nullptr;
    QPushButton* findCloseButton = nullptr;

    void setupCompletion();
    void setupFinder();
    void updateGutterWidth();
    void updateGutterGeometry();
    void positionFindPanel();
    void showFindPanel(bool withReplace);
    void hideFindPanel();
    void findFromPanel(bool backward);
    void replaceCurrentFromPanel();

    void recomputeFoldRanges();
    void applyFoldVisibility();
    bool isLineFoldableInternal(int line) const;
    bool isLineFoldedInternal(int line) const;
    void toggleFold(int line);
    void unfoldAllInternal();

    void runSyntaxCheck();
    void applySyntaxSelections();

    bool handleAutoPairOpen(QChar ch);
    bool handleAutoPairSkip(QChar ch);
    bool handlePairBackspace();
    bool handleNewline();
    bool handleAutoDedentForClosingChar(QChar ch);

    bool requestCompletions(bool force);
    void hideCompletions();
    void insertCompletion(const QString& label);
    bool acceptCurrentCompletion();
    void updateAfterCustomText(QChar ch);
    void updateCompletionsAfterTyping(const QKeyEvent* event);
};

class LuaEditorGutter : public QWidget {
public:
    explicit LuaEditorGutter(LuaCodeEditor* editor)
        : QWidget(editor), editor_(editor) {
        setObjectName(QStringLiteral("rmeLuaGutter"));
        setFocusPolicy(Qt::NoFocus);
    }

    int foldColumnWidth() const { return 16; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    int lineAt(int y) const;
    LuaCodeEditor* editor_ = nullptr;
};

int LuaEditorGutter::lineAt(int y) const {
    if (editor_ == nullptr) {
        return -1;
    }
    for (QTextBlock block = editor_->firstVisibleBlock(); block.isValid(); block = block.next()) {
        if (!block.isVisible()) {
            continue;
        }
        const QRectF geometry = editor_->blockBoundingGeometry(block).translated(editor_->contentOffset());
        const int top = qRound(geometry.top());
        const int height = qRound(editor_->blockBoundingRect(block).height());
        if (y >= top && y < top + height) {
            return block.blockNumber() + 1;
        }
        if (top > y) {
            break;
        }
    }
    return -1;
}

void LuaEditorGutter::paintEvent(QPaintEvent* event) {
    if (editor_ == nullptr || event == nullptr) {
        return;
    }
    QPainter painter(this);
    const QPalette pal = editor_->palette();
    const bool dark = pal.color(QPalette::Base).lightness() < 128;
    QColor background = pal.color(QPalette::Base);
    background = dark ? background.darker(112) : background.darker(105);
    painter.fillRect(rect(), background);

    const int foldWidth = foldColumnWidth();
    const int numberRight = width() - foldWidth - 4;

    painter.setFont(editor_->font());
    const QColor textColor = pal.color(QPalette::Text);
    QColor muted = textColor;
    muted.setAlpha(150);
    const QColor accent = pal.color(QPalette::Highlight);
    const QColor errorColor = dark ? QColor(QStringLiteral("#f06a63")) : QColor(QStringLiteral("#c93a33"));
    const QTextBlock cursorBlock = editor_->textCursor().block();

    for (QTextBlock block = editor_->firstVisibleBlock(); block.isValid(); block = block.next()) {
        if (!block.isVisible()) {
            continue;
        }
        const QRectF geometry = editor_->blockBoundingGeometry(block).translated(editor_->contentOffset());
        const int top = qRound(geometry.top());
        if (top > event->rect().bottom()) {
            break;
        }
        const int height = qRound(editor_->blockBoundingRect(block).height());
        if (top + height < event->rect().top()) {
            continue;
        }
        const int line = block.blockNumber() + 1;
        if (block == cursorBlock) {
            QColor current = accent;
            current.setAlpha(dark ? 55 : 35);
            painter.fillRect(QRect(0, top, width() - 1, height), current);
        }
        QColor color = (block == cursorBlock) ? textColor : muted;
        if (editor_->impl_ != nullptr && editor_->impl_->errorLines.contains(line)) {
            color = errorColor;
        }
        painter.setPen(color);
        painter.drawText(0, top, numberRight, height, Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(line));

        if (editor_->isLineFoldable(line)) {
            const bool folded = editor_->isLineFolded(line);
            QColor markerColor = folded ? accent : muted;
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setPen(Qt::NoPen);
            painter.setBrush(markerColor);
            const qreal cx = width() - foldWidth / 2.0 - 1.0;
            const qreal cy = top + height / 2.0;
            QPolygonF triangle;
            if (folded) {
                triangle << QPointF(cx - 4.0, cy - 5.0) << QPointF(cx + 5.0, cy)
                         << QPointF(cx - 4.0, cy + 5.0);
            } else {
                triangle << QPointF(cx - 5.0, cy - 3.0) << QPointF(cx + 5.0, cy - 3.0)
                         << QPointF(cx, cy + 4.0);
            }
            painter.drawPolygon(triangle);
            painter.restore();
        }
    }

    painter.setPen(QPen(pal.color(QPalette::Mid), 1));
    painter.drawLine(width() - 1, 0, width() - 1, height());
}

void LuaEditorGutter::mousePressEvent(QMouseEvent* event) {
    if (event != nullptr && event->button() == Qt::LeftButton && editor_ != nullptr) {
        const int line = lineAt(static_cast<int>(event->position().y()));
        if (line > 0 && editor_->isLineFoldable(line)) {
            editor_->toggleFoldAtLine(line);
            event->accept();
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

LuaCodeEditor::Impl::Impl(LuaCodeEditor* editor)
    : q(editor) {
    // Widget setup is intentionally deferred to LuaCodeEditor's constructor
    // body: its event filter may receive events while child widgets are being
    // created/hidden, and must not observe an uninitialized LuaCodeEditor::impl_.
}

LuaCodeEditor::Impl::~Impl() = default;

void LuaCodeEditor::Impl::setupCompletion() {
    completionListModel = new QStringListModel(q);
    completionListModel->setObjectName(QStringLiteral("rmeLuaCompletionModel"));
    completer = new QCompleter(q);
    completer->setObjectName(QStringLiteral("rmeLuaCompleter"));
    completer->setModel(completionListModel);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->setFilterMode(Qt::MatchStartsWith);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setWrapAround(false);
    completer->setModelSorting(QCompleter::UnsortedModel);
    completer->setWidget(q);
    if (QAbstractItemView* popup = completer->popup()) {
        popup->setObjectName(QStringLiteral("rmeLuaCompleterPopup"));
        popup->setFocusPolicy(Qt::NoFocus);
        popup->setAttribute(Qt::WA_ShowWithoutActivating, true);
    }
    QObject::connect(completer, QOverload<const QString&>::of(&QCompleter::activated), q,
                     [this](const QString& text) {
                         insertCompletion(text);
                         if (q != nullptr) {
                             q->setFocus(Qt::OtherFocusReason);
                         }
                     });
}

void LuaCodeEditor::Impl::setupFinder() {
    findPanel = new QFrame(q);
    findPanel->setObjectName(QStringLiteral("rmeLuaFindPanel"));
    findPanel->setFrameShape(QFrame::StyledPanel);
    findPanel->setAutoFillBackground(true);
    findPanel->hide();

    auto* rootLayout = new QVBoxLayout(findPanel);
    rootLayout->setContentsMargins(6, 6, 6, 6);
    rootLayout->setSpacing(4);

    auto* findRow = new QHBoxLayout();
    findRow->setSpacing(4);

    findEdit = new QLineEdit(findPanel);
    findEdit->setObjectName(QStringLiteral("rmeLuaFindEdit"));
    findEdit->setPlaceholderText(QStringLiteral("Найти"));
    findEdit->setClearButtonEnabled(true);
    findRow->addWidget(findEdit, 1);

    findPrevButton = new QPushButton(QStringLiteral("Назад"), findPanel);
    findPrevButton->setObjectName(QStringLiteral("rmeLuaFindPrevButton"));
    findRow->addWidget(findPrevButton);

    findNextButton = new QPushButton(QStringLiteral("Далее"), findPanel);
    findNextButton->setObjectName(QStringLiteral("rmeLuaFindNextButton"));
    findRow->addWidget(findNextButton);

    findCloseButton = new QPushButton(QStringLiteral("Закрыть"), findPanel);
    findCloseButton->setObjectName(QStringLiteral("rmeLuaFindCloseButton"));
    findRow->addWidget(findCloseButton);

    rootLayout->addLayout(findRow);

    auto* optionRow = new QHBoxLayout();
    optionRow->setSpacing(10);
    caseCheck = new QCheckBox(QStringLiteral("Учитывать регистр"), findPanel);
    caseCheck->setObjectName(QStringLiteral("rmeLuaCaseSensitiveCheck"));
    optionRow->addWidget(caseCheck);
    wholeCheck = new QCheckBox(QStringLiteral("Слова целиком"), findPanel);
    wholeCheck->setObjectName(QStringLiteral("rmeLuaWholeWordsCheck"));
    optionRow->addWidget(wholeCheck);
    optionRow->addStretch(1);
    rootLayout->addLayout(optionRow);

    auto* replaceRow = new QHBoxLayout();
    replaceRow->setSpacing(4);
    replaceEdit = new QLineEdit(findPanel);
    replaceEdit->setObjectName(QStringLiteral("rmeLuaReplaceEdit"));
    replaceEdit->setPlaceholderText(QStringLiteral("Заменить"));
    replaceEdit->setClearButtonEnabled(true);
    replaceRow->addWidget(replaceEdit, 1);

    replaceButton = new QPushButton(QStringLiteral("Заменить"), findPanel);
    replaceButton->setObjectName(QStringLiteral("rmeLuaReplaceButton"));
    replaceRow->addWidget(replaceButton);

    replaceAllButton = new QPushButton(QStringLiteral("Заменить все"), findPanel);
    replaceAllButton->setObjectName(QStringLiteral("rmeLuaReplaceAllButton"));
    replaceRow->addWidget(replaceAllButton);

    rootLayout->addLayout(replaceRow);

    findEdit->setMinimumWidth(180);
    replaceEdit->setMinimumWidth(180);

    findPanel->installEventFilter(q);
    const QList<QWidget*> children = findPanel->findChildren<QWidget*>();
    for (QWidget* child : children) {
        child->installEventFilter(q);
    }

    QObject::connect(findNextButton, &QPushButton::clicked, q, [this]() {
        findFromPanel(false);
    });
    QObject::connect(findPrevButton, &QPushButton::clicked, q, [this]() {
        findFromPanel(true);
    });
    QObject::connect(findCloseButton, &QPushButton::clicked, q, [this]() {
        hideFindPanel();
    });
    QObject::connect(replaceButton, &QPushButton::clicked, q, [this]() {
        replaceCurrentFromPanel();
    });
    QObject::connect(replaceAllButton, &QPushButton::clicked, q, [this]() {
        if (findEdit != nullptr) {
            q->replaceAll(findEdit->text(), replaceEdit != nullptr ? replaceEdit->text() : QString(),
                          caseCheck != nullptr && caseCheck->isChecked(),
                          wholeCheck != nullptr && wholeCheck->isChecked());
        }
    });

    replaceEdit->hide();
    replaceButton->hide();
    replaceAllButton->hide();
}

void LuaCodeEditor::Impl::updateGutterGeometry() {
    if (gutter == nullptr || q == nullptr) {
        return;
    }
    const QRect contents = q->contentsRect();
    const int topOffset = q->viewport()->mapTo(q, QPoint(0, 0)).y();
    gutter->setGeometry(contents.left(), topOffset, gutterWidth, q->viewport()->height());
    gutter->update();
}

void LuaCodeEditor::Impl::updateGutterWidth() {
    if (q == nullptr || gutter == nullptr) {
        return;
    }
    const int blockCount = qMax(1, q->document()->blockCount());
    const int digits = qMax(2, QString::number(blockCount).size());
    const QFontMetrics metrics(q->font());
    const int width = 8 + metrics.horizontalAdvance(QLatin1Char('9')) * digits + gutter->foldColumnWidth();
    if (width != gutterWidth) {
        gutterWidth = width;
        q->setViewportMargins(gutterWidth, 0, 0, 0);
    }
    updateGutterGeometry();
}

void LuaCodeEditor::Impl::positionFindPanel() {
    if (findPanel == nullptr || q == nullptr) {
        return;
    }
    const QSize hint = findPanel->sizeHint();
    const int panelWidth = qMax(hint.width(), findPanel->minimumWidth());
    if (findPanel->width() != panelWidth || findPanel->height() != hint.height()) {
        findPanel->resize(panelWidth, hint.height());
    }
    const int x = qMax(8, q->width() - panelWidth - 12);
    const int y = 8;
    findPanel->move(x, y);
    findPanel->raise();
}

void LuaCodeEditor::Impl::showFindPanel(bool withReplace) {
    if (findPanel == nullptr) {
        setupFinder();
    }
    if (findPanel == nullptr || findEdit == nullptr) {
        return;
    }
    const QTextCursor cursor = q->textCursor();
    if (cursor.hasSelection()) {
        QString selected = cursor.selectedText();
        selected.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
        const int newline = selected.indexOf(QLatin1Char('\n'));
        if (newline >= 0) {
            selected.truncate(newline);
        }
        if (!selected.isEmpty()) {
            findEdit->setText(selected);
        }
    }
    if (replaceEdit != nullptr) {
        replaceEdit->setVisible(withReplace);
    }
    if (replaceButton != nullptr) {
        replaceButton->setVisible(withReplace);
    }
    if (replaceAllButton != nullptr) {
        replaceAllButton->setVisible(withReplace);
    }
    findPanel->setMinimumWidth(withReplace ? 520 : 380);
    if (findPanel->layout() != nullptr) {
        findPanel->layout()->activate();
    }
    findPanel->adjustSize();
    positionFindPanel();
    findPanel->show();
    findPanel->raise();
    findEdit->setFocus(Qt::OtherFocusReason);
    findEdit->selectAll();
}

void LuaCodeEditor::Impl::hideFindPanel() {
    if (findPanel != nullptr && findPanel->isVisible()) {
        findPanel->hide();
    }
    if (q != nullptr) {
        q->setFocus(Qt::OtherFocusReason);
    }
}

void LuaCodeEditor::Impl::findFromPanel(bool backward) {
    if (findEdit == nullptr) {
        return;
    }
    q->findNext(findEdit->text(), backward, caseCheck != nullptr && caseCheck->isChecked(),
                wholeCheck != nullptr && wholeCheck->isChecked());
}

void LuaCodeEditor::Impl::replaceCurrentFromPanel() {
    if (findEdit == nullptr || replaceEdit == nullptr) {
        return;
    }
    const QString needle = findEdit->text();
    if (needle.isEmpty()) {
        return;
    }
    const bool caseSensitive = caseCheck != nullptr && caseCheck->isChecked();
    const bool wholeWords = wholeCheck != nullptr && wholeCheck->isChecked();
    QTextCursor cursor = q->textCursor();
    bool selectionMatches =
        cursor.hasSelection() &&
        (caseSensitive ? cursor.selectedText() == needle
                       : cursor.selectedText().compare(needle, Qt::CaseInsensitive) == 0);
    if (!selectionMatches) {
        if (!q->findNext(needle, false, caseSensitive, wholeWords)) {
            return;
        }
        cursor = q->textCursor();
        selectionMatches = cursor.hasSelection();
    }
    if (selectionMatches) {
        cursor.beginEditBlock();
        cursor.insertText(replaceEdit->text());
        cursor.endEditBlock();
        q->setTextCursor(cursor);
    }
    q->findNext(needle, false, caseSensitive, wholeWords);
}

void LuaCodeEditor::Impl::recomputeFoldRanges() {
    foldRanges.clear();
    if (q == nullptr) {
        return;
    }
    const QString text = q->toPlainText();
    enum class FrameKind {
        Function,
        If,
        For,
        While,
        Do,
        Repeat,
        Brace,
    };
    struct Frame {
        FrameKind kind = FrameKind::Do;
        int line = 1;
        bool awaitingDo = false;
    };
    QList<Frame> stack;
    const auto addRange = [this](int startLine, int endLine) {
        if (endLine >= startLine + 2) {
            foldRanges.append(FoldRange{startLine, endLine});
        }
    };

    int line = 1;
    int i = 0;
    const int n = text.size();
    while (i < n) {
        const QChar ch = text.at(i);
        if (ch == QLatin1Char('\n')) {
            ++line;
            ++i;
            continue;
        }
        if (ch == QLatin1Char('-') && i + 1 < n && text.at(i + 1) == QLatin1Char('-')) {
            int eq = 0;
            const int openLen = luaLongBracketOpenLength(text, i + 2, &eq);
            int end = n;
            if (openLen > 0) {
                const QString closer = longBracketCloser(eq);
                const int p = text.indexOf(closer, i + 2 + openLen);
                end = p >= 0 ? p + closer.size() : n;
            } else {
                const int p = text.indexOf(QLatin1Char('\n'), i + 2);
                end = p >= 0 ? p : n;
            }
            for (int k = i; k < end; ++k) {
                if (text.at(k) == QLatin1Char('\n')) {
                    ++line;
                }
            }
            i = end;
            continue;
        }
        if (ch == QLatin1Char('[')) {
            int eq = 0;
            const int openLen = luaLongBracketOpenLength(text, i, &eq);
            if (openLen > 0) {
                const QString closer = longBracketCloser(eq);
                const int p = text.indexOf(closer, i + openLen);
                const int end = p >= 0 ? p + closer.size() : n;
                for (int k = i; k < end; ++k) {
                    if (text.at(k) == QLatin1Char('\n')) {
                        ++line;
                    }
                }
                i = end;
                continue;
            }
            ++i;
            continue;
        }
        if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
            const QChar quote = ch;
            ++i;
            while (i < n && text.at(i) != quote) {
                if (text.at(i) == QLatin1Char('\\')) {
                    if (i + 1 < n) {
                        if (text.at(i + 1) == QLatin1Char('\n')) {
                            ++line;
                        }
                        i += 2;
                    } else {
                        ++i;
                    }
                    continue;
                }
                if (text.at(i) == QLatin1Char('\n')) {
                    ++line;
                    ++i;
                    break;
                }
                ++i;
            }
            if (i < n && text.at(i) == quote) {
                ++i;
            }
            continue;
        }
        if (isIdentifierStart(ch)) {
            const int start = i;
            ++i;
            while (i < n && isIdentifierPart(text.at(i))) {
                ++i;
            }
            const QString word = text.mid(start, i - start);
            if (word == QStringLiteral("function")) {
                stack.append(Frame{FrameKind::Function, line, false});
            } else if (word == QStringLiteral("if")) {
                stack.append(Frame{FrameKind::If, line, false});
            } else if (word == QStringLiteral("for")) {
                stack.append(Frame{FrameKind::For, line, true});
            } else if (word == QStringLiteral("while")) {
                stack.append(Frame{FrameKind::While, line, true});
            } else if (word == QStringLiteral("do")) {
                if (!stack.isEmpty() && stack.last().awaitingDo &&
                    (stack.last().kind == FrameKind::For || stack.last().kind == FrameKind::While)) {
                    stack.last().awaitingDo = false;
                } else {
                    stack.append(Frame{FrameKind::Do, line, false});
                }
            } else if (word == QStringLiteral("repeat")) {
                stack.append(Frame{FrameKind::Repeat, line, false});
            } else if (word == QStringLiteral("until")) {
                if (!stack.isEmpty()) {
                    const Frame frame = stack.takeLast();
                    if (frame.kind == FrameKind::Repeat) {
                        addRange(frame.line, line);
                    }
                }
            } else if (word == QStringLiteral("end")) {
                if (!stack.isEmpty()) {
                    const Frame frame = stack.takeLast();
                    const bool blockFrame = frame.kind == FrameKind::Function ||
                                             frame.kind == FrameKind::If ||
                                             frame.kind == FrameKind::For ||
                                             frame.kind == FrameKind::While ||
                                             frame.kind == FrameKind::Do;
                    if (blockFrame) {
                        addRange(frame.line, line);
                    }
                }
            }
            continue;
        }
        if (ch == QLatin1Char('{')) {
            stack.append(Frame{FrameKind::Brace, line, false});
            ++i;
            continue;
        }
        if (ch == QLatin1Char('}')) {
            if (!stack.isEmpty()) {
                const Frame frame = stack.takeLast();
                if (frame.kind == FrameKind::Brace) {
                    addRange(frame.line, line);
                }
            }
            ++i;
            continue;
        }
        ++i;
    }

    std::sort(foldRanges.begin(), foldRanges.end(), [](const FoldRange& a, const FoldRange& b) {
        if (a.startLine != b.startLine) {
            return a.startLine < b.startLine;
        }
        return a.endLine > b.endLine;
    });

    QSet<int> validStarts;
    for (const FoldRange& range : foldRanges) {
        validStarts.insert(range.startLine);
    }
    for (auto it = foldedLines.begin(); it != foldedLines.end();) {
        if (!validStarts.contains(*it)) {
            it = foldedLines.erase(it);
        } else {
            ++it;
        }
    }
}

bool LuaCodeEditor::Impl::isLineFoldableInternal(int line) const {
    for (const FoldRange& range : foldRanges) {
        if (range.startLine == line && range.endLine >= range.startLine + 2) {
            return true;
        }
    }
    return false;
}

bool LuaCodeEditor::Impl::isLineFoldedInternal(int line) const {
    return foldedLines.contains(line);
}

void LuaCodeEditor::Impl::applyFoldVisibility() {
    if (q == nullptr) {
        return;
    }
    QTextDocument* document = q->document();
    if (document == nullptr) {
        return;
    }
    const int count = document->blockCount();
    for (int line = 1; line <= count; ++line) {
        QTextBlock block = document->findBlockByNumber(line - 1);
        if (!block.isValid()) {
            continue;
        }
        bool hidden = false;
        for (const FoldRange& range : foldRanges) {
            if (!foldedLines.contains(range.startLine)) {
                continue;
            }
            if (line > range.startLine && line < range.endLine) {
                hidden = true;
                break;
            }
        }
        if (block.isVisible() == hidden) {
            block.setVisible(!hidden);
        }
    }
    document->markContentsDirty(0, document->characterCount());

    QTextBlock current = q->textCursor().block();
    if (current.isValid() && !current.isVisible()) {
        const int currentLine = current.blockNumber() + 1;
        int targetLine = -1;
        for (const FoldRange& range : foldRanges) {
            if (!foldedLines.contains(range.startLine)) {
                continue;
            }
            if (currentLine > range.startLine && currentLine < range.endLine) {
                if (targetLine < 0 || range.startLine < targetLine) {
                    targetLine = range.startLine;
                }
            }
        }
        if (targetLine > 0) {
            QTextBlock target = document->findBlockByNumber(targetLine - 1);
            if (target.isValid()) {
                QTextCursor cursor = q->textCursor();
                cursor.setPosition(target.position() + qMax(0, target.length() - 1));
                q->setTextCursor(cursor);
            }
        }
    }
    if (gutter != nullptr) {
        gutter->update();
    }
}

void LuaCodeEditor::Impl::toggleFold(int line) {
    if (!isLineFoldableInternal(line)) {
        return;
    }
    if (foldedLines.contains(line)) {
        foldedLines.remove(line);
    } else {
        foldedLines.insert(line);
    }
    applyFoldVisibility();
}

void LuaCodeEditor::Impl::unfoldAllInternal() {
    foldedLines.clear();
    applyFoldVisibility();
}

void LuaCodeEditor::Impl::applySyntaxSelections() {
    if (q == nullptr) {
        return;
    }
    QList<QTextEdit::ExtraSelection> selections;
    QTextDocument* document = q->document();
    if (document != nullptr && !errorLines.isEmpty()) {
        const bool dark = q->palette().color(QPalette::Base).lightness() < 128;
        const QColor errorColor =
            dark ? QColor(QStringLiteral("#f06a63")) : QColor(QStringLiteral("#c93a33"));
        QColor background = errorColor;
        background.setAlpha(45);
        for (int line : errorLines) {
            if (line < 1) {
                continue;
            }
            const QTextBlock block = document->findBlockByNumber(line - 1);
            if (!block.isValid()) {
                continue;
            }
            int startPos = block.position();
            int endPos = startPos + qMax(0, block.length() - 1);
            if (endPos <= startPos) {
                endPos = qMin(document->characterCount() - 1, startPos + 1);
            }
            if (endPos <= startPos) {
                endPos = startPos;
            }
            QTextEdit::ExtraSelection selection;
            QTextCursor cursor(document);
            cursor.setPosition(startPos);
            cursor.setPosition(endPos, QTextCursor::KeepAnchor);
            selection.cursor = cursor;
            selection.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
            selection.format.setUnderlineColor(errorColor);
            selection.format.setBackground(background);
            selection.format.setProperty(QTextFormat::FullWidthSelection, true);
            selections.append(selection);
        }
    }
    q->setExtraSelections(selections);
    if (gutter != nullptr) {
        gutter->update();
    }
}

void LuaCodeEditor::Impl::runSyntaxCheck() {
    if (q == nullptr) {
        return;
    }
    const QString source = q->toPlainText();
    const rme::LuaSyntaxResult result = rme::parseLuaSyntax(source.toStdString());

    int newLine = 0;
    QString newMessage;
    QList<int> newErrorLines;
    if (!result.errors.empty()) {
        newLine = qMax(1, result.errors.front().line);
        newMessage = QString::fromStdString(result.errors.front().message);
        if (newMessage.isEmpty()) {
            newMessage = QStringLiteral("Синтаксическая ошибка Lua");
        }
        for (const rme::LuaSyntaxError& error : result.errors) {
            if (error.line >= 1 && !newErrorLines.contains(error.line)) {
                newErrorLines.append(error.line);
            }
        }
    }

    const bool changed = (newLine != q->firstErrorLine_) || (newMessage != q->syntaxErrorText_);
    q->firstErrorLine_ = newLine;
    q->syntaxErrorText_ = newMessage;
    errorLines = newErrorLines;
    applySyntaxSelections();
    if (changed) {
        Q_EMIT q->syntaxStateChanged(newMessage, newLine);
    }
}

bool LuaCodeEditor::Impl::handleAutoPairOpen(QChar ch) {
    const QChar closer = matchingCloser(ch);
    if (closer.isNull()) {
        return false;
    }
    QTextCursor cursor = q->textCursor();
    if (cursor.hasSelection()) {
        return false;
    }
    if ((ch == QLatin1Char('"') || ch == QLatin1Char('\'')) && cursor.position() > 0) {
        const QChar previous = q->document()->characterAt(cursor.position() - 1);
        if (previous == QLatin1Char('\\')) {
            return false;
        }
    }
    cursor.beginEditBlock();
    cursor.insertText(QString(ch) + QString(closer));
    cursor.endEditBlock();
    cursor.movePosition(QTextCursor::Left);
    q->setTextCursor(cursor);
    return true;
}

bool LuaCodeEditor::Impl::handleAutoPairSkip(QChar ch) {
    QTextCursor cursor = q->textCursor();
    if (cursor.hasSelection()) {
        return false;
    }
    const int pos = cursor.position();
    if (pos >= 0 && pos < q->document()->characterCount() - 1 &&
        q->document()->characterAt(pos) == ch) {
        cursor.movePosition(QTextCursor::Right);
        q->setTextCursor(cursor);
        return true;
    }
    return false;
}

bool LuaCodeEditor::Impl::handlePairBackspace() {
    QTextCursor cursor = q->textCursor();
    if (cursor.hasSelection()) {
        return false;
    }
    const int pos = cursor.position();
    if (pos <= 0 || pos >= q->document()->characterCount() - 1) {
        return false;
    }
    const QChar before = q->document()->characterAt(pos - 1);
    const QChar after = q->document()->characterAt(pos);
    if (!isMatchingPair(before, after)) {
        return false;
    }
    cursor.beginEditBlock();
    cursor.setPosition(pos - 1);
    cursor.setPosition(pos + 1, QTextCursor::KeepAnchor);
    cursor.removeSelectedText();
    cursor.endEditBlock();
    q->setTextCursor(cursor);
    return true;
}

bool LuaCodeEditor::Impl::handleNewline() {
    QTextCursor cursor = q->textCursor();
    if (cursor.hasSelection()) {
        return false;
    }
    const int pos = cursor.position();
    const QTextBlock block = cursor.block();
    const QString blockText = block.text();
    const int offset = pos - block.position();
    if (offset < 0 || offset > blockText.size()) {
        return false;
    }
    const QString before = blockText.left(offset);
    const QString after = blockText.mid(offset);
    int lead = 0;
    while (lead < blockText.size() &&
           (blockText.at(lead) == QLatin1Char(' ') || blockText.at(lead) == QLatin1Char('\t'))) {
        ++lead;
    }
    const QString baseIndent = blockText.left(lead);

    if (!before.isEmpty() && !after.isEmpty()) {
        const QChar open = before.at(before.size() - 1);
        const QChar close = matchingCloser(open);
        if ((open == QLatin1Char('{') || open == QLatin1Char('(') || open == QLatin1Char('[')) &&
            !close.isNull() && after.at(0) == close) {
            const QString innerIndent = baseIndent + QStringLiteral("    ");
            cursor.beginEditBlock();
            cursor.insertText(QStringLiteral("\n") + innerIndent + QStringLiteral("\n") + baseIndent);
            cursor.endEditBlock();
            cursor.movePosition(QTextCursor::Up);
            cursor.movePosition(QTextCursor::EndOfBlock);
            q->setTextCursor(cursor);
            q->ensureCursorVisible();
            autoDedentedElseLine = -1;
            return true;
        }
    }

    const QString code = stripLuaLineComment(before);
    const QString trimmedCode = code.trimmed();
    const bool startsEnd = startsWithWord(trimmedCode, QStringLiteral("end")) ||
                           startsWithWord(trimmedCode, QStringLiteral("until")) ||
                           trimmedCode.startsWith(QLatin1Char('}'));
    const bool startsElse = startsWithWord(trimmedCode, QStringLiteral("else"));
    const bool startsElseif = startsWithWord(trimmedCode, QStringLiteral("elseif"));
    const bool startsDedent = startsEnd || startsElse || startsElseif;

    QString indent = startsDedent ? dedentOneLevel(baseIndent) : baseIndent;
    bool opens = false;
    if (startsElse || startsElseif) {
        opens = true;
    }
    if (endsWithWord(trimmedCode, QStringLiteral("then")) ||
        endsWithWord(trimmedCode, QStringLiteral("do")) ||
        endsWithWord(trimmedCode, QStringLiteral("repeat"))) {
        opens = true;
    }
    if (containsWord(trimmedCode, QStringLiteral("function"))) {
        opens = true;
    }
    if (trimmedCode.endsWith(QLatin1Char('{')) || trimmedCode.endsWith(QLatin1Char('(')) ||
        trimmedCode.endsWith(QLatin1Char('['))) {
        opens = true;
    }
    if (endsWithWord(trimmedCode, QStringLiteral("end")) ||
        endsWithWord(trimmedCode, QStringLiteral("until")) ||
        trimmedCode.endsWith(QLatin1Char('}'))) {
        opens = false;
    }
    if (opens) {
        indent += QStringLiteral("    ");
    }

    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral("\n") + indent);
    cursor.endEditBlock();
    q->setTextCursor(cursor);
    q->ensureCursorVisible();
    autoDedentedElseLine = -1;
    return true;
}

bool LuaCodeEditor::Impl::handleAutoDedentForClosingChar(QChar ch) {
    QTextCursor cursor = q->textCursor();
    if (cursor.hasSelection()) {
        return false;
    }
    const QTextBlock block = cursor.block();
    const QString blockText = block.text();
    const int posInBlock = cursor.position() - block.position();
    if (posInBlock < 0 || posInBlock > blockText.size()) {
        return false;
    }
    int lead = 0;
    while (lead < blockText.size() &&
           (blockText.at(lead) == QLatin1Char(' ') || blockText.at(lead) == QLatin1Char('\t'))) {
        ++lead;
    }
    if (lead == 0 || posInBlock < lead) {
        return false;
    }
    if (!blockText.mid(posInBlock).trimmed().isEmpty()) {
        return false;
    }
    const QString lineBefore = blockText.left(posInBlock);
    const QString lineAfter = lineBefore + ch;
    const QString trimmedBefore = lineBefore.trimmed();
    const QString trimmedAfter = lineAfter.trimmed();

    auto completesKeyword = [&](const QString& keyword) {
        return trimmedAfter == keyword && trimmedBefore != keyword &&
               trimmedBefore + ch == keyword;
    };

    bool shouldDedent = false;
    if (ch == QLatin1Char('}')) {
        shouldDedent = trimmedAfter == QStringLiteral("}");
    } else if (completesKeyword(QStringLiteral("end"))) {
        shouldDedent = true;
    } else if (completesKeyword(QStringLiteral("else"))) {
        shouldDedent = true;
    } else if (completesKeyword(QStringLiteral("elseif"))) {
        shouldDedent = (autoDedentedElseLine != block.blockNumber());
    } else if (completesKeyword(QStringLiteral("until"))) {
        shouldDedent = true;
    }
    if (!shouldDedent) {
        return false;
    }

    int removeCount = 0;
    if (blockText.at(lead - 1) == QLatin1Char('\t')) {
        removeCount = 1;
    } else {
        int k = lead - 1;
        while (k >= 0 && removeCount < 4 && blockText.at(k) == QLatin1Char(' ')) {
            ++removeCount;
            --k;
        }
    }
    if (removeCount <= 0) {
        return false;
    }

    QTextCursor edit = cursor;
    edit.beginEditBlock();
    edit.setPosition(block.position() + lead - removeCount);
    edit.setPosition(block.position() + lead, QTextCursor::KeepAnchor);
    edit.removeSelectedText();
    const int newPos = block.position() + posInBlock - removeCount;
    edit.setPosition(newPos);
    edit.insertText(QString(ch));
    edit.endEditBlock();
    q->setTextCursor(edit);

    if (trimmedAfter == QStringLiteral("else")) {
        autoDedentedElseLine = block.blockNumber();
    } else if (trimmedAfter == QStringLiteral("elseif")) {
        autoDedentedElseLine = -1;
    }
    return true;
}

void LuaCodeEditor::Impl::hideCompletions() {
    if (completer != nullptr && completer->popup() != nullptr) {
        completer->popup()->hide();
    }
}

bool LuaCodeEditor::Impl::requestCompletions(bool force) {
    if (q == nullptr || completer == nullptr || completionListModel == nullptr) {
        return false;
    }
    const QString fullText = q->toPlainText();
    const QTextCursor cursor = q->textCursor();
    if (cursor.hasSelection() && !force) {
        hideCompletions();
        return false;
    }
    const int cursorPos = cursor.position();
    const QString before = fullText.left(cursorPos);
    const LexState lexState = scanLuaState(before);

    enum class Kind {
        None,
        Identifier,
        Spring,
        UnitDef,
        Piece,
    };
    Kind kind = Kind::None;
    QString prefix;
    QString qualifier;
    int start = cursorPos;

    static const QRegularExpression pieceRe(
        QStringLiteral("\\bpiece\\s*\\(\\s*([\"'])([^\"'\\n]*)$"));
    static const QRegularExpression springRe(
        QStringLiteral("\\b(Spring(?:\\.UnitScript)?\\.)([A-Za-z0-9_]*)$"));
    static const QRegularExpression unitDefRe(
        QStringLiteral("\\b([Uu]nitDef\\.)([A-Za-z0-9_]*)$"));
    static const QRegularExpression identRe(QStringLiteral("([A-Za-z_][A-Za-z0-9_]*)$"));

    if (!lexState.inLineComment && !lexState.inLongComment && !lexState.inLongString) {
        const QRegularExpressionMatch pieceMatch = pieceRe.match(before);
        if (pieceMatch.hasMatch()) {
            kind = Kind::Piece;
            prefix = pieceMatch.captured(2);
            start = cursorPos - prefix.size();
        }
    }

    if (kind == Kind::None) {
        if (lexState.inLineComment || lexState.inLongComment || lexState.inLongString ||
            lexState.inShortString) {
            hideCompletions();
            return false;
        }
        const QRegularExpressionMatch springMatch = springRe.match(before);
        const QRegularExpressionMatch unitDefMatch = unitDefRe.match(before);
        if (springMatch.hasMatch()) {
            kind = Kind::Spring;
            qualifier = springMatch.captured(1);
            prefix = springMatch.captured(2);
            start = cursorPos - prefix.size();
        } else if (unitDefMatch.hasMatch()) {
            kind = Kind::UnitDef;
            qualifier = unitDefMatch.captured(1);
            prefix = unitDefMatch.captured(2);
            start = cursorPos - prefix.size();
        } else {
            const QRegularExpressionMatch identMatch = identRe.match(before);
            if (identMatch.hasMatch()) {
                kind = Kind::Identifier;
                prefix = identMatch.captured(1);
                start = cursorPos - prefix.size();
            } else if (force) {
                kind = Kind::Identifier;
                prefix.clear();
                start = cursorPos;
            } else {
                hideCompletions();
                return false;
            }
        }
    }

    if (kind == Kind::Identifier && !force) {
        if (prefix.isEmpty() || prefix.at(0).isDigit()) {
            hideCompletions();
            return false;
        }
    }

    QStringList labels;
    if (hasCompletionContext) {
        const QByteArray fullUtf8 = fullText.toUtf8();
        const QByteArray beforeUtf8 = before.toUtf8();
        const std::vector<rme::LuaCompletionItem> items = rme::buildLuaCompletions(
            completionModelData, completionScriptingData, fullUtf8.toStdString(), beforeUtf8.size());
        labels.reserve(static_cast<int>(items.size()));
        for (const rme::LuaCompletionItem& item : items) {
            appendUnique(labels, QString::fromStdString(item.label));
        }
    }

    if (kind == Kind::Piece) {
        for (const Piece& piece : completionModelData.pieces) {
            if (!piece.name.empty()) {
                appendUnique(labels, QString::fromStdString(piece.name));
            }
        }
        if (labels.isEmpty()) {
            hideCompletions();
            return false;
        }
    } else if (kind == Kind::Spring) {
        if (labels.isEmpty()) {
            if (qualifier == QStringLiteral("Spring.")) {
                for (const QString& name : springApiNames()) {
                    appendUnique(labels, qualifier + name);
                }
            } else {
                for (const QString& name : engineFunctionCandidates()) {
                    appendUnique(labels, name);
                }
            }
        }
    } else if (kind == Kind::UnitDef) {
        if (labels.isEmpty()) {
            for (const QString& field : unitDefFieldCandidates()) {
                appendUnique(labels, field);
            }
        }
    } else if (labels.isEmpty()) {
        labels = fallbackCandidates();
    }

    if (labels.isEmpty()) {
        hideCompletions();
        return false;
    }

    QString filterPrefix = prefix;
    bool stripQualifier = false;
    if (kind == Kind::Spring || kind == Kind::UnitDef) {
        bool anyQualified = false;
        bool anyBare = false;
        for (const QString& label : labels) {
            if (label.startsWith(qualifier)) {
                anyQualified = true;
            } else if (!label.contains(QLatin1Char('.'))) {
                anyBare = true;
            }
        }
        if (anyQualified) {
            QStringList normalized;
            for (const QString& label : labels) {
                if (label.startsWith(qualifier)) {
                    appendUnique(normalized, label);
                } else if (!label.contains(QLatin1Char('.'))) {
                    appendUnique(normalized, qualifier + label);
                }
            }
            labels = normalized;
            filterPrefix = qualifier + prefix;
            stripQualifier = true;
        } else if (anyBare) {
            filterPrefix = prefix;
        }
    }

    QStringList filteredLabels;
    QHash<QString, QString> insertionMap;
    for (const QString& label : labels) {
        if (!label.startsWith(filterPrefix, Qt::CaseInsensitive)) {
            continue;
        }
        QString insertion = label;
        if (stripQualifier) {
            if (insertion.startsWith(qualifier)) {
                insertion = insertion.mid(qualifier.size());
            }
        }
        if (insertion.isEmpty() || insertionMap.contains(label)) {
            continue;
        }
        filteredLabels.append(label);
        insertionMap.insert(label, insertion);
    }

    if (filteredLabels.isEmpty()) {
        hideCompletions();
        return false;
    }
    if (!force && filteredLabels.size() == 1 && !prefix.isEmpty() &&
        insertionMap.value(filteredLabels.first()) == prefix) {
        hideCompletions();
        return false;
    }

    completionStart = start;
    completionBarePrefix = prefix;
    completionPieceContext = (kind == Kind::Piece);
    insertionByLabel = insertionMap;

    completionListModel->setStringList(filteredLabels);
    completer->setCompletionPrefix(filterPrefix);
    if (completer->completionCount() <= 0) {
        hideCompletions();
        return false;
    }

    QRect popupRect = q->cursorRect();
    popupRect.moveTopLeft(q->viewport()->mapTo(q, popupRect.topLeft()));
    int popupWidth = completer->popup()->sizeHintForColumn(0) +
                     completer->popup()->verticalScrollBar()->sizeHint().width() + 24;
    popupWidth = qMax(popupWidth, 180);
    popupRect.setWidth(popupWidth);
    completer->complete(popupRect);

    const QAbstractItemModel* proxy = completer->completionModel();
    if (proxy != nullptr) {
        const int rows = proxy->rowCount();
        int selectedRow = 0;
        for (int row = 0; row < rows; ++row) {
            const QModelIndex index = proxy->index(row, 0);
            const QString label = index.data(Qt::DisplayRole).toString();
            if (insertionMap.value(label, label) == prefix) {
                selectedRow = row;
                break;
            }
        }
        if (rows > 0) {
            completer->popup()->setCurrentIndex(proxy->index(selectedRow, 0));
        }
    }
    return true;
}

bool LuaCodeEditor::Impl::acceptCurrentCompletion() {
    if (completer == nullptr || completer->popup() == nullptr ||
        !completer->popup()->isVisible()) {
        return false;
    }
    QModelIndex index = completer->popup()->currentIndex();
    if (!index.isValid()) {
        index = completer->currentIndex();
    }
    if (!index.isValid()) {
        hideCompletions();
        return false;
    }
    const QString label = index.data(Qt::DisplayRole).toString();
    if (label.isEmpty()) {
        hideCompletions();
        return false;
    }
    insertCompletion(label);
    return true;
}

void LuaCodeEditor::Impl::insertCompletion(const QString& label) {
    if (label.isEmpty() || q == nullptr) {
        return;
    }
    const QString insertion = insertionByLabel.value(label, label);
    if (insertion.isEmpty()) {
        return;
    }
    QTextCursor cursor = q->textCursor();
    const int cursorPos = cursor.position();
    int start = completionStart;
    if (start < 0 || start > cursorPos) {
        start = cursorPos;
    }
    cursor.beginEditBlock();
    cursor.setPosition(start);
    cursor.setPosition(cursorPos, QTextCursor::KeepAnchor);
    cursor.insertText(insertion);
    cursor.endEditBlock();
    q->setTextCursor(cursor);
    q->ensureCursorVisible();
    hideCompletions();
    completionStart = -1;
}

void LuaCodeEditor::Impl::updateAfterCustomText(QChar ch) {
    if (completer == nullptr) {
        return;
    }
    if (ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('.') ||
        ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
        requestCompletions(false);
    } else {
        hideCompletions();
    }
}

void LuaCodeEditor::Impl::updateCompletionsAfterTyping(const QKeyEvent* event) {
    if (completer == nullptr || event == nullptr) {
        return;
    }
    const int key = event->key();
    const bool hasModifier =
        (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) != 0;
    if (key == Qt::Key_Backspace || key == Qt::Key_Delete) {
        if (completer->popup()->isVisible()) {
            requestCompletions(false);
        }
        return;
    }
    if (hasModifier) {
        return;
    }
    const QString text = event->text();
    if (!text.isEmpty() && text.at(0).isPrint()) {
        const QChar ch = text.at(0);
        if (ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('.') ||
            ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
            requestCompletions(false);
        } else {
            hideCompletions();
        }
        return;
    }
    if (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up ||
        key == Qt::Key_Down || key == Qt::Key_Home || key == Qt::Key_End ||
        key == Qt::Key_PageUp || key == Qt::Key_PageDown || key == Qt::Key_Backtab) {
        hideCompletions();
    }
}

LuaCodeEditor::LuaCodeEditor(QWidget* parent)
    : QPlainTextEdit(parent), impl_(new Impl(this)) {
    setLineWrapMode(QPlainTextEdit::NoWrap);

    // Now that impl_ is assigned, it is safe to create find-panel child
    // widgets and install the editor event filter.
    impl_->setupCompletion();
    impl_->setupFinder();

    QFont fixedFont = pickMonospaceFont();
    fixedFont.setStyleHint(QFont::Monospace);
    fixedFont.setFixedPitch(true);
    fixedFont.setPointSize(10);
    setFont(fixedFont);
    setTabStopDistance(QFontMetricsF(fixedFont).horizontalAdvance(QLatin1Char(' ')) * 4.0);

    impl_->gutter = new LuaEditorGutter(this);
    impl_->highlighter = new LuaHighlighter(document());
    impl_->highlighter->applyPalette(palette());

    impl_->syntaxTimer = new QTimer(this);
    impl_->syntaxTimer->setSingleShot(true);
    impl_->syntaxTimer->setInterval(200);
    connect(impl_->syntaxTimer, &QTimer::timeout, this, [this]() {
        if (impl_ != nullptr) {
            impl_->runSyntaxCheck();
        }
    });

    connect(this, &QPlainTextEdit::blockCountChanged, this, [this](int) {
        if (impl_ != nullptr) {
            impl_->updateGutterWidth();
        }
    });
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& rect, int dy) {
        if (impl_ == nullptr || impl_->gutter == nullptr) {
            return;
        }
        if (dy != 0) {
            impl_->gutter->scroll(0, dy);
        } else {
            impl_->gutter->update(0, rect.y(), impl_->gutter->width(), rect.height());
        }
        if (rect.contains(viewport()->rect())) {
            impl_->updateGutterWidth();
        }
    });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
        if (impl_ != nullptr && impl_->gutter != nullptr) {
            impl_->gutter->update();
        }
    });
    connect(this, &QPlainTextEdit::textChanged, this, [this]() {
        if (impl_ == nullptr) {
            return;
        }
        impl_->recomputeFoldRanges();
        impl_->applyFoldVisibility();
        if (impl_->gutter != nullptr) {
            impl_->gutter->update();
        }
        if (impl_->syntaxTimer != nullptr) {
            impl_->syntaxTimer->start();
        }
    });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int) {
        if (impl_ != nullptr && impl_->gutter != nullptr) {
            impl_->gutter->update();
        }
    });

    impl_->updateGutterWidth();
    impl_->runSyntaxCheck();
}

LuaCodeEditor::~LuaCodeEditor() {
    delete impl_;
    impl_ = nullptr;
}

void LuaCodeEditor::setCompletionContext(const rme::Model& model,
                                         const rme::ScriptingState& scripting) {
    if (impl_ == nullptr) {
        return;
    }
    impl_->completionModelData = model;
    impl_->completionScriptingData = scripting;
    impl_->hasCompletionContext = true;
}

void LuaCodeEditor::setLuaText(const QString& text) {
    if (impl_ == nullptr) {
        setPlainText(text);
        return;
    }
    impl_->hideCompletions();
    impl_->foldedLines.clear();
    impl_->errorLines.clear();
    impl_->autoDedentedElseLine = -1;
    impl_->completionStart = -1;

    setPlainText(text);
    document()->clearUndoRedoStacks();
    document()->setModified(false);
    QTextCursor cursor = textCursor();
    cursor.movePosition(QTextCursor::Start);
    setTextCursor(cursor);

    impl_->recomputeFoldRanges();
    impl_->applyFoldVisibility();
    if (impl_->highlighter != nullptr) {
        impl_->highlighter->rehighlight();
    }
    if (impl_->syntaxTimer != nullptr) {
        impl_->syntaxTimer->stop();
    }
    impl_->runSyntaxCheck();
    impl_->updateGutterWidth();
    if (impl_->gutter != nullptr) {
        impl_->gutter->update();
    }
}

QString LuaCodeEditor::luaText() const {
    return toPlainText();
}

void LuaCodeEditor::setFontPointSizeClamped(qreal points) {
    const qreal clamped = qBound<qreal>(6.0, points, 48.0);
    QFont newFont = font();
    newFont.setPointSizeF(clamped);
    setFont(newFont);
    setTabStopDistance(QFontMetricsF(newFont).horizontalAdvance(QLatin1Char(' ')) * 4.0);
    if (impl_ != nullptr) {
        impl_->updateGutterWidth();
        if (impl_->gutter != nullptr) {
            impl_->gutter->update();
        }
    }
}

qreal LuaCodeEditor::fontPointSize() const {
    const qreal size = font().pointSizeF();
    if (size > 0.0) {
        return size;
    }
    return QFontInfo(font()).pointSizeF();
}

bool LuaCodeEditor::isLineFoldable(int line) const {
    return impl_ != nullptr && impl_->isLineFoldableInternal(line);
}

bool LuaCodeEditor::isLineFolded(int line) const {
    return impl_ != nullptr && impl_->isLineFoldedInternal(line);
}

void LuaCodeEditor::toggleFoldAtLine(int line) {
    if (impl_ != nullptr) {
        impl_->toggleFold(line);
    }
}

void LuaCodeEditor::unfoldAll() {
    if (impl_ != nullptr) {
        impl_->unfoldAllInternal();
    }
}

void LuaCodeEditor::showFindPanel(bool withReplace) {
    if (impl_ != nullptr) {
        impl_->showFindPanel(withReplace);
    }
}

bool LuaCodeEditor::findNext(const QString& text, bool backward, bool caseSensitive,
                             bool wholeWords) {
    if (text.isEmpty()) {
        return false;
    }
    const QString haystack = toPlainText();
    const int needleLength = text.size();
    if (haystack.size() < needleLength) {
        return false;
    }
    const Qt::CaseSensitivity sensitivity =
        caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const auto validAt = [&](int pos) {
        if (pos < 0 || pos + needleLength > haystack.size()) {
            return false;
        }
        if (!wholeWords) {
            return true;
        }
        if (pos > 0 && isWordCharacter(haystack.at(pos - 1))) {
            return false;
        }
        if (pos + needleLength < haystack.size() &&
            isWordCharacter(haystack.at(pos + needleLength))) {
            return false;
        }
        return true;
    };

    QTextCursor cursor = textCursor();
    int found = -1;
    if (!backward) {
        int from = cursor.hasSelection() ? cursor.selectionEnd() : cursor.position();
        from = qBound(0, from, haystack.size());
        for (int i = haystack.indexOf(text, from, sensitivity); i != -1;
             i = haystack.indexOf(text, i + 1, sensitivity)) {
            if (i >= from && validAt(i)) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            for (int i = haystack.indexOf(text, 0, sensitivity); i != -1 && i < from;
                 i = haystack.indexOf(text, i + 1, sensitivity)) {
                if (validAt(i)) {
                    found = i;
                    break;
                }
            }
        }
    } else {
        int upper = cursor.hasSelection() ? cursor.selectionStart() : cursor.position();
        upper = qBound(0, upper, haystack.size());
        for (int i = haystack.lastIndexOf(text, upper - 1, sensitivity); i != -1;
             i = haystack.lastIndexOf(text, i - 1, sensitivity)) {
            if (i < upper && i + needleLength <= upper && validAt(i)) {
                found = i;
                break;
            }
            if (i <= 0) {
                break;
            }
        }
        if (found < 0) {
            for (int i = haystack.lastIndexOf(text, haystack.size() - 1, sensitivity); i != -1;
                 i = haystack.lastIndexOf(text, i - 1, sensitivity)) {
                if (i >= upper && validAt(i)) {
                    found = i;
                    break;
                }
                if (i <= 0) {
                    break;
                }
            }
        }
    }
    if (found < 0) {
        return false;
    }
    QTextCursor match = textCursor();
    match.setPosition(found);
    match.setPosition(found + needleLength, QTextCursor::KeepAnchor);
    setTextCursor(match);
    ensureCursorVisible();
    return true;
}

int LuaCodeEditor::replaceAll(const QString& find, const QString& replacement, bool caseSensitive,
                              bool wholeWords) {
    if (find.isEmpty()) {
        return 0;
    }
    const QString haystack = toPlainText();
    const int needleLength = find.size();
    if (haystack.size() < needleLength) {
        return 0;
    }
    const Qt::CaseSensitivity sensitivity =
        caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const auto validAt = [&](int pos) {
        if (pos < 0 || pos + needleLength > haystack.size()) {
            return false;
        }
        if (!wholeWords) {
            return true;
        }
        if (pos > 0 && isWordCharacter(haystack.at(pos - 1))) {
            return false;
        }
        if (pos + needleLength < haystack.size() &&
            isWordCharacter(haystack.at(pos + needleLength))) {
            return false;
        }
        return true;
    };

    QList<int> positions;
    int searchFrom = 0;
    while (searchFrom <= haystack.size() - needleLength) {
        const int idx = haystack.indexOf(find, searchFrom, sensitivity);
        if (idx < 0) {
            break;
        }
        if (validAt(idx)) {
            positions.append(idx);
            searchFrom = idx + needleLength;
        } else {
            searchFrom = idx + 1;
        }
    }
    if (positions.isEmpty()) {
        return 0;
    }
    QTextCursor cursor(document());
    cursor.beginEditBlock();
    for (int k = positions.size() - 1; k >= 0; --k) {
        const int pos = positions.at(k);
        cursor.setPosition(pos);
        cursor.setPosition(pos + needleLength, QTextCursor::KeepAnchor);
        cursor.insertText(replacement);
    }
    cursor.endEditBlock();
    return positions.size();
}

bool LuaCodeEditor::event(QEvent* event) {
    if (event != nullptr && event->type() == QEvent::Wheel) {
        wheelEvent(static_cast<QWheelEvent*>(event));
        return event->isAccepted();
    }
    return QPlainTextEdit::event(event);
}

void LuaCodeEditor::keyPressEvent(QKeyEvent* event) {
    if (impl_ == nullptr || event == nullptr) {
        QPlainTextEdit::keyPressEvent(event);
        return;
    }

    const Qt::KeyboardModifiers modifiers = event->modifiers();
    const bool control = (modifiers & Qt::ControlModifier) != 0;
    const bool alt = (modifiers & Qt::AltModifier) != 0;
    const bool shift = (modifiers & Qt::ShiftModifier) != 0;
    const int key = event->key();

    if (impl_->completer != nullptr && impl_->completer->popup() != nullptr &&
        impl_->completer->popup()->isVisible()) {
        if (key == Qt::Key_Escape) {
            impl_->hideCompletions();
            event->accept();
            return;
        }
        if (!control && !alt && (key == Qt::Key_Up || key == Qt::Key_Down ||
                                 key == Qt::Key_PageUp || key == Qt::Key_PageDown)) {
            QKeyEvent forwarded(event->type(), key, modifiers, event->text(), event->isAutoRepeat(),
                                event->count());
            QCoreApplication::sendEvent(impl_->completer->popup(), &forwarded);
            event->accept();
            return;
        }
        if (!control && !alt && key == Qt::Key_Tab) {
            if (impl_->acceptCurrentCompletion()) {
                event->accept();
                return;
            }
            impl_->hideCompletions();
            event->accept();
            return;
        }
        if (!control && !alt && (key == Qt::Key_Return || key == Qt::Key_Enter)) {
            QModelIndex index = impl_->completer->popup()->currentIndex();
            if (!index.isValid()) {
                index = impl_->completer->currentIndex();
            }
            const QString label = index.isValid() ? index.data(Qt::DisplayRole).toString() : QString();
            const QString insertion = impl_->insertionByLabel.value(label, label);
            if (!label.isEmpty() && insertion != impl_->completionBarePrefix) {
                impl_->insertCompletion(label);
                event->accept();
                return;
            }
            impl_->hideCompletions();
            // Fall through so Enter still inserts a newline when the completion
            // is identical to the already typed text.
        }
    }

    if (control && !alt) {
        if (key == Qt::Key_F) {
            showFindPanel(false);
            event->accept();
            return;
        }
        if (key == Qt::Key_H) {
            showFindPanel(true);
            event->accept();
            return;
        }
        if (key == Qt::Key_S) {
            Q_EMIT saveRequested();
            event->accept();
            return;
        }
        if (key == Qt::Key_Space) {
            impl_->requestCompletions(true);
            event->accept();
            return;
        }
        if (key == Qt::Key_Z) {
            if (shift) {
                redo();
            } else {
                undo();
            }
            event->accept();
            return;
        }
        if (key == Qt::Key_Y) {
            redo();
            event->accept();
            return;
        }
        if (key == Qt::Key_Equal || key == Qt::Key_Plus) {
            setFontPointSizeClamped(fontPointSize() + 1.0);
            event->accept();
            return;
        }
        if (key == Qt::Key_Minus) {
            setFontPointSizeClamped(fontPointSize() - 1.0);
            event->accept();
            return;
        }
        if (key == Qt::Key_0) {
            setFontPointSizeClamped(10.0);
            event->accept();
            return;
        }
    }

    if (!control && !alt) {
        if (key == Qt::Key_Escape) {
            if (impl_->findPanel != nullptr && impl_->findPanel->isVisible()) {
                impl_->hideFindPanel();
                event->accept();
                return;
            }
        }
        if ((key == Qt::Key_Return || key == Qt::Key_Enter) && !shift) {
            if (impl_->handleNewline()) {
                impl_->hideCompletions();
                event->accept();
                return;
            }
        }
        if (key == Qt::Key_Backspace && !shift) {
            if (impl_->handlePairBackspace()) {
                impl_->updateAfterCustomText(QChar());
                event->accept();
                return;
            }
        }
        const QString text = event->text();
        if (text.size() == 1 && text.at(0).isPrint()) {
            const QChar ch = text.at(0);
            if (ch == QLatin1Char('"') || ch == QLatin1Char('\'') || ch == QLatin1Char(')') ||
                ch == QLatin1Char(']') || ch == QLatin1Char('}')) {
                if (impl_->handleAutoPairSkip(ch)) {
                    impl_->hideCompletions();
                    event->accept();
                    return;
                }
            }
            if (ch == QLatin1Char('(') || ch == QLatin1Char('[') || ch == QLatin1Char('{') ||
                ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
                if (impl_->handleAutoPairOpen(ch)) {
                    impl_->updateAfterCustomText(ch);
                    event->accept();
                    return;
                }
            }
            if (impl_->handleAutoDedentForClosingChar(ch)) {
                impl_->updateAfterCustomText(ch);
                event->accept();
                return;
            }
        }
    }

    QPlainTextEdit::keyPressEvent(event);
    if (event->isAccepted()) {
        impl_->updateCompletionsAfterTyping(event);
    }
}

void LuaCodeEditor::wheelEvent(QWheelEvent* event) {
    if (event != nullptr &&
        (((QApplication::keyboardModifiers() & Qt::ControlModifier) != 0) ||
         ((event->modifiers() & Qt::ControlModifier) != 0))) {
        int delta = event->angleDelta().y();
        if (delta == 0) {
            delta = event->pixelDelta().y();
        }
        if (delta != 0) {
            int steps = delta / 120;
            if (steps == 0) {
                steps = delta > 0 ? 1 : -1;
            }
            setFontPointSizeClamped(fontPointSize() + steps);
        }
        event->accept();
        return;
    }
    QPlainTextEdit::wheelEvent(event);
}

void LuaCodeEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    if (impl_ == nullptr) {
        return;
    }
    impl_->updateGutterWidth();
    impl_->positionFindPanel();
}

void LuaCodeEditor::changeEvent(QEvent* event) {
    QPlainTextEdit::changeEvent(event);
    if (impl_ == nullptr || event == nullptr) {
        return;
    }
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange ||
        event->type() == QEvent::ApplicationPaletteChange) {
        if (impl_->highlighter != nullptr) {
            impl_->highlighter->applyPalette(palette());
        }
        impl_->applySyntaxSelections();
        if (impl_->gutter != nullptr) {
            impl_->gutter->update();
        }
        if (impl_->findPanel != nullptr) {
            impl_->findPanel->update();
        }
    }
    if (event->type() == QEvent::FontChange) {
        setTabStopDistance(QFontMetricsF(font()).horizontalAdvance(QLatin1Char(' ')) * 4.0);
        impl_->updateGutterWidth();
        impl_->positionFindPanel();
    }
}

bool LuaCodeEditor::eventFilter(QObject* watched, QEvent* event) {
    if (impl_ != nullptr && impl_->findPanel != nullptr && event != nullptr &&
        event->type() == QEvent::KeyPress) {
        const bool isPanelWidget =
            watched == impl_->findPanel ||
            (watched != nullptr && watched->isWidgetType() &&
             static_cast<QWidget*>(watched)->parentWidget() == impl_->findPanel);
        if (isPanelWidget) {
            auto* keyEvent = static_cast<QKeyEvent*>(event);
            if (keyEvent->key() == Qt::Key_Escape) {
                impl_->hideFindPanel();
                return true;
            }
            if ((keyEvent->modifiers() & Qt::ControlModifier) != 0) {
                if (keyEvent->key() == Qt::Key_F) {
                    showFindPanel(false);
                    return true;
                }
                if (keyEvent->key() == Qt::Key_H) {
                    showFindPanel(true);
                    return true;
                }
                if (keyEvent->key() == Qt::Key_S) {
                    Q_EMIT saveRequested();
                    return true;
                }
            }
            if (watched == impl_->findEdit &&
                (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter)) {
                impl_->findFromPanel((keyEvent->modifiers() & Qt::ShiftModifier) != 0);
                return true;
            }
            if (watched == impl_->replaceEdit &&
                (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter)) {
                impl_->replaceCurrentFromPanel();
                return true;
            }
        }
    }
    return QPlainTextEdit::eventFilter(watched, event);
}

} // namespace rme::ui
