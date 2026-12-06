#include "backend.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

Backend::Backend(QObject *parent) : QObject(parent) {
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) { m_error = tr("Could not start Python 3"); emit changed(); }
    });
    connect(&m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this](int code, QProcess::ExitStatus status) {
        const auto result = QJsonDocument::fromJson(m_process.readAllStandardOutput()).object().toVariantMap();
        if (status != QProcess::NormalExit || code != 0 || !result.value("ok").toBool()) {
            m_error = result.value("error", tr("Mail operation failed")).toString();
        } else {
            m_error.clear();
            if (m_action == "inbox") { m_messages = result.value("messages").toList(); m_connected = true; }
            else if (m_action == "read") m_body = result.value("body").toString();
            else if (m_action == "send") emit sent();
        }
        emit changed();
    });
}
void Backend::connectAccount(const QString &user, const QString &password, const QString &imap, int imapPort, const QString &smtp, int smtpPort) {
    if (busy()) return;
    m_connected = false; m_messages.clear(); m_body.clear();
    m_account = {{"username", user}, {"password", password}, {"imapHost", imap}, {"imapPort", imapPort}, {"smtpHost", smtp}, {"smtpPort", smtpPort}};
    refresh();
}
void Backend::refresh() { run("inbox"); }
void Backend::read(const QString &uid) { m_body.clear(); run("read", {{"uid", uid}}); }
void Backend::send(const QString &to, const QString &subject, const QString &body) { run("send", {{"to", to}, {"subject", subject}, {"body", body}}); }
void Backend::run(const QString &action, const QVariantMap &extra) {
    if (busy() || m_account.isEmpty()) return;
    QFile script(":/mail.py");
    if (!script.open(QIODevice::ReadOnly)) { m_error = tr("Mail helper is missing"); emit changed(); return; }
    QVariantMap request = m_account;
    for (auto it = extra.cbegin(); it != extra.cend(); ++it) request.insert(it.key(), it.value());
    request.insert("action", action); m_action = action; m_error.clear();
    m_process.start("python3", {"-c", QString::fromUtf8(script.readAll())});
    m_process.write(QJsonDocument(QJsonObject::fromVariantMap(request)).toJson(QJsonDocument::Compact));
    m_process.closeWriteChannel(); emit changed();
}
