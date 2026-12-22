#include "app/VisualEditorPanel.h"

#include "core/Model.h"
#include "scripting/ScriptTypes.h"
#include "scripting/UnitDefLua.h"

#include <QFrame>
#include <QScrollArea>
#include <QVBoxLayout>

#include <string>
#include <vector>

namespace rme::ui {

namespace {

QString qs(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

QString firstDiagnostic(const std::vector<Diagnostic>& diagnostics, Severity severity) {
    for (const Diagnostic& diagnostic : diagnostics) {
        if (diagnostic.severity == severity && !diagnostic.message.empty()) {
            return qs(diagnostic.message);
        }
    }
    return {};
}

} // namespace

VisualEditorPanel::VisualEditorPanel(EditorContext* context, QWidget* parent)
    : QWidget(parent), context_(context) {
    setObjectName(QStringLiteral("rmeVisualEditorPanel"));

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(6, 6, 6, 6);
    rootLayout->setSpacing(6);

    auto* container = new QScrollArea(this);
    container->setObjectName(QStringLiteral("rmeVisualEditorContainer"));
    container->setWidgetResizable(true);
    container->setFrameShape(QFrame::NoFrame);
    container->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    container->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    visualForm_ = new UnitVisualForm(container);
    container->setWidget(visualForm_);
    rootLayout->addWidget(container, 1);

    QObject::connect(visualForm_, &UnitVisualForm::configEdited, this,
                     [this]() { onVisualConfigEdited(); });

    if (context_ != nullptr) {
        QObject::connect(context_, &EditorContext::modelChanged, this, [this]() { refresh(); });
        QObject::connect(context_, &EditorContext::selectionChanged, this, [this]() { refresh(); });
    }

    refresh();
}

VisualEditorPanel::~VisualEditorPanel() = default;

UnitVisualForm* VisualEditorPanel::visualForm() const {
    return visualForm_;
}

const ScriptFile* VisualEditorPanel::currentUnitDefFile(const Model& model) const {
    if (!model.scripting.selectedFile.empty()) {
        const ScriptFile* selected = findScriptFile(model.scripting, model.scripting.selectedFile);
        if (selected != nullptr && selected->kind == ScriptFileKind::UnitDef) return selected;
    }
    for (const ScriptFile& file : model.scripting.files) {
        if (file.kind == ScriptFileKind::UnitDef) return &file;
    }
    return nullptr;
}

void VisualEditorPanel::refresh() {
    if (context_ == nullptr || visualForm_ == nullptr || refreshing_) return;
    refreshing_ = true;
    struct Guard {
        bool& flag;
        ~Guard() { flag = false; }
    } guard{refreshing_};

    syncVisualForm();
}

void VisualEditorPanel::syncVisualForm() {
    if (context_ == nullptr || visualForm_ == nullptr) return;
    const Model& m = context_->document().model();
    const ScriptFile* file = currentUnitDefFile(m);
    UnitConfig config = effectiveUnitConfig(m);
    QString warning;
    if (file != nullptr) {
        const ParsedUnitDef parsed = parseUnitDefLuaForVisual(file->content, m);
        if (!parsed.safeToEdit) {
            warning = parsed.reason.empty()
                          ? QStringLiteral("UnitDef Lua нельзя безопасно редактировать визуально; "
                                           "исходный код сохранён без изменений.")
                          : qs(parsed.reason);
            if (parsed.foundUnitDefTable) config = parsed.config;
        } else {
            config = parsed.config;
        }
    }

    visualSyncing_ = true;
    visualForm_->setModelCollisionSummary(m);
    visualForm_->setModelWeaponSummary(m);
    visualForm_->setConfig(config);
    if (warning.isEmpty()) {
        visualForm_->setWarning(QString());
        visualForm_->setEditable(true);
        lastAnnouncedWarning_.clear();
    } else {
        visualForm_->setWarning(warning);
        visualForm_->setEditable(false);
        if (warning != lastAnnouncedWarning_) {
            lastAnnouncedWarning_ = warning;
            Q_EMIT statusMessage(
                QStringLiteral("Визуальное редактирование UnitDef недоступно: %1").arg(warning), 6000);
        }
    }
    visualSyncing_ = false;
}

void VisualEditorPanel::onVisualConfigEdited() {
    if (visualSyncing_ || refreshing_ || context_ == nullptr || visualForm_ == nullptr) return;
    const Model& m = context_->document().model();
    UnitConfig config = visualForm_->config();
    sanitizeUnitConfig(config);
    const ScriptFile* file = currentUnitDefFile(m);

    if (file != nullptr) {
        const std::string unitPath = file->path;
        const std::string code = file->content;
        std::string outCode;
        std::vector<Diagnostic> diagnostics;
        const bool ok = updateUnitDefLuaFields(code, config, m, outCode, &diagnostics);
        if (!ok) {
            QString reason = firstDiagnostic(diagnostics, Severity::Warning);
            if (reason.isEmpty()) reason = firstDiagnostic(diagnostics, Severity::Error);
            if (reason.isEmpty()) reason = QStringLiteral("Не удалось безопасно обновить UnitDef Lua.");
            visualSyncing_ = true;
            visualForm_->setWarning(reason);
            visualForm_->setEditable(false);
            visualSyncing_ = false;
            lastAnnouncedWarning_ = reason;
            Q_EMIT statusMessage(QStringLiteral("Изменения не применены: исходный UnitDef Lua сохранён."),
                                 5000);
            return;
        }

        Model after = m;
        after.scripting.unit = config;
        after.scripting.initialized = true;
        if (ScriptFile* target = findScriptFile(after.scripting, unitPath)) {
            target->content = outCode;
            if (target->autoGenerated) {
                target->hasManualEdits = target->content != target->lastGeneratedContent;
            }
        }
        const std::string newFingerprint = computeModelFingerprint(after);
        if (newFingerprint != computeModelFingerprint(m)) {
            const bool updated = context_->commit(
                QStringLiteral("Изменение UnitDef"),
                [config, unitPath, outCode, newFingerprint](Model& target) {
                    target.scripting.unit = config;
                    target.scripting.initialized = true;
                    if (ScriptFile* scriptFile = findScriptFile(target.scripting, unitPath)) {
                        scriptFile->content = outCode;
                        if (scriptFile->autoGenerated) {
                            scriptFile->hasManualEdits =
                                scriptFile->content != scriptFile->lastGeneratedContent;
                            scriptFile->sourceFingerprint = newFingerprint;
                        }
                    }
                    return true;
                });
            if (!updated) {
                Q_EMIT statusMessage(QStringLiteral("Не удалось сохранить изменения UnitDef."), 5000);
                return;
            }
            Q_EMIT statusMessage(QStringLiteral("UnitDef обновлён: %1").arg(qs(unitPath)), 3000);
        }
        return;
    }

    Model after = m;
    after.scripting.unit = config;
    after.scripting.initialized = true;
    if (computeModelFingerprint(after) != computeModelFingerprint(m)) {
        const bool updated = context_->commit(
            QStringLiteral("Изменение UnitDef"), [config](Model& target) {
                target.scripting.unit = config;
                target.scripting.initialized = true;
                return true;
            });
        if (!updated) {
            Q_EMIT statusMessage(QStringLiteral("Не удалось сохранить изменения UnitDef."), 5000);
            return;
        }
        Q_EMIT statusMessage(QStringLiteral("Параметры UnitDef сохранены в модель."), 2500);
    }
}

} // namespace rme::ui
