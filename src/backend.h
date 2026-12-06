#pragma once
#include <QObject>
#include <QEventLoopLocker>
#include <memory>
#include <QProcess>
#include <QVariantList>

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)
    Q_PROPERTY(int unreadOmitted READ unreadOmitted NOTIFY changed)
    Q_PROPERTY(QString body READ body NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool hasAccount READ hasAccount NOTIFY changed)
    Q_PROPERTY(bool retryable READ retryable NOTIFY changed)
    Q_PROPERTY(QVariantMap accountDetails READ accountDetails NOTIFY changed)
    Q_PROPERTY(QVariantList accounts READ accounts NOTIFY accountsChanged)
    Q_PROPERTY(int activeAccount READ activeAccount NOTIFY accountsChanged)
public:
    explicit Backend(QObject *parent = nullptr, const QString &secretTool = QStringLiteral("secret-tool"),
                     const QString &python = QStringLiteral("python3"));
    QVariantList messages() const { return m_messages; }
    int unreadOmitted() const { return m_unreadOmitted; }
    QString body() const { return m_body; }
    QString error() const { return m_error; }
    bool busy() const { return m_process.state() != QProcess::NotRunning || m_secret.state() != QProcess::NotRunning; }
    bool connected() const { return m_connected; }
    bool hasAccount() const { return !m_account.isEmpty(); }
    bool retryable() const { return m_retryable; }
    QVariantMap accountDetails() const;
    QVariantList accounts() const;
    int activeAccount() const { return m_activeAccount; }
    Q_INVOKABLE void restoreAccount();
    Q_INVOKABLE void selectAccount(int index);
    Q_INVOKABLE void connectAccount(const QString &user, const QString &password, const QString &imap, int imapPort, const QString &smtp, int smtpPort);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void reconnect();
    void networkOffline();
    void networkAvailable();
    Q_INVOKABLE void read(const QString &uid);
    Q_INVOKABLE void deleteMessage(const QString &uid);
    Q_INVOKABLE void markAllRead();
    Q_INVOKABLE void send(const QString &to, const QString &subject, const QString &body);
signals:
    void changed();
    void messagesChanged();
    void accountsChanged();
    void sent();
    void accountStored();
    void messageRead();
private:
    void run(const QString &action, const QVariantMap &extra = {});
    void storeAccount();
    void secretFailure();
    void runPendingReconnect();
    void rememberAccount();
    QProcess m_process, m_secret;
    std::unique_ptr<QEventLoopLocker> m_mailLock, m_secretLock;
    QString m_secretTool, m_python;
    QVariantMap m_account;
    QVariantList m_messages, m_accounts;
    int m_activeAccount = -1;
    bool m_storeWritable = true;
    QString m_body, m_error, m_action, m_secretAction, m_readUid;
    int m_unreadOmitted = 0;
    bool m_connected = false, m_saveAfterLogin = false;
    bool m_retryable = false, m_pendingReconnect = false, m_preserveOperationError = false, m_networkDown = false;
};
