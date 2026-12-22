#include "app/MainWindow.h"
#include "app/Theme.h"

#include <QApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QIcon>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QSurfaceFormat>

int main(int argc, char** argv) {
    // High-DPI: Qt 6 scales by default; keep fractional scale factors as-is.
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

    // OpenGL 3.3 core, 24-bit depth, 4x MSAA must be configured before any widget exists.
    QSurfaceFormat format;
    format.setRenderableType(QSurfaceFormat::OpenGL);
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(24);
    format.setSamples(4);
    format.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    QSurfaceFormat::setDefaultFormat(format);

    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("RecoilModelEditor"));
    QCoreApplication::setApplicationName(QStringLiteral("Recoil Model Editor"));
    QCoreApplication::setApplicationVersion(QStringLiteral(RME_VERSION));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("Recoil Model Editor"));
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/app.png")));

    QSettings settings;
    const bool darkTheme = settings.value(QStringLiteral("theme/dark"), true).toBool();
    rme::ui::applyTheme(app, darkTheme);

    // Positional command-line arguments: a .rmodel project or a model file to import.
    QStringList positional;
    const QStringList args = QCoreApplication::arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString& arg = args.at(i);
        if (arg == QStringLiteral("--")) {
            for (int j = i + 1; j < args.size(); ++j) positional << args.at(j);
            break;
        }
        if (arg.startsWith(QLatin1Char('-'))) continue; // skip option flags
        positional << arg;
    }

    rme::ui::MainWindow window;
    window.show();
    if (!positional.isEmpty()) {
        const QString path = positional.first();
        if (!window.openPath(path)) {
            qWarning().noquote() << QStringLiteral("Не удалось открыть файл: %1").arg(path);
        }
    }
    return app.exec();
}
