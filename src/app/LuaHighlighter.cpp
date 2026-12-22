#include "app/LuaHighlighter.h"

#include <QColor>
#include <QSet>
#include <QString>

namespace rme::ui {

namespace {

constexpr int kCommentStateBase = 1;
constexpr int kStringStateBase = 100;

bool isIdentifierStart(QChar ch) {
    return ch.isLetter() || ch == QLatin1Char('_');
}

bool isIdentifierPart(QChar ch) {
    return ch.isLetterOrNumber() || ch == QLatin1Char('_');
}

bool isHexDigit(QChar ch) {
    const ushort u = ch.unicode();
    return (u >= '0' && u <= '9') || (u >= 'a' && u <= 'f') || (u >= 'A' && u <= 'F');
}

/// Returns the length of a long bracket opener "[=[...[" at pos, or -1.
/// eqCount receives the number of '=' characters.
int longBracketOpenLength(const QString& text, int pos, int* eqCount) {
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

const QSet<QString>& luaKeywords() {
    static const QSet<QString> set = {
        QStringLiteral("and"),      QStringLiteral("break"),  QStringLiteral("do"),
        QStringLiteral("else"),     QStringLiteral("elseif"), QStringLiteral("end"),
        QStringLiteral("false"),    QStringLiteral("for"),    QStringLiteral("function"),
        QStringLiteral("goto"),     QStringLiteral("if"),     QStringLiteral("in"),
        QStringLiteral("local"),    QStringLiteral("nil"),    QStringLiteral("not"),
        QStringLiteral("or"),       QStringLiteral("repeat"), QStringLiteral("return"),
        QStringLiteral("then"),     QStringLiteral("true"),   QStringLiteral("until"),
        QStringLiteral("while"),
    };
    return set;
}

const QSet<QString>& luaBuiltins() {
    static const QSet<QString> set = {
        // Recoil unit script / engine API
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
        QStringLiteral("SetUnitMoveGoal"), QStringLiteral("SetUnitHealth"),
        QStringLiteral("SetUnitExperience"), QStringLiteral("SetUnitMetalExtraction"),
        QStringLiteral("SetUnitWeaponState"), QStringLiteral("SetUnitPieceVisibility"),
        QStringLiteral("AimWeapon"),     QStringLiteral("AimShore"),
        QStringLiteral("AimFromWeapon"), QStringLiteral("QueryWeapon"),
        QStringLiteral("QueryLandingPad"), QStringLiteral("Shot"),
        QStringLiteral("BlockShot"),     QStringLiteral("TargetCleared"),
        QStringLiteral("MoveDone"),      QStringLiteral("TurnDone"),
        QStringLiteral("ScaleDone"),     QStringLiteral("MotionDone"),
        QStringLiteral("Spring"),        QStringLiteral("UnitDef"),
        QStringLiteral("UnitDefs"),      QStringLiteral("Game"),
        QStringLiteral("Script"),        QStringLiteral("CallAsUnit"),
        QStringLiteral("GetScriptEnv"),
        // Spring.* API names (also highlighted after "Spring.")
        QStringLiteral("Echo"),          QStringLiteral("GetGameFrame"),
        QStringLiteral("GetGameSeconds"), QStringLiteral("GetGameTime"),
        QStringLiteral("GetGameSpeed"),  QStringLiteral("GetUnitID"),
        QStringLiteral("GetUnitDefID"),  QStringLiteral("GetUnitPosition"),
        QStringLiteral("GetUnitVelocity"), QStringLiteral("GetUnitHealth"),
        QStringLiteral("GetUnitMaxHealth"), QStringLiteral("GetUnitDirection"),
        QStringLiteral("GetUnitHeading"), QStringLiteral("GetUnitSpeed"),
        QStringLiteral("GetUnitTeam"),   QStringLiteral("GetUnitAllyTeam"),
        QStringLiteral("GetUnitRadius"), QStringLiteral("GetUnitHeight"),
        QStringLiteral("GetUnitMatrix"), QStringLiteral("GetUnitPieceMatrix"),
        QStringLiteral("GetUnitPiecePosition"), QStringLiteral("GetUnitPieceDirection"),
        QStringLiteral("GetUnitPieceCollisionVolumeData"),
        QStringLiteral("SetUnitPieceCollisionVolumeData"),
        QStringLiteral("SetUnitCollisionVolumeData"),
        QStringLiteral("SetUnitSelectionVolumeData"),
        QStringLiteral("GetUnitCollisionVolumeData"),
        QStringLiteral("GetUnitSelectionVolumeData"),
        QStringLiteral("CreateUnit"),    QStringLiteral("DestroyUnit"),
        QStringLiteral("UnitScript"),    QStringLiteral("GetConfigInt"),
        QStringLiteral("GetConfigString"), QStringLiteral("GetConfigBool"),
        QStringLiteral("GetModOptions"), QStringLiteral("GetMapOptions"),
        QStringLiteral("GetTeamInfo"),   QStringLiteral("GetPlayerInfo"),
        QStringLiteral("GetMyTeamID"),   QStringLiteral("GetMyAllyTeamID"),
        QStringLiteral("GetSpectatingState"), QStringLiteral("GetSelectedUnits"),
        QStringLiteral("GetUnitCommands"), QStringLiteral("GetGroundHeight"),
        QStringLiteral("GetGroundNormal"), QStringLiteral("GetMapWidth"),
        QStringLiteral("GetMapHeight"),  QStringLiteral("IsPosInMap"),
        QStringLiteral("ValidUnitID"),   QStringLiteral("IsUnitInWater"),
        QStringLiteral("IsUnitOnGround"), QStringLiteral("IsUnitInAir"),
        QStringLiteral("GetWind"),       QStringLiteral("GetTidalStrength"),
        QStringLiteral("GetSolarStrength"),
        // Lua standard library
        QStringLiteral("assert"),        QStringLiteral("collectgarbage"),
        QStringLiteral("dofile"),        QStringLiteral("error"),
        QStringLiteral("getmetatable"),  QStringLiteral("ipairs"),
        QStringLiteral("load"),          QStringLiteral("loadstring"),
        QStringLiteral("next"),          QStringLiteral("pairs"),
        QStringLiteral("pcall"),         QStringLiteral("print"),
        QStringLiteral("rawequal"),      QStringLiteral("rawget"),
        QStringLiteral("rawlen"),        QStringLiteral("rawset"),
        QStringLiteral("require"),       QStringLiteral("select"),
        QStringLiteral("setmetatable"),  QStringLiteral("tonumber"),
        QStringLiteral("tostring"),      QStringLiteral("type"),
        QStringLiteral("unpack"),        QStringLiteral("xpcall"),
        QStringLiteral("coroutine"),     QStringLiteral("debug"),
        QStringLiteral("io"),            QStringLiteral("math"),
        QStringLiteral("os"),            QStringLiteral("package"),
        QStringLiteral("string"),        QStringLiteral("table"),
        QStringLiteral("_G"),            QStringLiteral("_VERSION"),
    };
    return set;
}

const QSet<QString>& unitDefFields() {
    static const QSet<QString> set = {
        QStringLiteral("id"),            QStringLiteral("name"),
        QStringLiteral("humanName"),     QStringLiteral("description"),
        QStringLiteral("objectname"),    QStringLiteral("script"),
        QStringLiteral("buildPic"),      QStringLiteral("category"),
        QStringLiteral("maxDamage"),     QStringLiteral("health"),
        QStringLiteral("metalCost"),     QStringLiteral("energyCost"),
        QStringLiteral("buildTime"),     QStringLiteral("buildSpeed"),
        QStringLiteral("workertime"),    QStringLiteral("buildDistance"),
        QStringLiteral("footprintX"),    QStringLiteral("footprintZ"),
        QStringLiteral("sightDistance"), QStringLiteral("maxVelocity"),
        QStringLiteral("speed"),         QStringLiteral("turnRate"),
        QStringLiteral("turnInPlace"),   QStringLiteral("canMove"),
        QStringLiteral("canAttack"),     QStringLiteral("canGuard"),
        QStringLiteral("canPatrol"),     QStringLiteral("builder"),
        QStringLiteral("reclaimable"),   QStringLiteral("repairable"),
        QStringLiteral("movementClass"), QStringLiteral("yardMap"),
        QStringLiteral("maxWaterDepth"), QStringLiteral("minWaterDepth"),
        QStringLiteral("collisionVolumeType"), QStringLiteral("collisionVolumeScale"),
        QStringLiteral("collisionVolumeOffsets"),
        QStringLiteral("selectionVolumeType"), QStringLiteral("selectionVolumeScale"),
        QStringLiteral("selectionVolumeOffsets"),
        QStringLiteral("customParams"),
    };
    return set;
}

} // namespace

LuaHighlighter::LuaHighlighter(QTextDocument* document)
    : QSyntaxHighlighter(document) {
    applyPaletteColors(true);
}

void LuaHighlighter::applyPalette(const QPalette& palette) {
    const QColor base = palette.color(QPalette::Base);
    applyPaletteColors(base.lightness() < 128);
    rehighlight();
}

void LuaHighlighter::applyPaletteColors(bool dark) {
    QColor keyword;
    QColor builtin;
    QColor string;
    QColor number;
    QColor comment;
    QColor field;
    if (dark) {
        keyword = QColor(QStringLiteral("#569cd6"));
        builtin = QColor(QStringLiteral("#dcdcaa"));
        string = QColor(QStringLiteral("#ce9178"));
        number = QColor(QStringLiteral("#b5cea8"));
        comment = QColor(QStringLiteral("#6a9955"));
        field = QColor(QStringLiteral("#9cdcfe"));
    } else {
        keyword = QColor(QStringLiteral("#0033b3"));
        builtin = QColor(QStringLiteral("#795e26"));
        string = QColor(QStringLiteral("#a31515"));
        number = QColor(QStringLiteral("#098658"));
        comment = QColor(QStringLiteral("#008000"));
        field = QColor(QStringLiteral("#0451a5"));
    }
    keywordFormat_ = QTextCharFormat();
    keywordFormat_.setForeground(keyword);
    keywordFormat_.setFontWeight(QFont::Bold);
    builtinFormat_ = QTextCharFormat();
    builtinFormat_.setForeground(builtin);
    stringFormat_ = QTextCharFormat();
    stringFormat_.setForeground(string);
    numberFormat_ = QTextCharFormat();
    numberFormat_.setForeground(number);
    commentFormat_ = QTextCharFormat();
    commentFormat_.setForeground(comment);
    commentFormat_.setFontItalic(true);
    fieldFormat_ = QTextCharFormat();
    fieldFormat_.setForeground(field);
}

void LuaHighlighter::highlightNormalText(const QString& text, int start, int end) {
    const int limit = qMin(end, text.size());
    int i = qMax(0, start);
    while (i < limit) {
        const QChar ch = text.at(i);

        if (ch == QLatin1Char('-') && i + 1 < limit && text.at(i + 1) == QLatin1Char('-')) {
            int eq = 0;
            const int openLen = longBracketOpenLength(text, i + 2, &eq);
            if (openLen > 0) {
                const QString closer = longBracketCloser(eq);
                const int p = text.indexOf(closer, i + 2 + openLen);
                if (p >= 0) {
                    const int tokenEnd = p + closer.size();
                    setFormat(i, tokenEnd - i, commentFormat_);
                    i = tokenEnd;
                    continue;
                }
                setFormat(i, text.size() - i, commentFormat_);
                setCurrentBlockState(kCommentStateBase + eq);
                return;
            }
            setFormat(i, text.size() - i, commentFormat_);
            return;
        }

        if (ch == QLatin1Char('[')) {
            int eq = 0;
            const int openLen = longBracketOpenLength(text, i, &eq);
            if (openLen > 0) {
                const QString closer = longBracketCloser(eq);
                const int p = text.indexOf(closer, i + openLen);
                if (p >= 0) {
                    const int tokenEnd = p + closer.size();
                    setFormat(i, tokenEnd - i, stringFormat_);
                    i = tokenEnd;
                    continue;
                }
                setFormat(i, text.size() - i, stringFormat_);
                setCurrentBlockState(kStringStateBase + eq);
                return;
            }
            ++i;
            continue;
        }

        if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
            const QChar quote = ch;
            int j = i + 1;
            while (j < limit) {
                if (text.at(j) == QLatin1Char('\\')) {
                    j += 2;
                    continue;
                }
                if (text.at(j) == quote) {
                    ++j;
                    break;
                }
                ++j;
            }
            j = qMin(j, text.size());
            setFormat(i, j - i, stringFormat_);
            i = j;
            continue;
        }

        const bool startsNumber =
            ch.isDigit() ||
            (ch == QLatin1Char('.') && i + 1 < limit && text.at(i + 1).isDigit());
        if (startsNumber) {
            int j = i;
            if (text.at(j) == QLatin1Char('0') && j + 1 < limit &&
                (text.at(j + 1) == QLatin1Char('x') || text.at(j + 1) == QLatin1Char('X'))) {
                j += 2;
                while (j < limit && (isHexDigit(text.at(j)) || text.at(j) == QLatin1Char('.'))) {
                    ++j;
                }
                if (j < limit && (text.at(j) == QLatin1Char('p') || text.at(j) == QLatin1Char('P'))) {
                    ++j;
                    if (j < limit && (text.at(j) == QLatin1Char('+') || text.at(j) == QLatin1Char('-'))) {
                        ++j;
                    }
                    while (j < limit && text.at(j).isDigit()) {
                        ++j;
                    }
                }
            } else {
                while (j < limit && text.at(j).isDigit()) {
                    ++j;
                }
                if (j < limit && text.at(j) == QLatin1Char('.')) {
                    ++j;
                    while (j < limit && text.at(j).isDigit()) {
                        ++j;
                    }
                }
                if (j < limit && (text.at(j) == QLatin1Char('e') || text.at(j) == QLatin1Char('E'))) {
                    int k = j + 1;
                    if (k < limit && (text.at(k) == QLatin1Char('+') || text.at(k) == QLatin1Char('-'))) {
                        ++k;
                    }
                    if (k < limit && text.at(k).isDigit()) {
                        j = k;
                        while (j < limit && text.at(j).isDigit()) {
                            ++j;
                        }
                    }
                }
            }
            if (j == i) {
                ++j;
            }
            setFormat(i, j - i, numberFormat_);
            i = j;
            continue;
        }

        if (isIdentifierStart(ch)) {
            int j = i + 1;
            while (j < limit && isIdentifierPart(text.at(j))) {
                ++j;
            }
            const QString word = text.mid(i, j - i);
            bool afterDot = false;
            for (int k = i - 1; k >= 0; --k) {
                if (text.at(k).isSpace()) {
                    continue;
                }
                afterDot = text.at(k) == QLatin1Char('.');
                break;
            }
            if (luaKeywords().contains(word)) {
                setFormat(i, j - i, keywordFormat_);
            } else if (luaBuiltins().contains(word)) {
                setFormat(i, j - i, builtinFormat_);
            } else if (unitDefFields().contains(word) || afterDot) {
                setFormat(i, j - i, fieldFormat_);
            }
            i = j;
            continue;
        }

        ++i;
    }
}

void LuaHighlighter::highlightBlock(const QString& text) {
    setCurrentBlockState(0);

    int i = 0;
    const int state = previousBlockState();
    if (state >= kStringStateBase) {
        const int eq = state - kStringStateBase;
        const QString closer = longBracketCloser(eq);
        const int p = text.indexOf(closer, 0);
        if (p < 0) {
            setFormat(0, text.size(), stringFormat_);
            setCurrentBlockState(kStringStateBase + eq);
            return;
        }
        const int tokenEnd = p + closer.size();
        setFormat(0, tokenEnd, stringFormat_);
        i = tokenEnd;
    } else if (state >= kCommentStateBase) {
        const int eq = state - kCommentStateBase;
        const QString closer = longBracketCloser(eq);
        const int p = text.indexOf(closer, 0);
        if (p < 0) {
            setFormat(0, text.size(), commentFormat_);
            setCurrentBlockState(kCommentStateBase + eq);
            return;
        }
        const int tokenEnd = p + closer.size();
        setFormat(0, tokenEnd, commentFormat_);
        i = tokenEnd;
    }

    highlightNormalText(text, i, text.size());
}

} // namespace rme::ui
