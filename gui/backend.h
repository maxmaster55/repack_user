#pragma once

#include <QObject>
#include <QProcess>
#include <QUrl>
#include <QVariantMap>
#include <qqmlintegration.h>

// Runs the repack_user command and turns its JSON lines into signals.
class Backend : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)

public:
    explicit Backend(QObject *parent = nullptr);
    ~Backend() override;

    bool running() const { return m_process.state() != QProcess::NotRunning; }

    Q_INVOKABLE void start(const QStringList &arguments);
    Q_INVOKABLE void cancel();

signals:
    void runningChanged();
    void event(const QVariantMap &data);
    void log(const QString &line);
    void finished();
    void failed(const QString &message);

private:
    void readOutput();
    void readErrors();
    void onFinished(int code, QProcess::ExitStatus status);

    QProcess m_process;
    QString m_lastError;
    bool m_cancelled = false;
};

// Conversions between QML URLs and file paths.
class Paths : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    using QObject::QObject;
    Q_INVOKABLE static QString fromUrl(const QUrl &url) { return url.toLocalFile(); }
    Q_INVOKABLE static QUrl toUrl(const QString &path) { return QUrl::fromLocalFile(path); }
};
