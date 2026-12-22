#include "app/OptimizeDialog.h"

#include "core/Geometry.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace rme::ui {

namespace {

QString qs(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

} // namespace

OptimizeDialog::OptimizeDialog(const Model& model, QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("rmeOptimizeDialog"));
    setWindowTitle(QStringLiteral("Оптимизация модели"));
    setModal(true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(10);

    auto* titleLabel = new QLabel(QStringLiteral("Оптимизация модели"), this);
    titleLabel->setProperty("rmeRole", QStringLiteral("title"));
    rootLayout->addWidget(titleLabel);

    const ModelStats stats = computeStats(model);
    auto* summaryLabel = new QLabel(
        QStringLiteral("Текущая модель «%1»: деталей — %2, вершин — %3, треугольников — %4.")
            .arg(model.name.empty() ? QStringLiteral("unit") : qs(model.name))
            .arg(static_cast<qulonglong>(stats.pieces))
            .arg(static_cast<qulonglong>(stats.vertices))
            .arg(static_cast<qulonglong>(stats.triangles)),
        this);
    summaryLabel->setProperty("rmeRole", QStringLiteral("subtitle"));
    summaryLabel->setWordWrap(true);
    rootLayout->addWidget(summaryLabel);

    auto* geometryBox = new QGroupBox(QStringLiteral("Геометрия"), this);
    auto* geometryLayout = new QGridLayout(geometryBox);
    geometryLayout->setContentsMargins(10, 8, 10, 8);
    geometryLayout->setHorizontalSpacing(18);
    geometryLayout->setVerticalSpacing(6);

    weldVertices_ = new QCheckBox(QStringLiteral("Сваривать одинаковые вершины"), geometryBox);
    weldVertices_->setObjectName(QStringLiteral("rmeOptWeld"));
    weldVertices_->setChecked(true);
    weldVertices_->setToolTip(QStringLiteral("Объединить вершины с совпадающими позицией, нормалью и UV."));
    geometryLayout->addWidget(weldVertices_, 0, 0);

    removeDegenerate_ = new QCheckBox(QStringLiteral("Удалить вырожденные треугольники"), geometryBox);
    removeDegenerate_->setObjectName(QStringLiteral("rmeOptDegenerate"));
    removeDegenerate_->setChecked(true);
    removeDegenerate_->setToolTip(QStringLiteral("Удалить треугольники нулевой площади и с повторяющимися индексами."));
    geometryLayout->addWidget(removeDegenerate_, 0, 1);

    removeUnusedVertices_ = new QCheckBox(QStringLiteral("Удалить неиспользуемые вершины"), geometryBox);
    removeUnusedVertices_->setObjectName(QStringLiteral("rmeOptUnusedVertices"));
    removeUnusedVertices_->setChecked(true);
    removeUnusedVertices_->setToolTip(QStringLiteral("Удалить вершины, на которые не ссылается ни один треугольник."));
    geometryLayout->addWidget(removeUnusedVertices_, 1, 0);

    rebuildIndices_ = new QCheckBox(QStringLiteral("Перестроить индексы"), geometryBox);
    rebuildIndices_->setObjectName(QStringLiteral("rmeOptRebuildIndices"));
    rebuildIndices_->setChecked(true);
    rebuildIndices_->setToolTip(QStringLiteral("Перестроить индексный буфер для последовательного доступа к вершинам."));
    geometryLayout->addWidget(rebuildIndices_, 1, 1);

    recomputeNormals_ = new QCheckBox(QStringLiteral("Пересчитать нормали"), geometryBox);
    recomputeNormals_->setObjectName(QStringLiteral("rmeOptRecomputeNormals"));
    recomputeNormals_->setChecked(false);
    recomputeNormals_->setToolTip(QStringLiteral("Заново вычислить сглаженные нормали по геометрии."));
    geometryLayout->addWidget(recomputeNormals_, 2, 0);

    mergeMeshes_ = new QCheckBox(QStringLiteral("Объединить совместимые меши"), geometryBox);
    mergeMeshes_->setObjectName(QStringLiteral("rmeOptMergeMeshes"));
    mergeMeshes_->setChecked(false);
    mergeMeshes_->setToolTip(QStringLiteral("Объединить листовые детали с общим материалом, не задействованные в анимациях. Иерархия анимаций сохраняется."));
    geometryLayout->addWidget(mergeMeshes_, 2, 1);
    rootLayout->addWidget(geometryBox);

    auto* textureBox = new QGroupBox(QStringLiteral("Текстуры"), this);
    auto* textureLayout = new QGridLayout(textureBox);
    textureLayout->setContentsMargins(10, 8, 10, 8);
    textureLayout->setHorizontalSpacing(18);
    textureLayout->setVerticalSpacing(6);

    optimizeTextures_ = new QCheckBox(QStringLiteral("Оптимизировать текстуры (уменьшить до макс. размера)"), textureBox);
    optimizeTextures_->setObjectName(QStringLiteral("rmeOptTextures"));
    optimizeTextures_->setChecked(false);
    optimizeTextures_->setToolTip(QStringLiteral("Уменьшить текстуры, превышающие заданный размер, и перекодировать их в PNG."));
    textureLayout->addWidget(optimizeTextures_, 0, 0);

    auto* sizeRow = new QWidget(textureBox);
    auto* sizeLayout = new QHBoxLayout(sizeRow);
    sizeLayout->setContentsMargins(0, 0, 0, 0);
    sizeLayout->setSpacing(8);
    auto* sizeLabel = new QLabel(QStringLiteral("Максимальный размер:"), sizeRow);
    maxTextureSize_ = new QSpinBox(sizeRow);
    maxTextureSize_->setObjectName(QStringLiteral("rmeOptMaxTextureSize"));
    maxTextureSize_->setRange(16, 8192);
    maxTextureSize_->setSingleStep(16);
    maxTextureSize_->setValue(1024);
    maxTextureSize_->setSuffix(QStringLiteral(" px"));
    maxTextureSize_->setToolTip(QStringLiteral("Текстуры больше этого размера будут пропорционально уменьшены (степень двойки: 16–8192)."));
    sizeLayout->addWidget(sizeLabel);
    sizeLayout->addWidget(maxTextureSize_);
    sizeLayout->addStretch(1);
    textureLayout->addWidget(sizeRow, 1, 0);

    removeUnusedTextures_ = new QCheckBox(QStringLiteral("Удалить неиспользуемые текстуры"), textureBox);
    removeUnusedTextures_->setObjectName(QStringLiteral("rmeOptRemoveTextures"));
    removeUnusedTextures_->setChecked(false);
    removeUnusedTextures_->setToolTip(QStringLiteral("Удалить текстуры, на которые не ссылаются материалы и слоты texture1/texture2."));
    textureLayout->addWidget(removeUnusedTextures_, 2, 0);
    rootLayout->addWidget(textureBox);

    auto* hintLabel = new QLabel(
        QStringLiteral("Оптимизация выполняется в фоне. Результат применяется как одно отменяемое действие (Undo)."), this);
    hintLabel->setProperty("rmeRole", QStringLiteral("hint"));
    hintLabel->setWordWrap(true);
    rootLayout->addWidget(hintLabel);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttonBox->setObjectName(QStringLiteral("rmeOptimizeButtons"));
    if (QPushButton* okButton = buttonBox->button(QDialogButtonBox::Ok)) {
        okButton->setObjectName(QStringLiteral("rmeOptimizeOk"));
        okButton->setText(QStringLiteral("Оптимизировать"));
        okButton->setIcon(QIcon());
        okButton->setDefault(true);
    }
    if (QPushButton* cancelButton = buttonBox->button(QDialogButtonBox::Cancel)) {
        cancelButton->setText(QStringLiteral("Отмена"));
        cancelButton->setIcon(QIcon());
    }
    connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    rootLayout->addWidget(buttonBox);

    QCheckBox* const boxes[] = {weldVertices_,   removeDegenerate_,       removeUnusedVertices_,
                                rebuildIndices_, recomputeNormals_,      mergeMeshes_,
                                optimizeTextures_, removeUnusedTextures_};
    for (QCheckBox* box : boxes) {
        connect(box, &QCheckBox::toggled, this, &OptimizeDialog::updateControls);
    }

    setMinimumWidth(560);
    updateControls();
}

void OptimizeDialog::updateControls() {
    maxTextureSize_->setEnabled(optimizeTextures_->isChecked());
    const QCheckBox* boxes[] = {weldVertices_,   removeDegenerate_,       removeUnusedVertices_,
                                rebuildIndices_, recomputeNormals_,      mergeMeshes_,
                                optimizeTextures_, removeUnusedTextures_};
    bool any = false;
    for (const QCheckBox* box : boxes) {
        if (box && box->isChecked()) {
            any = true;
            break;
        }
    }
    if (QPushButton* okButton = findChild<QPushButton*>(QStringLiteral("rmeOptimizeOk"))) {
        okButton->setEnabled(any);
    }
}

OptimizeOptions OptimizeDialog::options() const {
    OptimizeOptions opts;
    opts.weldVertices = weldVertices_->isChecked();
    opts.removeDegenerateTriangles = removeDegenerate_->isChecked();
    opts.removeUnusedVertices = removeUnusedVertices_->isChecked();
    opts.rebuildIndices = rebuildIndices_->isChecked();
    opts.recomputeNormals = recomputeNormals_->isChecked();
    opts.mergeCompatibleMeshes = mergeMeshes_->isChecked();
    opts.optimizeTextures = optimizeTextures_->isChecked();
    opts.maxTextureSize = maxTextureSize_->value();
    opts.removeUnusedTextures = removeUnusedTextures_->isChecked();
    return opts;
}

} // namespace rme::ui
