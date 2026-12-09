#pragma once
#include <QObject>
#include <QEventLoopLocker>
#include <memory>
#include <QProcess>
#include <QTimer>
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
    Q_PROPERTY(bool corruptKeyring READ corruptKeyring NOTIFY changed)
    Q_PROPERTY(QVariantMap accountDetails READ accountDetails NOTIFY changed)
    Q_PROPERTY(QVariantList accounts READ accounts NOTIFY accountsChanged)
    Q_PROPERTY(int activeAccount READ activeAccount NOTIFY accountsChanged)
    Q_PROPERTY(QVariantList folders READ folders NOTIFY foldersChanged)
    Q_PROPERTY(QString folder READ folder NOTIFY folderChanged)
    Q_PROPERTY(QString folderLabel READ folderLabel NOTIFY folderChanged)
    Q_PROPERTY(QString folderSpecial READ folderSpecial NOTIFY folderChanged)
    Q_PROPERTY(QVariantMap messageDetails READ messageDetails NOTIFY changed)
    Q_PROPERTY(QString searchQuery READ searchQuery NOTIFY searchChanged)
    Q_PROPERTY(int messagesMissing READ messagesMissing NOTIFY changed)
    Q_PROPERTY(int searchOmitted READ searchOmitted NOTIFY changed)
    Q_PROPERTY(bool searchIncomplete READ searchIncomplete NOTIFY changed)
    Q_PROPERTY(QString downloadDir READ downloadDir CONSTANT)
public:
    explicit Backend(QObject *parent = nullptr, const QString &secretTool = QStringLiteral("secret-tool"),
                     const QString &python = QStringLiteral("python3"));
    ~Backend() override;
    QVariantList messages() const { return m_messages; }
    int unreadOmitted() const { return m_unreadOmitted; }
    QString body() const { return m_body; }
    QString error() const { return m_error; }
    bool busy() const { return m_process.state() != QProcess::NotRunning || m_secret.state() != QProcess::NotRunning; }
    bool connected() const { return m_connected; }
    bool hasAccount() const { return !m_account.isEmpty(); }
    bool retryable() const { return m_retryable; }
    bool corruptKeyring() const { return m_corruptKeyring; }
    QVariantMap accountDetails() const;
    QVariantList accounts() const;
    int activeAccount() const { return m_activeAccount; }
    QVariantList folders() const { return m_folders; }
    QString folder() const { return m_folder; }
    QString folderLabel() const { return m_folderLabel; }
    QString folderSpecial() const { return m_folderSpecial; }
    QVariantMap messageDetails() const { return m_messageDetails; }
    QString searchQuery() const { return m_searchQuery; }
    int messagesMissing() const { return m_messagesMissing; }
    int searchOmitted() const { return m_searchOmitted; }
    bool searchIncomplete() const { return m_searchIncomplete; }
    QString downloadDir() const;
    Q_INVOKABLE void restoreAccount();
    Q_INVOKABLE void selectAccount(int index);
    Q_INVOKABLE void removeAccount(int index);
    Q_INVOKABLE void replaceCorruptKeyring();
    Q_INVOKABLE void selectFolder(const QString &name);
    Q_INVOKABLE void search(const QString &query);
    Q_INVOKABLE void clearSearch();
    Q_INVOKABLE void moveMessage(const QString &uid, const QString &target);
    Q_INVOKABLE void setFlag(const QString &uid, const QString &flag, bool value);
    Q_INVOKABLE void saveAttachment(const QString &uid, int index, const QString &url);
    Q_INVOKABLE void connectAccount(const QString &user, const QString &password, const QString &imap, int imapPort, const QString &smtp, int smtpPort,
                                    const QString &from = QString(), const QString &smtpSecurity = QString());
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void reconnect();
    void networkOffline();
    void networkAvailable();
    Q_INVOKABLE void read(const QString &uid);
    Q_INVOKABLE void deleteMessage(const QString &uid, bool expectedPermanent = false);
    Q_INVOKABLE void markAllRead();
    Q_INVOKABLE void send(const QVariantMap &message);
    Q_INVOKABLE void clearMessage();
    Q_INVOKABLE QString fileUrl(const QString &path) const;
signals:
    void changed();
    void messagesChanged();
    void mailStateChanged();
    void accountsChanged();
    void foldersChanged();
    void folderChanged();
    void searchChanged();
    void attachmentSaved(const QString &path);
    void sent();
    void accountStored();
    void messageRead();
private:
    void run(const QString &action, const QVariantMap &extra = {});
    void storeAccount();
    void secretFailure();
    void runPendingReconnect();
    void rememberAccount();
    void resetFolders();
    bool updateFolders(const QVariantList &folders);
    void finishAccountRemoval();
    QProcess m_process, m_secret;
    QTimer m_mailWatchdog, m_secretWatchdog;
    bool m_mailTimedOut = false, m_secretTimedOut = false;
    std::unique_ptr<QEventLoopLocker> m_mailLock, m_secretLock;
    QString m_secretTool, m_python;
    QVariantMap m_account;
    QVariantList m_messages, m_accounts, m_folders;
    QVariantMap m_messageDetails;
    int m_activeAccount = -1;
    int m_removingAccount = -1;
    bool m_storeWritable = true;
    bool m_corruptKeyring = false;
    QString m_body, m_error, m_action, m_secretAction, m_readUid, m_operationUid;
    QString m_folder = QStringLiteral("INBOX"), m_folderLabel, m_folderSpecial = QStringLiteral("inbox");
    QString m_searchQuery;
    int m_unreadOmitted = 0, m_messagesMissing = 0, m_searchOmitted = 0;
    bool m_searchIncomplete = false;
    bool m_lastStoreChanged = false;
    bool m_connected = false, m_saveAfterLogin = false;
    bool m_retryable = false, m_pendingReconnect = false, m_preserveOperationError = false, m_networkDown = false;
};
