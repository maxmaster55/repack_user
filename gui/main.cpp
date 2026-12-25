#include <QDir>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickStyle>

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("repack_user");
    QGuiApplication::setDesktopFileName("repack_user");
    QQuickStyle::setStyle("Basic");

    // An optional folder argument is opened straight away.
    const QStringList args = app.arguments();
    const QString folder = args.size() > 1 ? QDir(args[1]).absolutePath() : QString();

    QQmlApplicationEngine engine;
    engine.setInitialProperties({{"initialFolder", folder}});
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("RepackUser", "Main");
    return app.exec();
}
