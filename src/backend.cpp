#include "backend.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

Backend::Backend(QObject *parent, const QString &secretTool, const QString &python)
    : QObject(parent), m_secretTool(secretTool), m_python(python) {
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_error = tr("Could not start Python 3"); m_connected = false;
            m_pendingReconnect = false; emit changed();
        }
    });
    connect(&m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this](int code, QProcess::ExitStatus status) {
        const auto result = QJsonDocument::fromJson(m_process.readAllStandardOutput()).object().toVariantMap();
        if (status != QProcess::NormalExit || code != 0 || !result.value("ok").toBool()) {
            const bool connectionError = result.value("connection_error").toBool() || status != QProcess::NormalExit;
            if (m_action == "send") m_sendFailed = true;
            if (!m_sendFailed || m_action == "send")
                m_error = result.value("error", tr("Mail operation failed")).toString();
            if (m_action == "inbox" || connectionError) m_connected = false;
            m_retryable = connectionError;
            if (!connectionError) m_saveAfterLogin = false;
        } else {
            if (!m_sendFailed || m_action == "send") m_error.clear();
            if (m_action == "inbox") {
                m_messages = result.value("messages").toList();
                m_unreadOmitted = qMax(0, result.value("unreadOmitted").toInt());
                emit messagesChanged();
                m_connected = !m_networkDown; m_retryable = m_networkDown;
                if (m_saveAfterLogin) { m_saveAfterLogin = false; storeAccount(); }
            } else if (m_action == "read") {
                m_body = result.value("body").toString();
                for (auto &entry : m_messages) {
                    auto message = entry.toMap();
                    if (message.value("uid").toString() == m_readUid) {
                        message.insert("unread", false);
                        entry = message;
                        break;
                    }
                }
                emit messagesChanged();
                emit messageRead();
            }
            else if (m_action == "send") { m_sendFailed = false; emit sent(); }
        }
        emit changed();
        QTimer::singleShot(0, this, &Backend::runPendingReconnect);
    });
    connect(&m_secret, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) secretFailure();
    });
    connect(&m_secret, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this](int code, QProcess::ExitStatus status) {
        const QByteArray output = m_secret.readAllStandardOutput();
        const QByteArray error = m_secret.readAllStandardError();
        const bool ok = status == QProcess::NormalExit && code == 0;
        if (m_secretAction == "lookup") {
            if (ok) {
                const auto doc = QJsonDocument::fromJson(output);
                const QVariantMap saved = doc.object().toVariantMap();
                const int imapPort = saved.value("imapPort").toInt(), smtpPort = saved.value("smtpPort").toInt();
                if (!doc.isObject() || saved.value("username").toString().isEmpty() || saved.value("password").toString().isEmpty()
                    || saved.value("imapHost").toString().isEmpty() || saved.value("smtpHost").toString().isEmpty()
                    || imapPort < 1 || imapPort > 65535 || smtpPort < 1 || smtpPort > 65535) {
                    m_error = tr("Saved account is invalid. Connect the account again.");
                } else {
                    m_account = saved;
                    // A restored account is already stored; only new logins replace it.
                    m_saveAfterLogin = false;
                    refresh();
                }
            } else if (!error.isEmpty() || status != QProcess::NormalExit) {
                secretFailure();
            }
        } else if (!ok) {
            secretFailure();
        } else {
            emit accountStored();
        }
        emit changed();
        QTimer::singleShot(0, this, &Backend::runPendingReconnect);
    });
}
QVariantMap Backend::accountDetails() const {
    QVariantMap details = m_account;
    details.remove("password");
    return details;
}
void Backend::restoreAccount() {
    if (busy() || !m_account.isEmpty()) return;
    m_secretAction = "lookup";
    m_secret.start(m_secretTool, {"lookup", "application", "omamail", "profile", "default"});
    emit changed();
}
void Backend::storeAccount() {
    m_secretAction = "store";
    m_secret.start(m_secretTool, {"store", "--label=OmaMail account", "application", "omamail", "profile", "default"});
    m_secret.write(QJsonDocument(QJsonObject::fromVariantMap(m_account)).toJson(QJsonDocument::Compact));
    m_secret.closeWriteChannel();
}
void Backend::secretFailure() {
    m_error = m_secretAction == "store"
        ? tr("Could not save the account in the system keyring. It will not be remembered.")
        : tr("Could not access the system keyring. Connect the account again.");
    emit changed();
}
void Backend::connectAccount(const QString &user, const QString &password, const QString &imap, int imapPort, const QString &smtp, int smtpPort) {
    if (busy()) return;
    m_connected = false; m_retryable = false; m_pendingReconnect = false; m_sendFailed = false; m_messages.clear(); m_unreadOmitted = 0; m_body.clear();
    emit messagesChanged();
    m_account = {{"username", user}, {"password", password}, {"imapHost", imap}, {"imapPort", imapPort}, {"smtpHost", smtp}, {"smtpPort", smtpPort}};
    m_saveAfterLogin = true;
    refresh();
}
void Backend::refresh() { run("inbox"); }
void Backend::reconnect() { m_networkDown = false; refresh(); }
void Backend::networkOffline() {
    if (!hasAccount()) return;
    m_networkDown = true;
    m_connected = false;
    m_retryable = true;
    emit changed();
}
void Backend::networkAvailable() {
    m_networkDown = false;
    if (!hasAccount()) return;
    m_pendingReconnect = true;
    runPendingReconnect();
}
void Backend::runPendingReconnect() {
    if (!m_pendingReconnect || busy() || !hasAccount()) return;
    m_pendingReconnect = false;
    refresh();
}
void Backend::read(const QString &uid) { m_body.clear(); run("read", {{"uid", uid}}); }
void Backend::send(const QString &to, const QString &subject, const QString &body) { run("send", {{"to", to}, {"subject", subject}, {"body", body}}); }
void Backend::run(const QString &action, const QVariantMap &extra) {
    if (busy() || m_account.isEmpty()) return;
    QFile script(":/mail.py");
    if (!script.open(QIODevice::ReadOnly)) { m_error = tr("Mail helper is missing"); emit changed(); return; }
    QVariantMap request = m_account;
    for (auto it = extra.cbegin(); it != extra.cend(); ++it) request.insert(it.key(), it.value());
    request.insert("action", action); m_action = action;
    if (action == "read") m_readUid = extra.value("uid").toString();
    if (action == "send") m_sendFailed = false;
    if (!m_sendFailed) m_error.clear();
    m_process.start(m_python, {"-c", QString::fromUtf8(script.readAll())});
    m_process.write(QJsonDocument(QJsonObject::fromVariantMap(request)).toJson(QJsonDocument::Compact));
    m_process.closeWriteChannel(); emit changed();
}
