#include "backend.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QUrl>
#include <QStandardPaths>

namespace {
bool validAccount(const QVariantMap &account) {
    const int imapPort = account.value("imapPort").toInt(), smtpPort = account.value("smtpPort").toInt();
    return !account.value("username").toString().isEmpty() && !account.value("password").toString().isEmpty()
        && !account.value("imapHost").toString().isEmpty() && !account.value("smtpHost").toString().isEmpty()
        && imapPort >= 1 && imapPort <= 65535 && smtpPort >= 1 && smtpPort <= 65535;
}
bool sameAccount(const QVariantMap &a, const QVariantMap &b) {
    return a.value("username").toString().compare(b.value("username").toString(), Qt::CaseInsensitive) == 0
        && a.value("imapHost").toString().compare(b.value("imapHost").toString(), Qt::CaseInsensitive) == 0
        && a.value("imapPort").toInt() == b.value("imapPort").toInt();
}
}


Backend::Backend(QObject *parent, const QString &secretTool, const QString &python)
    : QObject(parent), m_secretTool(secretTool), m_python(python) {
    resetFolders();
    m_mailWatchdog.setParent(this); m_mailWatchdog.setObjectName("mailWatchdog");
    m_secretWatchdog.setParent(this); m_secretWatchdog.setObjectName("secretWatchdog");
    m_mailWatchdog.setSingleShot(true); m_secretWatchdog.setSingleShot(true);
    m_mailWatchdog.setInterval(180000); m_secretWatchdog.setInterval(60000);
    connect(&m_mailWatchdog, &QTimer::timeout, this, [this] {
        if (m_process.state() != QProcess::NotRunning) { m_mailTimedOut = true; m_process.kill(); }
    });
    connect(&m_secretWatchdog, &QTimer::timeout, this, [this] {
        if (m_secret.state() != QProcess::NotRunning) { m_secretTimedOut = true; m_secret.kill(); }
    });
    connect(&m_process, &QProcess::started, &m_mailWatchdog, qOverload<>(&QTimer::start));
    connect(&m_secret, &QProcess::started, &m_secretWatchdog, qOverload<>(&QTimer::start));
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_error = tr("Could not start Python 3"); m_connected = false;
            m_pendingReconnect = false; m_mailLock.reset(); emit changed();
        }
    });
    connect(&m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this](int code, QProcess::ExitStatus status) {
        m_mailWatchdog.stop();
        const auto document = QJsonDocument::fromJson(m_process.readAllStandardOutput());
        const auto result = document.object().toVariantMap();
        const QString diagnostic = QString::fromUtf8(m_process.readAllStandardError()).trimmed().left(2048);
        if (status != QProcess::NormalExit || code != 0 || !result.value("ok").toBool()) {
            const bool authenticationError = result.value("authentication_error").toBool();
            const bool connectionError = (result.value("connection_error").toBool() && !authenticationError) || status != QProcess::NormalExit;
            const bool mutation = m_action == "delete" || m_action == "mark_all_read";
            if (m_action == "send" || mutation) m_preserveOperationError = true;
            if (m_mailTimedOut || !m_preserveOperationError || m_action != "inbox")
                m_error = m_mailTimedOut ? tr("Mail operation timed out. Its result may be unknown.") : result.value("error", tr("Mail operation failed")).toString();
            if (!m_mailTimedOut && !document.isObject() && !diagnostic.isEmpty())
                m_error = tr("Mail operation failed") + QStringLiteral(": ") + diagnostic;
            m_mailTimedOut = false;
            if (m_action == "inbox" || connectionError) m_connected = false;
            m_retryable = connectionError;
            // A failed login must not discard the pending account/active selection.
            if (mutation) { m_pendingReconnect = true; emit mailStateChanged(); }
        } else {
            if (!m_preserveOperationError || m_action == "send") m_error.clear();
            if (m_action == "inbox" || m_action == "search") {
                m_messages = result.value("messages").toList();
                m_unreadOmitted = qMax(0, result.value("unreadOmitted").toInt());
                m_messagesMissing = qMax(0, result.value("messagesMissing").toInt());
                m_searchOmitted = qMax(0, result.value("searchOmitted").toInt());
                m_searchIncomplete = result.value("searchIncomplete").toBool();
                // Publish the query before the messages, so observers of
                // messagesChanged already see the completed search.
                if (m_action == "search") {
                    const QString query = result.value("search").toString();
                    if (query != m_searchQuery) m_searchQuery = query;
                }
                emit messagesChanged();
                if (m_action == "search") emit searchChanged();
                const bool fellBack = updateFolders(result.value("folders").toList());
                if (fellBack) {
                    const QString unavailable = result.value("folderUnavailable").toString();
                    if (!unavailable.isEmpty()) {
                        m_error = tr("Folder %1 is unavailable. Showing Inbox.").arg(unavailable);
                        m_preserveOperationError = true;
                    }
                    QTimer::singleShot(0, this, &Backend::refresh);
                }
                m_connected = !m_networkDown; m_retryable = m_networkDown;
                if (m_saveAfterLogin) { m_saveAfterLogin = false; rememberAccount(); storeAccount(); }
            } else if (m_action == "read") {
                m_messageDetails = result;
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
            else if (m_action == "send") {
                m_preserveOperationError = false;
                const QStringList rejected = result.value("rejectedRecipients").toStringList();
                if (!rejected.isEmpty())
                    m_error = tr("Message sent to some recipients. Rejected: %1").arg(rejected.join(", "));
                const QString copyError = result.value("sentCopyError").toString();
                if (result.contains("sentCopySaved") && !result.value("sentCopySaved").toBool() && !copyError.isEmpty()) {
                    if (!m_error.isEmpty()) m_error += QLatin1Char('\n');
                    m_error += tr("Message sent, but a copy was not saved in Sent.");
                    m_error += QLatin1Char(' ') + copyError;
                }
                m_preserveOperationError = !m_error.isEmpty();
                emit sent();
            }
            else if (m_action == "move" || m_action == "delete") {
                for (int i = 0; i < m_messages.size(); ++i) {
                    const auto message = m_messages.at(i).toMap();
                    if (message.value("uid").toString() == m_operationUid) {
                        m_messages.removeAt(i);
                        break;
                    }
                }
                if (m_readUid == m_operationUid) { m_body.clear(); m_messageDetails.clear(); }
                if (m_action == "delete") m_preserveOperationError = false;
                emit messagesChanged();
                emit mailStateChanged();
            }
            else if (m_action == "flag") {
                for (int i = 0; i < m_messages.size(); ++i) {
                    auto message = m_messages.at(i).toMap();
                    if (message.value("uid").toString() != m_operationUid) continue;
                    if (result.value("flag").toString() == "seen")
                        message.insert("unread", !result.value("value").toBool());
                    else
                        message.insert("flagged", result.value("value").toBool());
                    m_messages[i] = message;
                    break;
                }
                emit messagesChanged();
                emit mailStateChanged();
            }
            else if (m_action == "attachment") {
                emit attachmentSaved(result.value("path").toString());
            }
            else if (m_action == "mark_all_read") {
                m_preserveOperationError = false;
                m_pendingReconnect = true;
                emit mailStateChanged();
            }
        }
        emit changed();
        QTimer::singleShot(0, this, &Backend::runPendingReconnect);
        m_mailLock.reset();
    });
    connect(&m_secret, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            if (m_secretAction == "lookup") m_storeWritable = false;
            if (m_secretAction == "replace") m_storeWritable = false;
            m_secretLock.reset();
            secretFailure();
        }
    });
    connect(&m_secret, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this](int code, QProcess::ExitStatus status) {
        m_secretWatchdog.stop();
        const QByteArray output = m_secret.readAllStandardOutput();
        const QByteArray error = m_secret.readAllStandardError();
        const bool ok = status == QProcess::NormalExit && code == 0 && !m_secretTimedOut;
        if (m_secretAction == "lookup") {
            if (ok) {
                const auto doc = QJsonDocument::fromJson(output);
                const QVariantMap saved = doc.object().toVariantMap();
                QVariantList loaded;
                int active = 0;
                bool valid = doc.isObject();
                bool legacy = !saved.contains("version");
                if (legacy) loaded.append(saved);
                else {
                    valid = valid && saved.value("version").toInt() == 2;
                    loaded = saved.value("accounts").toList();
                    active = saved.value("active").toInt();
                }
                valid = valid && !loaded.isEmpty() && loaded.size() <= 16 && active >= 0 && active < loaded.size();
                for (const auto &entry : loaded) valid = valid && validAccount(entry.toMap());
                if (!valid) {
                    m_storeWritable = false;
                    m_corruptKeyring = true;
                    m_error = tr("Saved account is invalid. Connect the account again.");
                } else {
                    m_storeWritable = true;
                    m_corruptKeyring = false;
                    m_accounts = loaded;
                    m_activeAccount = active;
                    m_account = m_accounts.at(active).toMap();
                    emit accountsChanged();
                    // Migrate the original single-account format after a successful login.
                    m_saveAfterLogin = legacy;
                    refresh();
                }
            } else if (!error.isEmpty() || status != QProcess::NormalExit) {
                m_storeWritable = false;
                secretFailure();
            } else {
                m_storeWritable = true;
                m_corruptKeyring = false;
            }
        } else if (!ok) {
            if (m_secretAction == "replace") m_storeWritable = false;
            secretFailure();
        } else if (m_secretAction == "remove") {
            finishAccountRemoval();
        } else {
            if (m_secretAction == "replace") { m_corruptKeyring = false; m_error.clear(); }
            // Switching to an already saved account rewrites only the active
            // index; the widget monitor cares about the account list, so it
            // must not restart for that.
            if (m_lastStoreChanged) { m_lastStoreChanged = false; emit accountStored(); }
        }
        if (m_secretTimedOut) {
            m_error = tr("Keyring operation timed out. Its result may be unknown.");
            m_secretTimedOut = false;
        }
        emit changed();
        QTimer::singleShot(0, this, &Backend::runPendingReconnect);
        m_secretLock.reset();
    });
}
Backend::~Backend() {
    m_mailWatchdog.stop(); m_secretWatchdog.stop();
    for (QProcess *process : {&m_process, &m_secret}) {
        process->disconnect(this);
        if (process->state() == QProcess::NotRunning) continue;
        process->terminate();
        if (!process->waitForFinished(500)) { process->kill(); process->waitForFinished(1000); }
    }
}
QVariantMap Backend::accountDetails() const {
    QVariantMap details = m_account;
    details.remove("password");
    return details;
}
QString Backend::downloadDir() const {
    const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    return downloads.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::HomeLocation) : downloads;
}
void Backend::restoreAccount() {
    if (busy() || !m_account.isEmpty()) return;
    m_secretAction = "lookup";
    m_secret.start(m_secretTool, {"lookup", "application", "omamail", "profile", "default"});
    emit changed();
}
void Backend::rememberAccount() {
    int found = -1;
    for (int i = 0; i < m_accounts.size(); ++i)
        if (sameAccount(m_accounts.at(i).toMap(), m_account)) { found = i; break; }
    if (found < 0 && m_accounts.size() < 16) { m_accounts.append(m_account); found = m_accounts.size() - 1; m_lastStoreChanged = true; }
    else if (found >= 0 && m_accounts.at(found) != m_account) { m_accounts[found] = m_account; m_lastStoreChanged = true; }
    m_activeAccount = found;
    emit accountsChanged();
}
void Backend::replaceCorruptKeyring() {
    if (busy() || !m_corruptKeyring || m_activeAccount < 0 || m_accounts.isEmpty()) return;
    m_storeWritable = true;
    m_lastStoreChanged = true;
    storeAccount();
    m_secretAction = "replace";
    emit changed();
}
void Backend::removeAccount(int index) {
    if (busy() || index < 0 || index >= m_accounts.size()) return;
    m_secretAction = "remove";
    if (!m_storeWritable) { secretFailure(); return; }
    QVariantList remaining = m_accounts;
    remaining.removeAt(index);
    const int active = remaining.isEmpty() ? -1 : (m_activeAccount == index ? 0 :
                       (m_activeAccount > index ? m_activeAccount - 1 : qMax(0, m_activeAccount)));
    m_removingAccount = index;
    m_secretLock = std::make_unique<QEventLoopLocker>();
    if (remaining.isEmpty()) {
        m_secret.start(m_secretTool, {"clear", "application", "omamail", "profile", "default"});
    } else {
        m_secret.start(m_secretTool, {"store", "--label=OmaMail account", "application", "omamail", "profile", "default"});
        const QVariantMap profile{{"version", 2}, {"active", active}, {"accounts", remaining}};
        m_secret.write(QJsonDocument(QJsonObject::fromVariantMap(profile)).toJson(QJsonDocument::Compact));
        m_secret.closeWriteChannel();
    }
    emit changed();
}
void Backend::finishAccountRemoval() {
    const int index = m_removingAccount;
    m_removingAccount = -1;
    if (index < 0 || index >= m_accounts.size()) return;
    const bool wasActive = index == m_activeAccount;
    m_accounts.removeAt(index);
    if (m_accounts.isEmpty()) m_activeAccount = -1;
    else if (wasActive) m_activeAccount = 0;
    else if (m_activeAccount > index) --m_activeAccount;
    if (wasActive) {
        m_account = m_activeAccount < 0 ? QVariantMap{} : m_accounts.at(m_activeAccount).toMap();
        m_connected = false; m_retryable = false; m_pendingReconnect = false; m_saveAfterLogin = false;
        m_preserveOperationError = false; m_error.clear(); m_messages.clear(); m_body.clear(); m_messageDetails.clear();
        m_unreadOmitted = 0;
        if (!m_searchQuery.isEmpty()) { m_searchQuery.clear(); emit searchChanged(); }
        resetFolders(); emit messagesChanged();
        if (hasAccount()) m_pendingReconnect = true;
    }
    emit accountsChanged();
    emit mailStateChanged();
}
QVariantList Backend::accounts() const {
    QVariantList publicAccounts;
    for (const auto &entry : m_accounts)
        publicAccounts.append(QVariantMap{{"address", entry.toMap().value("username")}});
    return publicAccounts;
}
void Backend::storeAccount() {
    m_secretAction = "store";
    if (!m_storeWritable || m_activeAccount < 0) { secretFailure(); return; }
    m_secretLock = std::make_unique<QEventLoopLocker>();
    m_secret.start(m_secretTool, {"store", "--label=OmaMail account", "application", "omamail", "profile", "default"});
    const QVariantMap profile{{"version", 2}, {"active", m_activeAccount}, {"accounts", m_accounts}};
    m_secret.write(QJsonDocument(QJsonObject::fromVariantMap(profile)).toJson(QJsonDocument::Compact));
    m_secret.closeWriteChannel();
}
void Backend::secretFailure() {
    m_error = m_secretAction == "remove" ? tr("Could not remove the account from the system keyring.") : (m_secretAction == "store" || m_secretAction == "replace")
        ? tr("Could not save the account in the system keyring. It will not be remembered.")
        : tr("Could not access the system keyring. Connect the account again.");
    emit changed();
}
void Backend::selectFolder(const QString &name) {
    if (busy() || m_account.isEmpty() || !m_connected || name.isEmpty() || name == m_folder) return;
    bool known = false;
    QString label, special;
    for (const auto &entry : m_folders) {
        const QVariantMap folder = entry.toMap();
        if (folder.value("name").toString() == name) {
            known = true; label = folder.value("label").toString(); special = folder.value("special").toString();
            break;
        }
    }
    if (!known) return;
    m_folder = name; m_folderLabel = label; m_folderSpecial = special;
    m_messages.clear(); m_unreadOmitted = 0; m_body.clear(); m_error.clear(); m_messageDetails.clear();
    m_messagesMissing = 0; m_searchOmitted = 0; m_searchIncomplete = false;
    m_preserveOperationError = false;
    if (!m_searchQuery.isEmpty()) { m_searchQuery.clear(); emit searchChanged(); }
    emit folderChanged();
    emit messagesChanged();
    run("inbox", {{"folder", m_folder}});
}
void Backend::resetFolders() {
    m_folder = QStringLiteral("INBOX");
    m_folderLabel = tr("Inbox");
    m_folderSpecial = QStringLiteral("inbox");
    m_folders = QVariantList{QVariantMap{{"name", "INBOX"}, {"label", tr("Inbox")}, {"special", "inbox"}}};
    emit foldersChanged();
    emit folderChanged();
}
// Takes the server's folder list; true means the current folder is gone and
// the inbox has to be read again.
bool Backend::updateFolders(const QVariantList &folders) {
    if (folders.isEmpty()) return false;
    QVariantList cleaned;
    bool hasInbox = false;
    for (const auto &entry : folders) {
        const QVariantMap folder = entry.toMap();
        const QString name = folder.value("name").toString();
        if (name.isEmpty()) continue;
        if (name.compare("INBOX", Qt::CaseInsensitive) == 0) hasInbox = true;
        cleaned.append(QVariantMap{{"name", name},
                                   {"label", folder.value("label").toString().isEmpty() ? name : folder.value("label").toString()},
                                   {"special", folder.value("special").toString()}});
    }
    if (cleaned.isEmpty()) return false;
    if (!hasInbox) cleaned.prepend(QVariantMap{{"name", "INBOX"}, {"label", tr("Inbox")}, {"special", "inbox"}});
    if (cleaned != m_folders) { m_folders = cleaned; emit foldersChanged(); }
    bool found = false;
    QString label, special;
    for (const auto &entry : m_folders) {
        const QVariantMap folder = entry.toMap();
        if (folder.value("name").toString() == m_folder) {
            label = folder.value("label").toString(); special = folder.value("special").toString(); found = true;
            break;
        }
    }
    const bool fellBack = !found;
    if (fellBack) {
        m_folder = QStringLiteral("INBOX"); label = tr("Inbox"); special = QStringLiteral("inbox");
    }
    if (label != m_folderLabel || special != m_folderSpecial || fellBack) {
        m_folderLabel = label; m_folderSpecial = special;
        emit folderChanged();
    }
    return fellBack;
}
void Backend::selectAccount(int index) {
    if (busy() || index < 0 || index >= m_accounts.size() || index == m_activeAccount) return;
    m_activeAccount = index;
    m_account = m_accounts.at(index).toMap();
    m_connected = false; m_retryable = false; m_pendingReconnect = false; m_preserveOperationError = false;
    m_messages.clear(); m_unreadOmitted = 0; m_body.clear(); m_error.clear(); m_messageDetails.clear();
    m_messagesMissing = 0; m_searchOmitted = 0; m_searchIncomplete = false;
    if (!m_searchQuery.isEmpty()) { m_searchQuery.clear(); emit searchChanged(); }
    resetFolders();
    m_saveAfterLogin = true;
    emit accountsChanged();
    emit messagesChanged();
    refresh();
}
void Backend::connectAccount(const QString &user, const QString &password, const QString &imap, int imapPort, const QString &smtp, int smtpPort,
                             const QString &from, const QString &smtpSecurity) {
    if (busy()) return;
    const QString username = user.trimmed(), imapHost = imap.trimmed(), smtpHost = smtp.trimmed();
    const QString sender = from.trimmed(), security = smtpSecurity.trimmed().toLower();
    const auto hasControl = [](const QString &s) {
        for (QChar c : s) if (c.category() == QChar::Other_Control) return true;
        return false;
    };
    QVariantMap candidate{{"username", username}, {"password", password}, {"imapHost", imapHost},
                          {"imapPort", imapPort}, {"smtpHost", smtpHost}, {"smtpPort", smtpPort}};
    // The IMAP login may differ from the email address mails are sent from,
    // and an explicit mode overrides the port-based SSL/STARTTLS guess.
    if (!sender.isEmpty()) candidate.insert("from", sender);
    if (!security.isEmpty()) candidate.insert("smtpSecurity", security);
    if (!validAccount(candidate) || hasControl(user) || hasControl(imap) || hasControl(smtp) || hasControl(password) || hasControl(from)
        || (!sender.isEmpty() && !sender.contains(QLatin1Char('@')))
        || (!security.isEmpty() && security != "ssl" && security != "starttls")) {
        m_error = tr("Invalid account details."); emit changed(); return;
    }
    if (m_accounts.size() >= 16) {
        bool exists = false;
        for (const auto &entry : m_accounts) if (sameAccount(entry.toMap(), candidate)) exists = true;
        if (!exists) { m_error = tr("A maximum of 16 accounts can be saved."); emit changed(); return; }
    }
    m_activeAccount = -1;
    emit accountsChanged();
    m_connected = false; m_retryable = false; m_pendingReconnect = false; m_preserveOperationError = false; m_messages.clear(); m_unreadOmitted = 0; m_body.clear(); m_messageDetails.clear();
    m_messagesMissing = 0; m_searchOmitted = 0; m_searchIncomplete = false;
    if (!m_searchQuery.isEmpty()) { m_searchQuery.clear(); emit searchChanged(); }
    resetFolders();
    emit messagesChanged();
    m_account = candidate;
    m_saveAfterLogin = true;
    refresh();
}
void Backend::refresh() {
    if (!m_searchQuery.isEmpty()) run("search", {{"query", m_searchQuery}, {"folder", m_folder}});
    else run("inbox", {{"folder", m_folder}});
}
void Backend::search(const QString &query) {
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) { clearSearch(); return; }
    if (busy() || !m_connected) return;
    if (trimmed.size() > 500) {
        m_preserveOperationError = false;
        m_error = tr("Search is limited to 500 characters."); emit changed(); return;
    }
    run("search", {{"query", trimmed}, {"folder", m_folder}});
}
void Backend::clearSearch() {
    if (m_searchQuery.isEmpty()) return;
    m_searchQuery.clear();
    emit searchChanged();
    if (m_connected) refresh();
}
void Backend::moveMessage(const QString &uid, const QString &target) {
    if (busy() || !m_connected || uid.isEmpty() || target.isEmpty()) return;
    run("move", {{"uid", uid}, {"target", target}, {"folder", m_folder}});
}
void Backend::setFlag(const QString &uid, const QString &flag, bool value) {
    if (busy() || !m_connected || uid.isEmpty()) return;
    run("flag", {{"uid", uid}, {"flag", flag}, {"value", value}, {"folder", m_folder}});
}
void Backend::saveAttachment(const QString &uid, int index, const QString &url) {
    if (busy() || !m_connected) return;
    const QString path = QUrl(url).toLocalFile();
    if (path.isEmpty()) {
        m_error = tr("Could not save the attachment.");
        emit changed();
        return;
    }
    run("attachment", {{"uid", uid}, {"index", index}, {"path", path}, {"folder", m_folder}});
}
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
void Backend::read(const QString &uid) {
    if (busy() || m_account.isEmpty()) return;
    m_body.clear(); m_messageDetails.clear(); emit changed();
    run("read", {{"uid", uid}, {"folder", m_folder}});
}
void Backend::deleteMessage(const QString &uid, bool expectedPermanent) { run("delete", {{"uid", uid}, {"folder", m_folder}, {"expectedPermanent", expectedPermanent}}); }
void Backend::markAllRead() { run("mark_all_read", {{"folder", m_folder}}); }
void Backend::send(const QVariantMap &message) {
    if (busy() || m_account.isEmpty()) return;
    QVariantMap request = message;
    QVariantList paths;
    for (const auto &entry : message.value("attachments").toList()) {
        const QString path = QUrl(entry.toString()).toLocalFile();
        if (path.isEmpty()) {
            m_preserveOperationError = false;
            m_error = tr("Attachments must be local files.");
            emit changed();
            return;
        }
        paths.append(path);
    }
    request.insert("attachments", paths);
    run("send", request);
}
void Backend::clearMessage() {
    if (m_body.isEmpty() && m_messageDetails.isEmpty()) return;
    m_body.clear();
    m_messageDetails.clear();
    emit changed();
}

QString Backend::fileUrl(const QString &path) const {
    return QUrl::fromLocalFile(path).toString();
}

void Backend::run(const QString &action, const QVariantMap &extra) {
    if (busy() || m_account.isEmpty()) return;
    QFile script(":/mail.py");
    if (!script.open(QIODevice::ReadOnly)) { m_error = tr("Mail helper is missing"); emit changed(); return; }
    QVariantMap request = m_account;
    for (auto it = extra.cbegin(); it != extra.cend(); ++it) request.insert(it.key(), it.value());
    request.insert("action", action); m_action = action;
    if (action == "read") m_readUid = extra.value("uid").toString();
    if (action == "read" || action == "move" || action == "delete" || action == "flag") m_operationUid = extra.value("uid").toString();
    if (action != "inbox") m_preserveOperationError = false;
    if (!m_preserveOperationError) m_error.clear();
    if (action == "send" || action == "delete" || action == "mark_all_read")
        m_mailLock = std::make_unique<QEventLoopLocker>();
    m_process.start(m_python, {"-c", QString::fromUtf8(script.readAll())});
    m_process.write(QJsonDocument(QJsonObject::fromVariantMap(request)).toJson(QJsonDocument::Compact));
    m_process.closeWriteChannel(); emit changed();
}
