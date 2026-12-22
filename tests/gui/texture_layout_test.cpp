#include "gui_tests.h"

#include "gui_test_support.h"

#include "app/CollapsibleSection.h"
#include "app/EditorContext.h"
#include "app/TexturePanel.h"
#include "app/TexturePreviewWidget.h"
#include "app/TextureSlotEditor.h"
#include "app/Theme.h"
#include "app/UvPreviewWidget.h"
#include "core/Model.h"
#include "materials/Texture.h"

#include <QApplication>
#include <QDockWidget>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest/QTest>

#include <cstdint>
#include <vector>

using namespace gui_test;

namespace {

const char* const kSectionNames[] = {
    "rmeSectionTextureSlots", "rmeSectionTextures", "rmeSectionTexture2",
    "rmeSectionPreview",      "rmeSectionTeamColor", "rmeSectionMaterials",
};

const char* const kSectionKeys[] = {
    "textures/sections/slots",    "textures/sections/list",     "textures/sections/texture2",
    "textures/sections/preview",  "textures/sections/teamColor", "textures/sections/materials",
};

const char* const kProbeKey = "texturesTest/sections/persistProbe";

/// Flushes posted layout requests and pending events so geometry checks see
/// the settled state after a resize or a section toggle.
void settle() {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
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

void assignUvCoordinates(rme::Model& model) {
    for (rme::Piece& piece : model.pieces) {
        const size_t count = piece.mesh.vertices.size();
        for (size_t i = 0; i < count; ++i) {
            piece.mesh.vertices[i].uv = rme::Vec2((i % 2) ? 1.0f : 0.0f, (i / 2) ? 1.0f : 0.0f);
        }
    }
}

/// Layout state is persisted by MainWindow/WorkspaceManager on destruction;
/// earlier test classes in the same process can leave a restored dock layout
/// behind, so each fixture starts from the default layout.
void clearLayoutSettings() {
    QSettings settings;
    const QStringList keys = settings.allKeys();
    for (const QString& key : keys) {
        if (key.startsWith(QStringLiteral("window/")) || key.startsWith(QStringLiteral("workspace/")) ||
            key == QStringLiteral("window") || key == QStringLiteral("workspace")) {
            settings.remove(key);
        }
    }
    settings.sync();
}

rme::ui::TexturePanel* texturePanelOf(rme::ui::MainWindow* window, QDockWidget** dockOut = nullptr) {
    auto* dock = window->findChild<QDockWidget*>(QStringLiteral("rmeDockTexture"));
    if (dock) {
        dock->show();
        dock->raise();
    }
    settle();
    if (dockOut) *dockOut = dock;
    return window->findChild<rme::ui::TexturePanel*>();
}

QScrollArea* textureScrollOf(rme::ui::MainWindow* window, QWidget* panel) {
    const QList<QScrollArea*> areas = window->findChildren<QScrollArea*>(QStringLiteral("rmePanelScroll"));
    for (QScrollArea* area : areas) {
        if (area->widget() == panel) return area;
    }
    return nullptr;
}

rme::ui::CollapsibleSection* sectionOf(rme::ui::TexturePanel* panel, const char* name) {
    return panel->findChild<rme::ui::CollapsibleSection*>(QString::fromLatin1(name));
}

QToolButton* headerOf(rme::ui::CollapsibleSection* section) {
    return section->findChild<QToolButton*>(QStringLiteral("rmeCollapsibleSectionHeader"));
}

int topIn(QWidget* widget, QWidget* ancestor) {
    return widget->mapTo(ancestor, QPoint(0, 0)).y();
}

int rightIn(QWidget* widget, QWidget* ancestor) {
    return widget->mapTo(ancestor, QPoint(widget->width(), 0)).x();
}

} // namespace

void TextureLayoutTest::initTestCase() {
    rme::ui::applyTheme(*qApp, true);
    clearLayoutSettings();
}

void TextureLayoutTest::cleanup() {
    // Never let a collapsed section (or the persistence probe) leak into the
    // next test method or into another test class of this process.
    QSettings settings;
    settings.remove(QString::fromLatin1(kProbeKey));
    for (const char* key : kSectionKeys) settings.setValue(QString::fromLatin1(key), true);
    settings.sync();
}

void TextureLayoutTest::cleanupTestCase() {
    qApp->setStyleSheet(QString());
    QSettings settings;
    settings.remove(QString::fromLatin1(kProbeKey));
    for (const char* key : kSectionKeys) settings.setValue(QString::fromLatin1(key), true);
    settings.sync();
}

void TextureLayoutTest::collapsibleSectionsHideContentAndPersist() {
    clearLayoutSettings();
    GuiFixture f(makeMainModel());
    f.showAndActivate();
    f.window()->resize(1400, 900);
    settle();
    rme::ui::TexturePanel* panel = texturePanelOf(f.window());
    QVERIFY(panel != nullptr);

    std::vector<rme::ui::CollapsibleSection*> sections;
    for (int i = 0; i < 6; ++i) {
        auto* section = sectionOf(panel, kSectionNames[i]);
        QVERIFY2(section != nullptr, kSectionNames[i]);
        sections.push_back(section);
        QVERIFY2(section->isExpanded(), kSectionNames[i]);
        QCOMPARE(section->settingsKey(), QString::fromLatin1(kSectionKeys[i]));
        QToolButton* header = headerOf(section);
        QVERIFY2(header != nullptr, kSectionNames[i]);
        QVERIFY2(header->height() >= 22 && header->height() <= 32,
                 qPrintable(QStringLiteral("%1 header height %2").arg(QString::fromLatin1(kSectionNames[i]))
                                .arg(header->height())));
        QVERIFY2(section->contentWidget()->isVisible(), kSectionNames[i]);
    }

    // Collapsing a section hides its content and gives the freed space back to
    // the following sections instead of leaving a gap.
    rme::ui::CollapsibleSection* slotsSection = sections[0];
    rme::ui::CollapsibleSection* texturesSection = sections[1];
    QToolButton* slotsHeader = headerOf(slotsSection);
    const int slotsHeightBefore = slotsSection->height();
    const int texturesTopBefore = topIn(texturesSection, panel);

    slotsHeader->click();
    settle();
    QVERIFY(!slotsSection->isExpanded());
    QVERIFY(!slotsSection->contentWidget()->isVisible());
    QVERIFY2(slotsSection->height() <= headerOf(slotsSection)->height() + 4,
             qPrintable(QStringLiteral("collapsed section height %1, header %2")
                            .arg(slotsSection->height())
                            .arg(headerOf(slotsSection)->height())));
    const int shrink = slotsHeightBefore - slotsSection->height();
    QVERIFY(shrink > 0);
    const int expectedTexturesTop = texturesTopBefore - shrink;
    QVERIFY2(qAbs(topIn(texturesSection, panel) - expectedTexturesTop) <= 4,
             qPrintable(QStringLiteral("next section top %1, expected %2")
                            .arg(topIn(texturesSection, panel))
                            .arg(expectedTexturesTop)));
    const int gap = topIn(texturesSection, panel) - (topIn(slotsSection, panel) + slotsSection->height());
    QVERIFY2(gap >= 0 && gap <= 8, qPrintable(QStringLiteral("gap %1").arg(gap)));

    slotsHeader->click();
    settle();
    QVERIFY(slotsSection->isExpanded());
    QVERIFY(slotsSection->contentWidget()->isVisible());
    QVERIFY2(qAbs(slotsSection->height() - slotsHeightBefore) <= 4,
             qPrintable(QStringLiteral("restored height %1, was %2").arg(slotsSection->height()).arg(slotsHeightBefore)));
    QVERIFY2(qAbs(topIn(texturesSection, panel) - texturesTopBefore) <= 4, "next section did not move back");

    // The preview section absorbs the remaining vertical space, so collapsing
    // it must pull the sections below it up by exactly the lost height.
    rme::ui::CollapsibleSection* preview = sections[3];
    rme::ui::CollapsibleSection* teamColor = sections[4];
    rme::ui::CollapsibleSection* materials = sections[5];
    const int previewHeightBefore = preview->height();
    const int teamTopBefore = topIn(teamColor, panel);
    const int materialsTopBefore = topIn(materials, panel);
    QToolButton* previewHeader = headerOf(preview);

    previewHeader->click();
    settle();
    QVERIFY(!preview->isExpanded());
    QVERIFY(!preview->contentWidget()->isVisible());
    QVERIFY2(preview->height() <= headerOf(preview)->height() + 4,
             qPrintable(QStringLiteral("collapsed preview height %1").arg(preview->height())));
    const int previewShrink = previewHeightBefore - preview->height();
    QVERIFY(previewShrink > 0);
    QVERIFY2(qAbs(topIn(teamColor, panel) - (teamTopBefore - previewShrink)) <= 4, "team color did not move up");
    QVERIFY2(qAbs(topIn(materials, panel) - (materialsTopBefore - previewShrink)) <= 4, "materials did not move up");

    previewHeader->click();
    settle();
    QVERIFY(preview->isExpanded());
    QVERIFY2(qAbs(preview->height() - previewHeightBefore) <= 4, "preview height did not come back");
    QVERIFY2(qAbs(topIn(teamColor, panel) - teamTopBefore) <= 4, "team color did not move back");

    // Persistence: a stored collapsed state is applied on the next instance.
    {
        QSettings settings;
        settings.remove(QString::fromLatin1(kProbeKey));
        settings.sync();
    }
    {
        rme::ui::CollapsibleSection probe(QStringLiteral("Probe"));
        probe.setSettingsKey(QString::fromLatin1(kProbeKey));
        probe.setExpanded(false);
        QSettings settings;
        settings.sync();
        QVERIFY(settings.contains(QString::fromLatin1(kProbeKey)));
        QCOMPARE(settings.value(QString::fromLatin1(kProbeKey)).toBool(), false);
    }
    {
        rme::ui::CollapsibleSection probe(QStringLiteral("Probe"));
        probe.setSettingsKey(QString::fromLatin1(kProbeKey));
        QVERIFY(!probe.isExpanded());
        probe.show();
        settle();
        QVERIFY(!probe.contentWidget()->isVisible());
    }
    {
        QSettings settings;
        settings.remove(QString::fromLatin1(kProbeKey));
        settings.sync();
    }
}

void TextureLayoutTest::panelFitsWidthsAndAdaptiveColumns() {
    clearLayoutSettings();
    rme::Model model = makeMainModel();
    assignUvCoordinates(model);
    const auto texture1 = rme::makeTextureAsset("unittextures/main.png", makePatternImage(32, 24, 255));
    QVERIFY(texture1.ok());
    const auto texture2 = rme::makeTextureAsset("unittextures/tex2.png", makePatternImage(16, 16, 128));
    QVERIFY(texture2.ok());
    model.textures.push_back(*texture1);
    model.textures.push_back(*texture2);
    model.texture1 = texture1->name;
    model.texture2 = texture2->name;
    QVERIFY(!model.materials.empty());
    model.materials[0].name = "main";
    model.materials[0].colorTexture = texture1->name;
    model.materials[0].otherTexture = texture2->name;

    GuiFixture f(std::move(model));
    f.showAndActivate();
    f.window()->resize(1500, 1000);
    settle();
    QDockWidget* dock = nullptr;
    rme::ui::TexturePanel* panel = texturePanelOf(f.window(), &dock);
    QVERIFY(panel != nullptr);
    QVERIFY(dock != nullptr);

    QScrollArea* scroll = textureScrollOf(f.window(), panel);
    QVERIFY(scroll != nullptr);
    auto* tree = panel->findChild<QTreeWidget*>(QStringLiteral("rmeTextureTree"));
    auto* previewTabs = panel->findChild<QTabWidget*>(QStringLiteral("rmeTexturePreviewTabs"));
    auto* materialList = panel->findChild<QListWidget*>();
    auto* texture1Editor = panel->findChild<rme::ui::TextureSlotEditor*>(QStringLiteral("rmeTexture1Editor"));
    auto* texture2Editor = panel->findChild<rme::ui::TextureSlotEditor*>(QStringLiteral("rmeTexture2Editor"));
    QVERIFY(tree != nullptr);
    QVERIFY(previewTabs != nullptr);
    QVERIFY(materialList != nullptr);
    QVERIFY(texture1Editor != nullptr);
    QVERIFY(texture2Editor != nullptr);
    QVERIFY(tree->topLevelItemCount() >= 2);
    QVERIFY(materialList->count() >= 1);
    QCOMPARE(previewTabs->count(), 3);

    QPushButton* const keyButtons[] = {
        panel->findChild<QPushButton*>(QStringLiteral("rmeSwapTextureSlots")),
        panel->findChild<QPushButton*>(QStringLiteral("rmePreviewFit")),
        panel->findChild<QPushButton*>(QStringLiteral("rmeTextureCreate")),
        panel->findChild<QPushButton*>(QStringLiteral("rmeTexture2Generate")),
        panel->findChild<QPushButton*>(QStringLiteral("rmeTeamColorInvert")),
    };
    for (QPushButton* button : keyButtons) QVERIFY(button != nullptr);

    for (const int width : {300, 400, 500, 700, 900}) {
        f.window()->resizeDocks({dock}, {width}, Qt::Horizontal);
        settle();
        const QByteArray context = QByteArray::number(width);

        QVERIFY2(scroll->horizontalScrollBar()->maximum() == 0, context.constData());
        QVERIFY2(panel->width() <= scroll->viewport()->width() + 1, context.constData());
        QVERIFY2(panel->minimumSizeHint().width() <= 288,
                 qPrintable(QStringLiteral("width %1: minimumSizeHint %2")
                                .arg(width)
                                .arg(panel->minimumSizeHint().width())));
        QVERIFY2(tree->horizontalScrollBar()->maximum() == 0, context.constData());
        QVERIFY2(materialList->horizontalScrollBar()->maximum() == 0, context.constData());
        QVERIFY2(texture1Editor->minimumSizeHint().width() <= 264,
                 qPrintable(QStringLiteral("width %1: texture1 editor minHint %2")
                                .arg(width)
                                .arg(texture1Editor->minimumSizeHint().width())));
        QVERIFY2(texture2Editor->minimumSizeHint().width() <= 264,
                 qPrintable(QStringLiteral("width %1: texture2 editor minHint %2")
                                .arg(width)
                                .arg(texture2Editor->minimumSizeHint().width())));

        const QList<QWidget*> keyWidgets = {tree, previewTabs, materialList, texture1Editor, texture2Editor};
        for (QWidget* widget : keyWidgets) {
            QVERIFY2(widget->isVisible(), context.constData());
            QVERIFY2(rightIn(widget, panel) <= panel->width() + 1,
                     qPrintable(QStringLiteral("width %1: widget %2 right edge %3 > panel %4")
                                    .arg(width)
                                    .arg(QString::fromLatin1(widget->metaObject()->className()))
                                    .arg(rightIn(widget, panel))
                                    .arg(panel->width())));
        }
        for (QPushButton* button : keyButtons) {
            QVERIFY2(button->height() <= button->sizeHint().height() + 2,
                     qPrintable(QStringLiteral("width %1: button %2 height %3 > hint %4")
                                    .arg(width)
                                    .arg(button->objectName())
                                    .arg(button->height())
                                    .arg(button->sizeHint().height())));
        }

        QTreeWidgetItem* item = tree->topLevelItem(0);
        QVERIFY(item != nullptr);
        for (int column = 1; column <= 5; ++column) {
            QVERIFY2(!item->text(column).isEmpty(),
                     qPrintable(QStringLiteral("width %1: column %2 text lost").arg(width).arg(column)));
        }
        QVERIFY(!item->icon(0).isNull());

        if (width >= 700) {
            for (int column = 0; column < 6; ++column) {
                QVERIFY2(!tree->isColumnHidden(column),
                         qPrintable(QStringLiteral("width %1: column %2 unexpectedly hidden").arg(width).arg(column)));
            }
        } else if (width == 300) {
            int hidden = 0;
            for (int column = 1; column <= 4; ++column) {
                if (tree->isColumnHidden(column)) ++hidden;
            }
            QVERIFY2(hidden >= 1, "no secondary column hidden at 300 px");
            QVERIFY(!tree->isColumnHidden(0));
            QVERIFY(!tree->isColumnHidden(5));
        }

        if (width == 300) {
            QTabBar* bar = previewTabs->tabBar();
            QVERIFY(bar->tabRect(bar->count() - 1).right() <= bar->width());
            QVERIFY2(bar->sizeHint().width() <= previewTabs->width(),
                     qPrintable(QStringLiteral("tab bar hint %1 > tab widget %2")
                                    .arg(bar->sizeHint().width())
                                    .arg(previewTabs->width())));
            for (QToolButton* button : bar->findChildren<QToolButton*>()) {
                QVERIFY2(!button->isVisible(), "tab scroll button is visible at 300 px");
            }
            for (int index = 0; index < previewTabs->count(); ++index) {
                previewTabs->setCurrentIndex(index);
                settle();
                QCOMPARE(previewTabs->currentIndex(), index);
                QVERIFY(previewTabs->widget(index)->isVisible());
            }
            previewTabs->setCurrentIndex(0);
            settle();
        }
    }
}

void TextureLayoutTest::previewExpandsAndShowsAtlas() {
    {
        clearLayoutSettings();
        rme::Model model = makeMainModel();
        assignUvCoordinates(model);
        const auto asset = rme::makeTextureAsset("unittextures/main.png", makePatternImage(64, 64, 255));
        QVERIFY(asset.ok());
        model.textures.push_back(*asset);
        model.texture1 = asset->name;
        QVERIFY(!model.materials.empty());
        model.materials[0].colorTexture = asset->name;

        GuiFixture f(std::move(model));
        f.showAndActivate();
        f.window()->resize(1400, 1000);
        settle();
        QDockWidget* dock = nullptr;
        rme::ui::TexturePanel* panel = texturePanelOf(f.window(), &dock);
        QVERIFY(panel != nullptr);
        QVERIFY(dock != nullptr);
        f.window()->resizeDocks({dock}, {500}, Qt::Horizontal);
        settle();

        rme::ui::CollapsibleSection* previewSection = sectionOf(panel, "rmeSectionPreview");
        QVERIFY(previewSection != nullptr);
        for (const char* name : kSectionNames) {
            rme::ui::CollapsibleSection* section = sectionOf(panel, name);
            QVERIFY(section != nullptr);
            section->setExpanded(section == previewSection);
        }
        settle();
        QVERIFY(previewSection->isExpanded());

        auto* texturePreview = panel->findChild<rme::ui::TexturePreviewWidget*>(QStringLiteral("rmeTexturePreview"));
        auto* previewTabs = panel->findChild<QTabWidget*>(QStringLiteral("rmeTexturePreviewTabs"));
        QVERIFY(texturePreview != nullptr);
        QVERIFY(previewTabs != nullptr);

        f.window()->resize(1400, 750);
        settle();
        const int previewHeightSmall = previewSection->height();
        const int imageHeightSmall = texturePreview->height();

        f.window()->resize(1400, 1000);
        settle();
        const int previewHeightLarge = previewSection->height();
        const int imageHeightLarge = texturePreview->height();
        QVERIFY2(previewHeightLarge > previewHeightSmall,
                 qPrintable(QStringLiteral("preview %1 -> %2").arg(previewHeightSmall).arg(previewHeightLarge)));
        QVERIFY2(imageHeightLarge > imageHeightSmall,
                 qPrintable(QStringLiteral("image %1 -> %2").arg(imageHeightSmall).arg(imageHeightLarge)));

        // Preview is the only expanded section and carries stretch 1: it must
        // occupy everything left by the collapsed sections below it.
        const int previewTop = topIn(previewSection, panel);
        QVERIFY2(panel->height() - (previewTop + previewSection->height()) <= 110,
                 qPrintable(QStringLiteral("space below preview %1")
                                .arg(panel->height() - (previewTop + previewSection->height()))));

        QVERIFY(!texturePreview->image().isNull());
        QCOMPARE(texturePreview->sizePolicy().verticalPolicy(), QSizePolicy::Expanding);
        QVERIFY(texturePreview->maximumHeight() > 1000);

        previewTabs->setCurrentIndex(1);
        settle();
        QWidget* uvPage = previewTabs->widget(1);
        auto* uvPreview = panel->findChild<rme::ui::UvPreviewWidget*>(QStringLiteral("rmeUvPreview"));
        auto* uvFit = panel->findChild<QPushButton*>(QStringLiteral("rmeUvFit"));
        QVERIFY(uvPage != nullptr);
        QVERIFY(uvPreview != nullptr);
        QVERIFY(uvFit != nullptr);
        QVERIFY(uvPreview->isVisible());
        QVERIFY(uvFit->isVisible());
        QCOMPARE(uvPreview->sizePolicy().horizontalPolicy(), QSizePolicy::Expanding);
        QCOMPARE(uvPreview->sizePolicy().verticalPolicy(), QSizePolicy::Expanding);
        QVERIFY(uvPreview->maximumHeight() > 1000);
        QVERIFY2(uvPreview->height() >= 200, qPrintable(QStringLiteral("uv height %1").arg(uvPreview->height())));
        const int uvBottom = uvPreview->mapTo(uvPage, QPoint(0, uvPreview->height())).y();
        QVERIFY2(uvPage->height() - uvBottom <= 8,
                 qPrintable(QStringLiteral("uv bottom gap %1").arg(uvPage->height() - uvBottom)));
        const int uvTop = uvPreview->mapTo(uvPage, QPoint(0, 0)).y();
        QVERIFY2(uvTop <= 70, qPrintable(QStringLiteral("uv top %1").arg(uvTop)));

        uvPreview->fitToView();
        QVERIFY(uvPreview->isFitMode());
        QCOMPARE(uvPreview->zoom(), 1.0);
        uvFit->click();
        settle();
        QVERIFY(uvPreview->isFitMode());
        QCOMPARE(uvPreview->zoom(), 1.0);

        previewTabs->setCurrentIndex(2);
        settle();
        auto* atlasPreview = panel->findChild<rme::ui::TexturePreviewWidget*>(QStringLiteral("rmeAtlasPreview"));
        auto* atlasStatus = panel->findChild<QLabel*>(QStringLiteral("rmeAtlasStatus"));
        QVERIFY(atlasPreview != nullptr);
        QVERIFY(atlasStatus != nullptr);
        QVERIFY(atlasPreview->isVisible());
        QCOMPARE(atlasPreview->sizePolicy().verticalPolicy(), QSizePolicy::Expanding);
        QVERIFY(atlasPreview->height() >= 100);
        QCOMPARE(atlasStatus->text(), QStringLiteral("Атлас ещё не создан."));
        QVERIFY(atlasPreview->image().isNull());

        for (const char* name : kSectionNames) sectionOf(panel, name)->setExpanded(true);
        settle();
    }

    {
        clearLayoutSettings();
        rme::Model model = makeMainModel();
        assignUvCoordinates(model);
        const auto atlasAsset = rme::makeTextureAsset("unittextures/atlas.png", makePatternImage(64, 32, 255));
        QVERIFY(atlasAsset.ok());
        model.textures.push_back(*atlasAsset);
        model.texture1 = atlasAsset->name;
        QVERIFY(!model.materials.empty());
        model.materials[0].name = "atlas";
        model.materials[0].colorTexture = atlasAsset->name;

        GuiFixture f(std::move(model));
        f.showAndActivate();
        f.window()->resize(1400, 1000);
        settle();
        QDockWidget* dock = nullptr;
        rme::ui::TexturePanel* panel = texturePanelOf(f.window(), &dock);
        QVERIFY(panel != nullptr);
        QVERIFY(dock != nullptr);
        f.window()->resizeDocks({dock}, {500}, Qt::Horizontal);
        settle();

        auto* previewTabs = panel->findChild<QTabWidget*>(QStringLiteral("rmeTexturePreviewTabs"));
        QVERIFY(previewTabs != nullptr);
        previewTabs->setCurrentIndex(2);
        settle();

        auto* atlasPreview = panel->findChild<rme::ui::TexturePreviewWidget*>(QStringLiteral("rmeAtlasPreview"));
        auto* atlasStatus = panel->findChild<QLabel*>(QStringLiteral("rmeAtlasStatus"));
        QVERIFY(atlasPreview != nullptr);
        QVERIFY(atlasStatus != nullptr);
        QVERIFY(atlasPreview->isVisible());
        QVERIFY(!atlasPreview->image().isNull());
        QVERIFY2(atlasStatus->text().contains(QStringLiteral("atlas")), qPrintable(atlasStatus->text()));
        QVERIFY2(atlasStatus->text().contains(QStringLiteral("64")), qPrintable(atlasStatus->text()));
        QVERIFY2(atlasStatus->text().contains(QStringLiteral("32")), qPrintable(atlasStatus->text()));
    }
}
