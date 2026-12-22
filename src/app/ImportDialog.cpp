#include "app/ImportDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace rme::ui {

ImportDialog::ImportDialog(const QString& filePath, QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("rmeImportDialog"));
    setWindowTitle(QStringLiteral("Импорт модели"));
    setModal(true);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(16, 14, 16, 14);
    rootLayout->setSpacing(10);

    auto* titleLabel = new QLabel(QStringLiteral("Импорт модели"), this);
    titleLabel->setProperty("rmeRole", QStringLiteral("title"));
    rootLayout->addWidget(titleLabel);

    const QFileInfo fileInfo(filePath);
    auto* fileLabel = new QLabel(QStringLiteral("Файл: %1").arg(fileInfo.fileName()), this);
    fileLabel->setProperty("rmeRole", QStringLiteral("subtitle"));
    fileLabel->setWordWrap(true);
    fileLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    fileLabel->setToolTip(filePath);
    rootLayout->addWidget(fileLabel);

    auto* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(8);
    form->setContentsMargins(0, 4, 0, 0);

    scaleSpin_ = new QDoubleSpinBox(this);
    scaleSpin_->setObjectName(QStringLiteral("rmeImportScale"));
    scaleSpin_->setRange(0.0001, 100000.0);
    scaleSpin_->setDecimals(4);
    scaleSpin_->setSingleStep(0.1);
    scaleSpin_->setValue(1.0);
    scaleSpin_->setToolTip(QStringLiteral("Дополнительный равномерный масштаб поверх пересчёта единиц измерения."));
    form->addRow(QStringLiteral("Масштаб:"), scaleSpin_);

    unitCombo_ = new QComboBox(this);
    unitCombo_->setObjectName(QStringLiteral("rmeImportUnits"));
    unitCombo_->addItem(QStringLiteral("Единицы модели (ModelUnits)"),
                        static_cast<int>(ImportOptions::LengthUnit::ModelUnits));
    unitCombo_->addItem(QStringLiteral("Метры"), static_cast<int>(ImportOptions::LengthUnit::Meters));
    unitCombo_->addItem(QStringLiteral("Сантиметры"), static_cast<int>(ImportOptions::LengthUnit::Centimeters));
    unitCombo_->addItem(QStringLiteral("Миллиметры"), static_cast<int>(ImportOptions::LengthUnit::Millimeters));
    unitCombo_->addItem(QStringLiteral("Дюймы"), static_cast<int>(ImportOptions::LengthUnit::Inches));
    unitCombo_->addItem(QStringLiteral("Футы"), static_cast<int>(ImportOptions::LengthUnit::Feet));
    unitCombo_->setCurrentIndex(0);
    unitCombo_->setToolTip(QStringLiteral("Единицы измерения исходного файла. ModelUnits — без пересчёта (1 единица = 1 игровой юнит)."));
    form->addRow(QStringLiteral("Единицы измерения:"), unitCombo_);

    axisCombo_ = new QComboBox(this);
    axisCombo_->setObjectName(QStringLiteral("rmeImportAxis"));
    axisCombo_->addItem(QStringLiteral("Нет (None)"), static_cast<int>(ImportOptions::AxisConversion::None));
    axisCombo_->addItem(QStringLiteral("Z-up → Y-up"), static_cast<int>(ImportOptions::AxisConversion::ZUpToYUp));
    axisCombo_->addItem(QStringLiteral("Y-up → Z-up"), static_cast<int>(ImportOptions::AxisConversion::YUpToZUp));
    axisCombo_->setCurrentIndex(0);
    axisCombo_->setToolTip(QStringLiteral("Преобразование осей координат. Recoil и S3O используют Y-up; OBJ и STL часто хранятся в Z-up."));
    form->addRow(QStringLiteral("Преобразование осей:"), axisCombo_);

    centeringCombo_ = new QComboBox(this);
    centeringCombo_->setObjectName(QStringLiteral("rmeImportCentering"));
    centeringCombo_->addItem(QStringLiteral("Center to Origin"),
                             static_cast<int>(ImportCentering::CenterToOrigin));
    centeringCombo_->addItem(QStringLiteral("Bottom Center to Origin"),
                             static_cast<int>(ImportCentering::BottomCenterToOrigin));
    centeringCombo_->addItem(QStringLiteral("Keep Original Coordinates"),
                             static_cast<int>(ImportCentering::KeepOriginalCoordinates));
    const ImportCentering defaultCentering =
        fileInfo.suffix().toLower() == QStringLiteral("s3o")
            ? ImportCentering::KeepOriginalCoordinates
            : ImportCentering::CenterToOrigin;
    centeringCombo_->setCurrentIndex(
        centeringCombo_->findData(static_cast<int>(defaultCentering)));
    centeringCombo_->setToolTip(QStringLiteral(
        "Размещение модели после импорта: Center to Origin — центр габаритов в (0, 0, 0); "
        "Bottom Center to Origin — центр по X/Z в нуле, нижняя точка на земле (Y = 0); "
        "Keep Original Coordinates — сохранить исходные координаты файла. "
        "Для S3O по умолчанию сохраняются исходные координаты."));
    form->addRow(QStringLiteral("Центрирование:"), centeringCombo_);

    rootLayout->addLayout(form);

    auto* invertBox = new QGroupBox(QStringLiteral("Инверсия осей"), this);
    auto* invertLayout = new QHBoxLayout(invertBox);
    invertLayout->setContentsMargins(10, 8, 10, 8);
    invertLayout->setSpacing(16);
    invertX_ = new QCheckBox(QStringLiteral("Инвертировать X"), invertBox);
    invertY_ = new QCheckBox(QStringLiteral("Инвертировать Y"), invertBox);
    invertZ_ = new QCheckBox(QStringLiteral("Инвертировать Z"), invertBox);
    invertX_->setToolTip(QStringLiteral("Отразить геометрию по оси X."));
    invertY_->setToolTip(QStringLiteral("Отразить геометрию по оси Y."));
    invertZ_->setToolTip(QStringLiteral("Отразить геометрию по оси Z."));
    invertLayout->addWidget(invertX_);
    invertLayout->addWidget(invertY_);
    invertLayout->addWidget(invertZ_);
    invertLayout->addStretch(1);
    rootLayout->addWidget(invertBox);

    auto* geometryBox = new QGroupBox(QStringLiteral("Геометрия и материалы"), this);
    auto* geometryLayout = new QGridLayout(geometryBox);
    geometryLayout->setContentsMargins(10, 8, 10, 8);
    geometryLayout->setHorizontalSpacing(18);
    geometryLayout->setVerticalSpacing(6);

    triangulate_ = new QCheckBox(QStringLiteral("Триангулировать полигоны"), geometryBox);
    triangulate_->setObjectName(QStringLiteral("rmeImportTriangulate"));
    triangulate_->setChecked(true);
    triangulate_->setToolTip(QStringLiteral("Разбить многоугольники на треугольники (обязательно для S3O). Если выключено, файлы с нетреугольными полигонами будут отклонены."));
    geometryLayout->addWidget(triangulate_, 0, 0);

    recomputeNormals_ = new QCheckBox(QStringLiteral("Пересчитать нормали"), geometryBox);
    recomputeNormals_->setToolTip(QStringLiteral("Заново вычислить сглаженные нормали по геометрии."));
    geometryLayout->addWidget(recomputeNormals_, 0, 1);

    weldVertices_ = new QCheckBox(QStringLiteral("Сваривать вершины"), geometryBox);
    weldVertices_->setToolTip(QStringLiteral("Объединить вершины с одинаковыми позицией, нормалью и UV."));
    geometryLayout->addWidget(weldVertices_, 1, 0);

    loadTextures_ = new QCheckBox(QStringLiteral("Загружать текстуры"), geometryBox);
    loadTextures_->setChecked(true);
    loadTextures_->setToolTip(QStringLiteral("Встроить текстуры, на которые ссылаются материалы (OBJ/MTL, FBX, glTF, DAE)."));
    geometryLayout->addWidget(loadTextures_, 1, 1);
    rootLayout->addWidget(geometryBox);

    auto* hierarchyBox = new QGroupBox(QStringLiteral("Структура сцены"), this);
    auto* hierarchyLayout = new QVBoxLayout(hierarchyBox);
    hierarchyLayout->setContentsMargins(10, 8, 10, 8);
    hierarchyLayout->setSpacing(4);
    keepHierarchy_ = new QRadioButton(QStringLiteral("Сохранить иерархию деталей"), hierarchyBox);
    keepHierarchy_->setObjectName(QStringLiteral("rmeImportKeepHierarchy"));
    keepHierarchy_->setChecked(true);
    keepHierarchy_->setToolTip(QStringLiteral("Каждый объект исходного файла станет отдельной деталью с исходной родительской связью."));
    mergeParts_ = new QRadioButton(QStringLiteral("Объединить части (по материалам)"), hierarchyBox);
    mergeParts_->setToolTip(QStringLiteral("Поместить геометрию каждого материала в отдельную деталь под корнем."));
    hierarchyLayout->addWidget(keepHierarchy_);
    hierarchyLayout->addWidget(mergeParts_);
    auto* hierarchyHint = new QLabel(
        QStringLiteral("Объединение упрощает сцену, но удаляет исходную иерархию деталей."), hierarchyBox);
    hierarchyHint->setProperty("rmeRole", QStringLiteral("hint"));
    hierarchyHint->setWordWrap(true);
    hierarchyLayout->addWidget(hierarchyHint);
    rootLayout->addWidget(hierarchyBox);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttonBox->setObjectName(QStringLiteral("rmeImportButtons"));
    if (QPushButton* okButton = buttonBox->button(QDialogButtonBox::Ok)) {
        okButton->setText(QStringLiteral("Импортировать"));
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

    setMinimumWidth(520);
}

ImportOptions ImportDialog::options() const {
    ImportOptions opts;
    opts.scale = static_cast<float>(scaleSpin_->value());
    opts.unit = static_cast<ImportOptions::LengthUnit>(unitCombo_->currentData().toInt());
    opts.axisConversion = static_cast<ImportOptions::AxisConversion>(axisCombo_->currentData().toInt());
    opts.centering = static_cast<ImportCentering>(centeringCombo_->currentData().toInt());
    opts.invertX = invertX_->isChecked();
    opts.invertY = invertY_->isChecked();
    opts.invertZ = invertZ_->isChecked();
    opts.triangulate = triangulate_->isChecked();
    opts.recomputeNormals = recomputeNormals_->isChecked();
    opts.weldVertices = weldVertices_->isChecked();
    opts.mergePieces = mergeParts_->isChecked();
    opts.loadTextures = loadTextures_->isChecked();
    return opts;
}

} // namespace rme::ui
