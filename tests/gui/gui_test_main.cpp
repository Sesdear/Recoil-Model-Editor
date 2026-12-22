#include "gui_tests.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QTest>

int main(int argc, char** argv) {
    QTemporaryDir tempDir;
    if (tempDir.isValid()) {
        const QString config = tempDir.filePath(QStringLiteral("config"));
        const QString data = tempDir.filePath(QStringLiteral("data"));
        const QString cache = tempDir.filePath(QStringLiteral("cache"));
        QDir().mkpath(config);
        QDir().mkpath(data);
        QDir().mkpath(cache);
        qputenv("XDG_CONFIG_HOME", config.toLocal8Bit());
        qputenv("XDG_DATA_HOME", data.toLocal8Bit());
        qputenv("XDG_CACHE_HOME", cache.toLocal8Bit());
    }
    QStandardPaths::setTestModeEnabled(true);

    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("RecoilModelEditorGuiTests"));
    QCoreApplication::setApplicationName(QStringLiteral("Recoil Model Editor GUI Tests"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    int failures = 0;
    {
        ToolSyncTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        ViewportInteractionTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        SelectionPivotTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        InputHandlerAuditTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        FeatureIntegrationTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        RotationSnapTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        FpsNavigationTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        ModelImportUiTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        TextureEditorTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        ScriptingUiTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        InterfaceImprovementsTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    {
        TextureLayoutTest test;
        failures += QTest::qExec(&test, argc, argv);
    }
    return failures == 0 ? 0 : 1;
}
