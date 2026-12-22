#include "gui_tests.h"

#include "gui_test_support.h"

#include "app/CreateTextureDialog.h"
#include "app/CollapsibleSection.h"
#include "app/EditorContext.h"
#include "app/TexturePanel.h"
#include "app/TexturePreviewWidget.h"
#include "app/TextureSlotEditor.h"
#include "core/Model.h"
#include "materials/Texture.h"
#include "materials/TextureEditing.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDockWidget>
#include <QEventLoop>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QToolButton>
#include <QtTest/QTest>

#include <cstdint>

using namespace gui_test;

namespace {

void processEvents() {
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
}

rme::TextureImage makePatternImage(int width, int height, uint8_t alpha) {
    rme::TextureImage image;
    image.width = width;
    image.height = height;
    image.rgba.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t i = static_cast<size_t>((y * width + x) * 4);
            image.rgba[i + 0] = static_cast<uint8_t>(30 + x * 40);
            image.rgba[i + 1] = static_cast<uint8_t>(60 + y * 40);
            image.rgba[i + 2] = static_cast<uint8_t>(90 + (x + y) * 10);
            image.rgba[i + 3] = alpha;
        }
    }
    return image;
}

rme::ui::TexturePanel* texturePanelOf(rme::ui::MainWindow* window) {
    auto* dock = window->findChild<QDockWidget*>(QStringLiteral("rmeDockTexture"));
    if (dock) {
        dock->show();
        dock->raise();
    }
    processEvents();
    return window->findChild<rme::ui::TexturePanel*>();
}

} // namespace

void TextureEditorTest::slotClearUndo() {
    rme::Model model = makeMainModel();
    const auto asset = rme::makeTextureAsset("unittextures/main.png", makePatternImage(4, 4, 255));
    QVERIFY(asset.ok());
    model.textures.push_back(*asset);
    model.texture1 = asset->name;

    GuiFixture f(std::move(model));
    f.showAndActivate();
    rme::ui::TexturePanel* panel = texturePanelOf(f.window());
    QVERIFY(panel != nullptr);
    auto* editor = panel->findChild<rme::ui::TextureSlotEditor*>(QStringLiteral("rmeTexture1Editor"));
    QVERIFY(editor != nullptr);
    QCOMPARE(editor->lineEdit()->text(), QString::fromStdString(asset->name));

    // Dropping a texture name assigns it (same MIME type as the texture list).
    QMimeData mime;
    mime.setData(QString::fromLatin1(rme::ui::TextureSlotEditor::mimeType()),
                 QByteArrayLiteral("dropped_texture.png"));
    QDragEnterEvent dragEnter(QPoint(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(editor, &dragEnter);
    QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(editor, &drop);
    processEvents();
    QCOMPARE(QString::fromStdString(f.context()->document().model().texture1),
             QStringLiteral("dropped_texture.png"));
    QVERIFY(f.context()->undo());
    processEvents();

    // Clearing the field is an undoable change too.
    QPushButton* clear = editor->clearButton();
    QVERIFY(clear != nullptr);
    clear->click();
    processEvents();
    QVERIFY(f.context()->document().model().texture1.empty());
    QVERIFY(f.context()->undo());
    processEvents();
    QCOMPARE(QString::fromStdString(f.context()->document().model().texture1), asset->name);
}

void TextureEditorTest::sectionsCollapseIndependently() {
    rme::Model model = makeMainModel();
    GuiFixture f(std::move(model));
    f.showAndActivate();
    rme::ui::TexturePanel* panel = texturePanelOf(f.window());
    QVERIFY(panel != nullptr);

    auto* slotsSection = panel->findChild<rme::ui::CollapsibleSection*>(QStringLiteral("rmeSectionTextureSlots"));
    auto* texturesSection = panel->findChild<rme::ui::CollapsibleSection*>(QStringLiteral("rmeSectionTextures"));
    auto* texture2Section = panel->findChild<rme::ui::CollapsibleSection*>(QStringLiteral("rmeSectionTexture2"));
    auto* previewSection = panel->findChild<rme::ui::CollapsibleSection*>(QStringLiteral("rmeSectionPreview"));
    auto* materialsSection = panel->findChild<rme::ui::CollapsibleSection*>(QStringLiteral("rmeSectionMaterials"));
    QVERIFY(slotsSection != nullptr);
    QVERIFY(texturesSection != nullptr);
    QVERIFY(texture2Section != nullptr);
    QVERIFY(previewSection != nullptr);
    QVERIFY(materialsSection != nullptr);
    for (rme::ui::CollapsibleSection* section : {slotsSection, texturesSection, texture2Section, previewSection,
                                                 materialsSection}) {
        QVERIFY(section->isExpanded());
    }

    auto* slotsHeader = slotsSection->findChild<QToolButton*>();
    QVERIFY(slotsHeader != nullptr);
    slotsHeader->click();
    QVERIFY(!slotsSection->isExpanded());
    QVERIFY(texturesSection->isExpanded());
    QVERIFY(texture2Section->isExpanded());
    QVERIFY(previewSection->isExpanded());
    QVERIFY(materialsSection->isExpanded());
    slotsHeader->click();
    QVERIFY(slotsSection->isExpanded());
}

void TextureEditorTest::undoRefreshesDecodedCache() {
    rme::Model model = makeMainModel();
    const auto asset = rme::createTextureAsset("unittextures/team.tga", makePatternImage(8, 8, 128), "tga");
    QVERIFY(asset.ok());
    model.textures.push_back(*asset);
    model.texture1 = asset->name;

    GuiFixture f(std::move(model));
    f.showAndActivate();
    rme::ui::TexturePanel* panel = texturePanelOf(f.window());
    QVERIFY(panel != nullptr);
    auto* invertButton = panel->findChild<QPushButton*>(QStringLiteral("rmeTeamColorInvert"));
    auto* preview = panel->findChild<rme::ui::TexturePreviewWidget*>(QStringLiteral("rmeTexturePreview"));
    QVERIFY(invertButton != nullptr);
    QVERIFY(preview != nullptr);
    QCOMPARE(preview->image().pixelColor(0, 0).alpha(), 128);

    invertButton->click();
    processEvents();
    QCOMPARE(preview->image().pixelColor(0, 0).alpha(), 127);

    // Uncompressed TGA keeps the exact same encoded size after inversion, so
    // this exercises content-based cache invalidation, not the size check.
    QVERIFY(f.context()->undo());
    processEvents();
    QCOMPARE(preview->image().pixelColor(0, 0).alpha(), 128);
}

void TextureEditorTest::createTextureDialogDefaultsAndRequest() {
    rme::Model model = makeMainModel();
    rme::TextureAsset existing;
    existing.name = "texture_1.png";
    model.textures.push_back(existing);

    rme::ui::CreateTextureDialog dialog(model);
    auto* nameEdit = dialog.findChild<QLineEdit*>(QStringLiteral("rmeCreateTextureName"));
    auto* sizePreset = dialog.findChild<QComboBox*>(QStringLiteral("rmeCreateTextureSizePreset"));
    auto* widthSpin = dialog.findChild<QSpinBox*>(QStringLiteral("rmeCreateTextureWidth"));
    auto* heightSpin = dialog.findChild<QSpinBox*>(QStringLiteral("rmeCreateTextureHeight"));
    auto* formatCombo = dialog.findChild<QComboBox*>(QStringLiteral("rmeCreateTextureFormat"));
    auto* rgbaCheck = dialog.findChild<QCheckBox*>(QStringLiteral("rmeCreateTextureRgba"));
    auto* alphaSpin = dialog.findChild<QSpinBox*>(QStringLiteral("rmeCreateTextureA"));
    auto* assignCombo = dialog.findChild<QComboBox*>(QStringLiteral("rmeCreateTextureAssign"));
    QVERIFY(nameEdit != nullptr);
    QVERIFY(sizePreset != nullptr);
    QVERIFY(widthSpin != nullptr);
    QVERIFY(heightSpin != nullptr);
    QVERIFY(formatCombo != nullptr);
    QVERIFY(rgbaCheck != nullptr);
    QVERIFY(alphaSpin != nullptr);
    QVERIFY(assignCombo != nullptr);

    // First free default name, standard 256x256 preset locked to the preset.
    QCOMPARE(nameEdit->text(), QStringLiteral("texture_2.png"));
    QCOMPARE(widthSpin->value(), 256);
    QCOMPARE(heightSpin->value(), 256);
    QVERIFY(!widthSpin->isEnabled());
    QVERIFY(rgbaCheck->isChecked());

    // Standard size presets and custom size.
    const int preset512 = sizePreset->findData(512);
    QVERIFY(preset512 >= 0);
    sizePreset->setCurrentIndex(preset512);
    QCOMPARE(widthSpin->value(), 512);
    QCOMPARE(heightSpin->value(), 512);
    sizePreset->setCurrentIndex(sizePreset->count() - 1); // Пользовательский
    QVERIFY(widthSpin->isEnabled());
    widthSpin->setValue(320);
    heightSpin->setValue(240);

    // Format switch keeps the file extension consistent.
    const int tgaIndex = formatCombo->findData(QStringLiteral("tga"));
    QVERIFY(tgaIndex >= 0);
    formatCombo->setCurrentIndex(tgaIndex);
    QVERIFY(nameEdit->text().endsWith(QStringLiteral(".tga")));

    // RGB colour model disables and forces alpha.
    alphaSpin->setValue(77);
    rgbaCheck->setChecked(false);
    QVERIFY(!alphaSpin->isEnabled());
    QCOMPARE(alphaSpin->value(), 255);

    assignCombo->setCurrentIndex(assignCombo->findData(2));
    const rme::ui::CreateTextureRequest request = dialog.request();
    QCOMPARE(request.width, 320);
    QCOMPARE(request.height, 240);
    QCOMPARE(request.format, std::string("tga"));
    QVERIFY(!request.rgba);
    QCOMPARE(static_cast<int>(request.a), 255);
    QCOMPARE(request.assignSlot, 2);
}

void TextureEditorTest::texture2GenerationAndUndo() {
    rme::Model model = makeMainModel();
    const rme::TextureImage mainImage = makePatternImage(4, 4, 200);
    const auto mainAsset = rme::makeTextureAsset("unittextures/main.png", mainImage);
    QVERIFY(mainAsset.ok());
    model.textures.push_back(*mainAsset);
    model.texture1 = mainAsset->name;

    GuiFixture f(std::move(model));
    f.showAndActivate();
    rme::ui::TexturePanel* panel = texturePanelOf(f.window());
    QVERIFY(panel != nullptr);

    QTemporaryDir outputDir;
    QVERIFY(outputDir.isValid());
    auto* folderEdit = panel->findChild<QLineEdit*>(QStringLiteral("rmeTexture2Folder"));
    auto* generateButton = panel->findChild<QPushButton*>(QStringLiteral("rmeTexture2Generate"));
    auto* nameEdit = panel->findChild<QLineEdit*>(QStringLiteral("rmeTexture2Name"));
    QVERIFY(folderEdit != nullptr);
    QVERIFY(generateButton != nullptr);
    QVERIFY(nameEdit != nullptr);
    folderEdit->setText(outputDir.path());
    QVERIFY(nameEdit->text().contains(QStringLiteral("_tex2")));

    const size_t before = f.context()->document().model().textures.size();
    generateButton->click();
    processEvents();

    const rme::Model& after = f.context()->document().model();
    QCOMPARE(after.textures.size(), before + 1);
    QVERIFY(!after.texture2.empty());
    QCOMPARE(after.textures.back().name, after.texture2);
    const auto decoded = rme::decodeTextureAsset(after.textures.back());
    QVERIFY(decoded.ok());
    QCOMPARE(decoded->width, 16);
    QCOMPARE(decoded->height, 16);
    for (size_t i = 0; i < decoded->rgba.size(); i += 4) {
        QCOMPARE(static_cast<int>(decoded->rgba[i + 0]), 0);
        QCOMPARE(static_cast<int>(decoded->rgba[i + 1]), 0);
        QCOMPARE(static_cast<int>(decoded->rgba[i + 2]), 0);
        QCOMPARE(static_cast<int>(decoded->rgba[i + 3]), 255);
    }
    // The generated file is written to the configured folder.
    const QString writtenPath = outputDir.filePath(QFileInfo(QString::fromStdString(after.texture2)).fileName());
    QVERIFY(QFileInfo::exists(writtenPath));
    {
        QFile file(writtenPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(!bytes.isEmpty());
        const std::vector<uint8_t> data(bytes.begin(), bytes.end());
        const auto written = rme::decodeTexture(data, writtenPath.toStdString());
        QVERIFY(written.ok());
        QCOMPARE(written->width, 16);
        QCOMPARE(written->height, 16);
    }

    QVERIFY(f.context()->undo());
    processEvents();
    QCOMPARE(f.context()->document().model().textures.size(), before);
    QVERIFY(f.context()->document().model().texture2.empty());
}

void TextureEditorTest::teamColorMaskEditingAndUndo() {
    rme::Model model = makeMainModel();
    const rme::TextureImage original = makePatternImage(4, 4, 255);
    const auto asset = rme::makeTextureAsset("unittextures/main.png", original);
    QVERIFY(asset.ok());
    model.textures.push_back(*asset);
    model.texture1 = asset->name;

    GuiFixture f(std::move(model));
    f.showAndActivate();
    rme::ui::TexturePanel* panel = texturePanelOf(f.window());
    QVERIFY(panel != nullptr);

    auto* warning = panel->findChild<QLabel*>(QStringLiteral("rmeTeamColorWarning"));
    auto* disableButton = panel->findChild<QPushButton*>(QStringLiteral("rmeDisableTeamColor"));
    QVERIFY(warning != nullptr);
    QVERIFY(disableButton != nullptr);
    QVERIFY(warning->isVisible());
    QVERIFY(warning->text().contains(QStringLiteral("Вся поверхность модели может окрашиваться в цвет команды")));
    QVERIFY(disableButton->isEnabled());

    disableButton->click();
    processEvents();
    {
        const rme::Model& after = f.context()->document().model();
        const rme::TextureAsset* edited = rme::findTexture(after, asset->name);
        QVERIFY(edited != nullptr);
        const auto decoded = rme::decodeTextureAsset(*edited);
        QVERIFY(decoded.ok());
        for (size_t i = 0; i < decoded->rgba.size(); i += 4) {
            QCOMPARE(static_cast<int>(decoded->rgba[i + 0]), static_cast<int>(original.rgba[i + 0]));
            QCOMPARE(static_cast<int>(decoded->rgba[i + 1]), static_cast<int>(original.rgba[i + 1]));
            QCOMPARE(static_cast<int>(decoded->rgba[i + 2]), static_cast<int>(original.rgba[i + 2]));
            QCOMPARE(static_cast<int>(decoded->rgba[i + 3]), 0);
        }
    }
    QVERIFY(!warning->isVisible());

    QVERIFY(f.context()->undo());
    processEvents();
    {
        const rme::Model& restored = f.context()->document().model();
        const rme::TextureAsset* edited = rme::findTexture(restored, asset->name);
        QVERIFY(edited != nullptr);
        const auto decoded = rme::decodeTextureAsset(*edited);
        QVERIFY(decoded.ok());
        QCOMPARE(decoded->rgba, original.rgba);
    }
    QVERIFY(warning->isVisible());
}

void TextureEditorTest::previewModesAndZoomControls() {
    rme::Model model = makeMainModel();
    const rme::TextureImage image = makePatternImage(32, 16, 128);
    const auto asset = rme::makeTextureAsset("unittextures/main.png", image);
    QVERIFY(asset.ok());
    model.textures.push_back(*asset);
    model.texture1 = asset->name;

    GuiFixture f(std::move(model));
    f.showAndActivate();
    rme::ui::TexturePanel* panel = texturePanelOf(f.window());
    QVERIFY(panel != nullptr);

    auto* preview = panel->findChild<rme::ui::TexturePreviewWidget*>(QStringLiteral("rmeTexturePreview"));
    auto* modeCombo = panel->findChild<QComboBox*>(QStringLiteral("rmePreviewMode"));
    auto* sourceCombo = panel->findChild<QComboBox*>(QStringLiteral("rmePreviewSource"));
    auto* pixelLabel = panel->findChild<QLabel*>(QStringLiteral("rmeTexturePixelLabel"));
    QVERIFY(preview != nullptr);
    QVERIFY(modeCombo != nullptr);
    QVERIFY(sourceCombo != nullptr);
    QVERIFY(pixelLabel != nullptr);
    QVERIFY(!preview->image().isNull());
    QCOMPARE(preview->image().width(), 32);
    QCOMPARE(preview->image().height(), 16);

    preview->zoomToOriginal();
    QCOMPARE(preview->zoom(), 1.0);
    preview->fitToWindow();
    QVERIFY(preview->zoom() > 0.0);

    for (const int mode : {0, 1, 2, 3, 4, 5, 6}) {
        const int index = modeCombo->findData(mode);
        QVERIFY(index >= 0);
        modeCombo->setCurrentIndex(index);
        processEvents();
        QVERIFY(!preview->image().isNull());
    }
    // Team Color Mask mode shows the alpha mask as grayscale.
    modeCombo->setCurrentIndex(modeCombo->findData(6));
    processEvents();
    const QColor maskPixel = preview->displayedImage().pixelColor(0, 0);
    QCOMPARE(maskPixel.red(), 128);
    QCOMPARE(maskPixel.green(), 128);
    QCOMPARE(maskPixel.blue(), 128);

    // Switching to Texture2 with no assignment clears the preview and reports it.
    sourceCombo->setCurrentIndex(sourceCombo->findData(1));
    processEvents();
    QVERIFY(preview->image().isNull());
}
