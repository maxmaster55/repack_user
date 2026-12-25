#include "backend.h"

#include <QJsonDocument>
#include <QJsonObject>

Backend::Backend(QObject *parent) : QObject(parent)
{
    connect(&m_process, &QProcess::stateChanged, this, &Backend::runningChanged);
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &Backend::readOutput);
    connect(&m_process, &QProcess::readyReadStandardError, this, &Backend::readErrors);
    connect(&m_process, &QProcess::finished, this, &Backend::onFinished);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            emit failed(tr("Could not start repack_user: %1").arg(m_process.errorString()));
    });
}

Backend::~Backend()
{
    disconnect(&m_process, nullptr, this, nullptr);
    cancel();
    m_process.waitForFinished(3000);
}

void Backend::start(const QStringList &arguments)
{
    if (running())
        return;
    m_lastError.clear();
    m_cancelled = false;
    m_process.start(qEnvironmentVariable("REPACK_USER_BACKEND", "repack_user"), arguments);
}

void Backend::cancel()
{
    m_cancelled = true;
    m_process.terminate();
}

void Backend::readOutput()
{
    while (m_process.canReadLine()) {
        const QByteArray line = m_process.readLine().trimmed();
        const QJsonDocument json = QJsonDocument::fromJson(line);
        if (json.isObject())
            emit event(json.object().toVariantMap());
        else if (!line.isEmpty())
            emit log(QString::fromUtf8(line));
    }
}

void Backend::readErrors()
{
    const QStringList lines =
        QString::fromUtf8(m_process.readAllStandardError()).split(u'\n', Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        m_lastError = line;
        emit log(line);
    }
}

void Backend::onFinished(int code, QProcess::ExitStatus status)
{
    readOutput();
    if (m_cancelled)
        emit failed(tr("Cancelled"));
    else if (status == QProcess::NormalExit && code == 0)
        emit finished();
    else
        emit failed(m_lastError.isEmpty() ? tr("repack_user stopped unexpectedly")
                                          : m_lastError.remove(QStringLiteral("error: ")));
}
