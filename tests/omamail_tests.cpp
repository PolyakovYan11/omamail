#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QtTest>

#include "backend.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class OmaMailTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void startsDisconnected() {
        Backend backend;
        QVERIFY(!backend.connected());
        QVERIFY(backend.messages().isEmpty());
    }

    void partialResultsArePublishedAtomicallyAndCleared() {
        QTemporaryDir dir;
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        QVERIFY(write(mail, "#!/bin/sh\nrequest=$(cat)\ncase \"$request\" in *'\"action\":\"search\"'*) printf '%s' '{\"ok\":true,\"search\":\"needle\",\"searchIncomplete\":true,\"searchOmitted\":3,\"messages\":[]}';; *) printf '%s' '{\"ok\":true,\"messagesMissing\":2,\"messages\":[]}';; esac\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("user@example.test", "secret", "imap", 993, "smtp", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.property("messagesMissing").toInt(), 2);
        QVERIFY(!backend.property("searchIncomplete").toBool());
        bool observedSearch = false;
        connect(&backend, &Backend::messagesChanged, &backend, [&] {
            if (backend.searchQuery() == "needle") {
                observedSearch = backend.property("searchIncomplete").toBool()
                    && backend.property("searchOmitted").toInt() == 3
                    && backend.property("messagesMissing").toInt() == 0;
            }
        });
        backend.search("needle"); QTRY_VERIFY(!backend.busy());
        QVERIFY(observedSearch);
        backend.clearSearch(); QTRY_VERIFY(!backend.busy());
        QVERIFY(!backend.property("searchIncomplete").toBool());
        QCOMPARE(backend.property("searchOmitted").toInt(), 0);
        QCOMPARE(backend.property("messagesMissing").toInt(), 2);
    }

    void accountIsSavedAndRestored() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\nif [ \"$1\" = store ]; then cat > '" + path + "/secret'; else cat '" + path + "/secret'; fi\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        {
            Backend backend(nullptr, keyring, mail);
            backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
            QTRY_VERIFY(backend.connected());
            QTRY_VERIFY(!backend.busy());
            QVERIFY2(backend.error().isEmpty(), qPrintable(backend.error()));
            QVERIFY(!backend.accountDetails().contains("password"));
            QVERIFY(QFile::exists(dir.path() + "/secret"));
        }
        {
            Backend restored(nullptr, keyring, mail);
            restored.restoreAccount();
            QTRY_VERIFY(restored.connected());
            QTRY_VERIFY(!restored.busy());
            QCOMPARE(restored.accountDetails().value("username").toString(), QString("test@example.test"));
            QVERIFY(!restored.accountDetails().contains("password"));
            QVERIFY2(restored.error().isEmpty(), qPrintable(restored.error()));
        }
    }

    void switchingAccountsDoesNotSignalWidgetRefresh() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\nif [ \"$1\" = store ]; then cat > '" + path + "/secret'; else cat '" + path + "/secret'; fi\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        QSignalSpy stored(&backend, &Backend::accountStored);
        backend.connectAccount("one@example.test", "pw", "imap", 993, "smtp", 465);
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(stored.count(), 1);
        backend.connectAccount("two@example.test", "pw", "imap", 993, "smtp", 465);
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(stored.count(), 2);
        // Switching to an already saved account rewrites only the active index;
        // the bar widget must not restart its monitor for that.
        backend.selectAccount(0);
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(stored.count(), 2);
    }

    void senderAddressAndSmtpSecurityAreStoredAndSent() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\nif [ \"$1\" = store ]; then cat > '" + path + "/secret'; else cat '" + path + "/secret'; fi\n"));
        QVERIFY(write(mail, "#!/bin/sh\nrequest=$(cat)\necho \"$request\" >> '" + path + "/requests'\ncase \"$request\" in *'\"action\":\"send\"'*) printf '%s' '{\"ok\":true,\"sent\":true,\"sentCopySaved\":true}';; *) printf '%s' '{\"ok\":true,\"messages\":[]}';; esac\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("login@example.test", "pw", "imap", 993, "smtp", 465, "sender@example.test", "starttls");
        QTRY_VERIFY(!backend.busy());
        QVERIFY2(backend.error().isEmpty(), qPrintable(backend.error()));
        const auto account = readCatalog(dir.path() + "/secret").value("accounts").toArray()[0].toObject();
        QCOMPARE(account.value("from").toString(), QString("sender@example.test"));
        QCOMPARE(account.value("smtpSecurity").toString(), QString("starttls"));
        backend.send({{"to", "dest@example.test"}, {"subject", "hi"}, {"body", "hello"}});
        QTRY_VERIFY(!backend.busy());
        QFile requests(dir.path() + "/requests");
        QVERIFY(requests.open(QIODevice::ReadOnly));
        QString sentRequest;
        for (const QByteArray &line : requests.readAll().split('\n'))
            if (line.contains("\"action\":\"send\"")) sentRequest = line;
        QVERIFY(sentRequest.contains("\"from\":\"sender@example.test\""));
        QVERIFY(sentRequest.contains("\"smtpSecurity\":\"starttls\""));
        // A sender that is not an email address is rejected before any network.
        backend.connectAccount("login@example.test", "pw", "imap", 993, "smtp", 465, "not-an-email");
        QCOMPARE(backend.error(), QStringLiteral("Invalid account details."));
    }

    void retryKeyringLookupAfterUnlockPreservesExistingAccounts() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        const QJsonObject old{{"username", "old"}, {"password", "secret"}, {"imapHost", "imap"}, {"imapPort", 993}, {"smtpHost", "smtp"}, {"smtpPort", 465}};
        QVERIFY(write(dir.path() + "/secret", QJsonDocument(QJsonObject{{"version", 2}, {"active", 0}, {"accounts", QJsonArray{old}}}).toJson()));
        QVERIFY(write(dir.path() + "/locked", "1"));
        QVERIFY(write(keyring, "#!/bin/sh\nif [ \"$1\" = lookup ]; then if [ -e '" + path + "/locked' ]; then echo locked >&2; exit 1; fi; cat '" + path + "/secret'; else cat > '" + path + "/secret'; fi\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.restoreAccount(); QTRY_VERIFY(!backend.busy());
        QVERIFY(!backend.hasAccount()); QVERIFY(!backend.error().isEmpty());
        QVERIFY(QFile::remove(dir.path() + "/locked"));
        backend.restoreAccount(); QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        backend.connectAccount("new", "secret", "imap", 993, "smtp", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        QCOMPARE(readCatalog(dir.path() + "/secret").value("accounts").toArray().size(), 2);
    }

    void allAccountsCanBeRemovedAndStayRemoved() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncase \"$1\" in store) cat > '" + path + "/secret';; clear) rm -f '" + path + "/secret';; lookup) if [ -f '" + path + "/secret' ]; then cat '" + path + "/secret'; else exit 1; fi;; esac\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        {
            Backend backend(nullptr, keyring, mail);
            backend.connectAccount("one", "secret", "imap", 993, "smtp", 465);
            QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
            backend.removeAccount(0); QTRY_VERIFY(!backend.busy());
            QVERIFY(backend.accounts().isEmpty()); QVERIFY(!backend.hasAccount());
            QVERIFY(!QFile::exists(dir.path() + "/secret"));
        }
        Backend restored(nullptr, keyring, mail);
        restored.restoreAccount(); QTRY_VERIFY(!restored.busy());
        QVERIFY(restored.accounts().isEmpty()); QVERIFY(!restored.hasAccount());
    }

    void failedReplacementDoesNotAuthorizeFutureWrites() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(dir.path() + "/secret", "{broken"));
        QVERIFY(write(keyring, "#!/bin/sh\nif [ \"$1\" = lookup ]; then cat '" + path + "/secret'; else cat > '" + path + "/secret'; fi\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.restoreAccount(); QTRY_VERIFY(!backend.busy());
        backend.connectAccount("one", "secret", "imap", 993, "smtp", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner));
        backend.replaceCorruptKeyring(); QTRY_VERIFY(!backend.busy());
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        backend.connectAccount("two", "secret", "imap", 993, "smtp", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        QFile file(dir.path() + "/secret"); QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("{broken"));
    }

    void corruptKeyringRequiresExplicitReplacement() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(dir.path() + "/secret", "{broken"));
        QVERIFY(write(keyring, "#!/bin/sh\nif [ \"$1\" = lookup ]; then cat '" + path + "/secret'; else cat > '" + path + "/secret'; fi\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.restoreAccount(); QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.property("corruptKeyring").toBool());
        backend.connectAccount("one@example.test", "secret", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        QFile file(dir.path() + "/secret"); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), QByteArray("{broken")); file.close();
        QVERIFY(QMetaObject::invokeMethod(&backend, "replaceCorruptKeyring"));
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(readCatalog(dir.path() + "/secret").value("accounts").toArray().size(), 1);
        QVERIFY(!backend.property("corruptKeyring").toBool());
        QVERIFY(backend.error().isEmpty());
    }

    void accountRemovalIsTransactional() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\nif [ \"$1\" = lookup ]; then cat '" + path + "/secret'; elif [ -e '" + path + "/fail' ]; then cat >/dev/null; exit 1; else cat > '" + path + "/secret'; fi\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("one@example.test", "secret1", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        backend.connectAccount("two@example.test", "secret2", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        QVERIFY(write(dir.path() + "/fail", "1"));
        QVERIFY(QMetaObject::invokeMethod(&backend, "removeAccount", Q_ARG(int, 0)));
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.accounts().size(), 2);
        QCOMPARE(readCatalog(dir.path() + "/secret").value("accounts").toArray().size(), 2);
        QVERIFY(QFile::remove(dir.path() + "/fail"));
        QVERIFY(QMetaObject::invokeMethod(&backend, "removeAccount", Q_ARG(int, 0)));
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.accounts().size(), 1);
        QCOMPARE(backend.activeAccount(), 0);
        const auto profile = readCatalog(dir.path() + "/secret");
        QCOMPARE(profile.value("accounts").toArray().size(), 1);
        QCOMPARE(profile.value("accounts").toArray()[0].toObject().value("username").toString(), QString("two@example.test"));
        QCOMPARE(profile.value("active").toInt(), 0);
    }

    void multipleAccountsAndLegacyMigration() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\nif [ \"$1\" = store ]; then cat > '" + path + "/secret'; else cat '" + path + "/secret'; fi\n"));
        QVERIFY(write(mail, "#!/bin/sh\nrequest=$(cat)\ncase \"$request\" in *bad-password*) printf '%s' '{\"ok\":false,\"error\":\"bad login\"}';; *) printf '%s' '{\"ok\":true,\"messages\":[]}';; esac\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const QJsonObject old{{"username", "first@example.test"}, {"password", "first-secret"}, {"imapHost", "imap.example.test"}, {"imapPort", 993}, {"smtpHost", "smtp.example.test"}, {"smtpPort", 465}};
        QVERIFY(write(dir.path() + "/secret", QJsonDocument(old).toJson(QJsonDocument::Compact)));
        {
            Backend backend(nullptr, keyring, mail);
            backend.restoreAccount();
            QTRY_VERIFY(backend.connected());
            QTRY_VERIFY(!backend.busy());
            QCOMPARE(backend.accounts().size(), 1);
            QCOMPARE(backend.activeAccount(), 0);
            QCOMPARE(readCatalog(dir.path() + "/secret").value("version").toInt(), 2);
            backend.connectAccount("second@example.test", "second-secret", "imap.example.test", 993, "smtp.example.test", 465);
            QTRY_VERIFY(backend.connected());
            QTRY_VERIFY(!backend.busy());
            QCOMPARE(backend.accounts().size(), 2);
            QCOMPARE(backend.activeAccount(), 1);
            QVERIFY(!backend.accounts().first().toMap().contains("password"));
            backend.selectAccount(0);
            QTRY_VERIFY(backend.connected());
            QTRY_VERIFY(!backend.busy());
            QCOMPARE(backend.accountDetails().value("username").toString(), QString("first@example.test"));
            QCOMPARE(readCatalog(dir.path() + "/secret").value("active").toInt(), 0);
            backend.connectAccount("third@example.test", "bad-password", "imap.example.test", 993, "smtp.example.test", 465);
            QTRY_VERIFY(!backend.busy());
            QVERIFY(!backend.connected());
            QCOMPARE(backend.accounts().size(), 2);
            QCOMPARE(readCatalog(dir.path() + "/secret").value("accounts").toArray().size(), 2);
        }
        {
            Backend restored(nullptr, keyring, mail);
            restored.restoreAccount();
            QTRY_VERIFY(restored.connected());
            QTRY_VERIFY(!restored.busy());
            QCOMPARE(restored.accounts().size(), 2);
            QCOMPARE(restored.activeAccount(), 0);
            QCOMPARE(restored.accounts().at(1).toMap().value("address").toString(), QString("second@example.test"));
        }
    }

    void failedLoginCanBeSavedAfterRetry() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat > '" + path + "/secret'\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nif [ -e '" + path + "/fail' ]; then printf '%s' '{\"ok\":false,\"authentication_error\":true,\"error\":\"login failed\"}'; else printf '%s' '{\"ok\":true,\"messages\":[]}'; fi\n"));
        QVERIFY(write(dir.path() + "/fail", "1"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("test@example.test", "secret", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(!backend.busy());
        QVERIFY(!backend.connected());
        QVERIFY(QFile::remove(dir.path() + "/fail"));
        backend.reconnect();
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.accounts().size(), 1);
        QCOMPARE(readCatalog(dir.path() + "/secret").value("accounts").toArray().size(), 1);
    }

    void reconnectsAfterConnectionReturns() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat > '" + path + "/secret'\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\necho call >> '" + path + "/calls'\nif [ -e '" + path + "/offline' ]; then printf '%s' '{\"ok\":false,\"connection_error\":true,\"error\":\"offline\"}'; else printf '%s' '{\"ok\":true,\"messages\":[]}'; fi\n"));
        QVERIFY(write(dir.path() + "/offline", "1"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(!backend.busy());
        QVERIFY(!backend.connected());
        QVERIFY(backend.retryable());
        QVERIFY(!QFile::exists(dir.path() + "/secret"));
        QVERIFY(QFile::remove(dir.path() + "/offline"));
        backend.networkAvailable();
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        QVERIFY(QFile::exists(dir.path() + "/secret"));
        backend.networkOffline();
        QVERIFY(!backend.connected());
        backend.networkAvailable();
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        QVERIFY(lines(dir.path() + "/calls") >= 3);
        backend.refresh();
        backend.networkOffline();
        backend.networkAvailable();
        QTRY_VERIFY(lines(dir.path() + "/calls") >= 5);
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.connected());
    }

    void failedSendIsNotRetriedOnReconnect() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        QVERIFY(write(mail, "#!/bin/sh\nrequest=$(cat)\nprintf '%s\\n' \"$request\" >> '" + path + "/requests'\ncase \"$request\" in *send*) printf '%s' '{\"ok\":false,\"connection_error\":true,\"error\":\"send failed\"}';; *) printf '%s' '{\"ok\":true,\"messages\":[]}';; esac\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        backend.send(QVariantMap{{"to", "other@example.test"}, {"subject", "subject"}, {"body", "body"}});
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.error(), QString("send failed"));
        QVERIFY(!backend.connected());
        backend.networkAvailable();
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.error(), QString("send failed"));
        QFile requests(dir.path() + "/requests");
        QVERIFY(requests.open(QIODevice::ReadOnly));
        QCOMPARE(requests.readAll().count("\"action\":\"send\""), 1);
    }

    void keyringFailureIsReported() {
        QTemporaryDir dir;
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\necho unavailable >&2\nexit 1\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.error().contains("keyring"));
    }

    void foldersAreLoadedAndSelected() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        QJsonArray folders{
            QJsonObject{{"name", "INBOX"}, {"label", "Inbox"}, {"special", "inbox"}},
            QJsonObject{{"name", "Sent"}, {"label", "Отправленные"}, {"special", "sent"}},
            QJsonObject{{"name", "Trash"}, {"label", "Trash"}, {"special", "trash"}}};
        const auto payload = [&](const QString &subject, const QString &uid) {
            return QJsonDocument(QJsonObject{
                {"ok", true}, {"folders", folders},
                {"messages", QJsonArray{QJsonObject{{"uid", uid}, {"from", "Sender"}, {"subject", subject}, {"date", ""}, {"unread", false}}}}}).toJson(QJsonDocument::Compact);
        };
        const QByteArray inbox = payload("Inbox message", "1");
        const QByteArray sent = payload("Sent message", "9");
        const QByteArray script = "#!/bin/sh\nrequest=$(cat)\nprintf '%s\\n' \"$request\" >> '" + path + "/requests'\n"
            "case \"$request\" in\n"
            "  *'\"folder\":\"Sent\"'*) printf '%s' '" + sent + "' ;;\n"
            "  *) printf '%s' '" + inbox + "' ;;\n"
            "esac\n";
        QVERIFY(write(mail, script));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        QTRY_COMPARE(backend.folders().size(), 3);
        QCOMPARE(backend.folder(), QString("INBOX"));
        QCOMPARE(backend.folderLabel(), QString("Inbox"));
        QCOMPARE(backend.messages().first().toMap().value("subject").toString(), QString("Inbox message"));
        backend.selectFolder("Sent");
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.folder(), QString("Sent"));
        QCOMPARE(backend.folderLabel(), QString::fromUtf8("Отправленные"));
        QCOMPARE(backend.folderSpecial(), QString("sent"));
        QCOMPARE(backend.messages().first().toMap().value("subject").toString(), QString("Sent message"));
        // A folder the server never listed is ignored, so the selection stays.
        backend.selectFolder("Nonexistent");
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.folder(), QString("Sent"));
        QFile requests(dir.path() + "/requests");
        QVERIFY(requests.open(QIODevice::ReadOnly));
        bool readSent = false;
        for (const auto &line : requests.readAll().split('\n')) {
            const auto request = QJsonDocument::fromJson(line).object();
            if (request.value("action").toString() == "inbox")
                readSent = readSent || request.value("folder").toString() == "Sent";
        }
        QVERIFY(readSent);
    }

    void keyringWatchdogPreventsUnsafeOverwrite() {
        QTemporaryDir dir;
        const QString keyring = dir.path() + "/keyring";
        QVERIFY(write(keyring, "#!/bin/sh\nexec sleep 20\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, "/nonexistent");
        backend.restoreAccount();
        auto *watchdog = backend.findChild<QTimer *>("secretWatchdog");
        QVERIFY(watchdog); watchdog->setInterval(50);
        QTRY_VERIFY_WITH_TIMEOUT(!backend.busy(), 3000);
        QVERIFY(backend.error().contains("timed out", Qt::CaseInsensitive));
        // No keyring lookup succeeded; an explicit corrupt-record replacement is not permitted.
        backend.replaceCorruptKeyring();
        QVERIFY(!backend.busy());
    }

    void overlongSearchIsReported() {
        QTemporaryDir dir;
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("user", "secret", "imap", 993, "smtp", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        backend.search(QString(501, 'x'));
        QVERIFY(!backend.error().isEmpty());
        QVERIFY(!backend.busy());
    }

    void destructorTerminatesActiveHelper() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(mail, "#!/bin/sh\ntrap 'printf done > \"" + path + "/terminated\"; exit 0' TERM\nprintf ready > '" + path + "/ready'\nwhile :; do :; done\n"));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        auto backend = std::make_unique<Backend>(nullptr, "/nonexistent", mail);
        backend->connectAccount("user", "secret", "imap", 993, "smtp", 465);
        QTRY_VERIFY(QFile::exists(dir.path() + "/ready"));
        backend.reset();
        QVERIFY(QFile::exists(dir.path() + "/terminated"));
    }

    void helperStderrIsReportedWhenJsonIsInvalid() {
        QTemporaryDir dir;
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(mail, "#!/bin/sh\ncat >/dev/null\nprintf '%s' 'helper import failed' >&2\nexit 1\n"));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, "/nonexistent", mail);
        backend.connectAccount("user", "secret", "imap", 993, "smtp", 465);
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.error().contains("helper import failed"));
    }

    void mailWatchdogReleasesBusyAndReportsTimeout() {
        QTemporaryDir dir;
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(mail, "#!/bin/sh\nexec sleep 20\n"));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, "/nonexistent", mail);
        backend.connectAccount("user", "secret", "imap", 993, "smtp", 465);
        QVERIFY(backend.busy());
        auto *watchdog = backend.findChild<QTimer *>("mailWatchdog");
        QVERIFY(watchdog); watchdog->setInterval(50);
        QTRY_VERIFY_WITH_TIMEOUT(!backend.busy(), 3000);
        QVERIFY(backend.error().contains("timed out", Qt::CaseInsensitive));
    }

    void missingFolderFallsBackWithNotification() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        QVERIFY(write(mail, "#!/bin/sh\nrequest=$(cat)\ncase \"$request\" in *'\"folder\":\"Gone\"'*) printf '%s' '{\"ok\":true,\"messages\":[],\"folderUnavailable\":\"Gone\",\"folders\":[{\"name\":\"INBOX\"}]}';; *) if [ -e '" + path + "/gone' ]; then printf '%s' '{\"ok\":true,\"messages\":[],\"folders\":[{\"name\":\"INBOX\"}]}'; else printf '%s' '{\"ok\":true,\"messages\":[],\"folders\":[{\"name\":\"INBOX\"},{\"name\":\"Gone\"}]}'; fi;; esac\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("user", "secret", "imap", 993, "smtp", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        QVERIFY(write(dir.path() + "/gone", "1"));
        backend.selectFolder("Gone");
        QTRY_COMPARE(backend.folder(), QString("INBOX")); QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.error().contains("Gone"));
        QVERIFY(backend.connected());
    }

    void busyReadKeepsExistingMessage() {
        QTemporaryDir dir;
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        QVERIFY(write(mail, "#!/bin/sh\nrequest=$(cat)\ncase \"$request\" in *'\"action\":\"read\"'*) printf '%s' '{\"ok\":true,\"body\":\"original\",\"uid\":\"1\"}';; *'\"action\":\"flag\"'*) sleep 1; printf '%s' '{\"ok\":true}';; *) printf '%s' '{\"ok\":true,\"messages\":[]}';; esac\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("user", "secret", "imap", 993, "smtp", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        backend.read("1"); QTRY_VERIFY(!backend.busy()); QCOMPARE(backend.body(), QString("original"));
        backend.setFlag("1", "seen", true); QVERIFY(backend.busy());
        backend.read("2"); QCOMPARE(backend.body(), QString("original"));
        QTRY_VERIFY(!backend.busy());
    }

    void accountInputIsValidatedAndTrimmed() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        QVERIFY(write(mail, "#!/bin/sh\ncat > '" + path + "/request'\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("  ", "secret", "imap", 993, "smtp", 465);
        QVERIFY(!backend.busy()); QVERIFY(!backend.hasAccount()); QVERIFY(!backend.error().isEmpty());
        backend.connectAccount("  user  ", " secret ", " imap ", 993, " smtp ", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        const auto req = readCatalog(dir.path() + "/request");
        QCOMPARE(req.value("username").toString(), QString("user"));
        QCOMPARE(req.value("imapHost").toString(), QString("imap"));
        QCOMPARE(req.value("smtpHost").toString(), QString("smtp"));
        QCOMPARE(req.value("password").toString(), QString(" secret "));
    }

    void rejectsNonLocalAttachmentsWithoutSending() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        QVERIFY(write(mail, "#!/bin/sh\nrequest=$(cat)\nprintf '%s\\n' \"$request\" >> '" + path + "/requests'\nprintf '%s' '{\"ok\":true,\"messages\":[]}'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("test@example.test", "secret", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        backend.send({{"attachments", QVariantList{"https://example.test/file"}}});
        QTRY_VERIFY(!backend.busy());
        QVERIFY(!backend.error().isEmpty());
        QFile requests(dir.path() + "/requests"); QVERIFY(requests.open(QIODevice::ReadOnly));
        QVERIFY(!requests.readAll().contains("\"action\":\"send\""));
    }

    void interactiveErrorReplacesSendWarning() {
        QTemporaryDir dir;
        const QString keyring = dir.path() + "/keyring", mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        QVERIFY(write(mail, "#!/bin/sh\nrequest=$(cat)\ncase \"$request\" in *'\"action\":\"send\"'*) printf '%s' '{\"ok\":true,\"rejectedRecipients\":[\"bad\"]}';; *'\"action\":\"read\"'*) printf '%s' '{\"ok\":false,\"error\":\"read failure\"}';; *) printf '%s' '{\"ok\":true,\"messages\":[]}';; esac\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("test@example.test", "secret", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected()); QTRY_VERIFY(!backend.busy());
        backend.send({}); QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.error().contains("bad"));
        backend.read("1"); QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.error(), QString("read failure"));
    }

    void sentCopyWarningIsReported() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        QVERIFY(write(mail, "#!/bin/sh\nrequest=$(cat)\ncase \"$request\" in *send*) printf '%s' '{\"ok\":true,\"sent\":true,\"sentCopySaved\":false,\"sentCopyError\":\"append failed\",\"rejectedRecipients\":[\"bad@example.test\"]}';; *) printf '%s' '{\"ok\":true,\"messages\":[]}';; esac\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        backend.send(QVariantMap{{"to", "other@example.test"}, {"subject", "subject"}, {"body", "body"}});
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.error().contains("bad@example.test"));
        QVERIFY(backend.error().contains("Message sent, but a copy was not saved in Sent."));
        QVERIFY(backend.error().contains("append failed"));
        backend.refresh();
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.error().contains("bad@example.test"));
        QVERIFY(backend.connected());
    }

    void searchesMovesAndFlagsMessages() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\n"));
        const QByteArray inbox = R"({"ok":true,"messages":[{"uid":"1","from":"A","subject":"Inbox","date":"","unread":false,"flagged":false}]})";
        const QByteArray found = R"({"ok":true,"search":"hello","messages":[{"uid":"2","from":"B","subject":"Found","date":"","unread":true,"flagged":false}]})";
        const QByteArray script = "#!/bin/sh\nrequest=$(cat)\nprintf '%s\\n' \"$request\" >> '" + path + "/requests'\n"
            "case \"$request\" in\n"
            "  *'\"action\":\"search\"'*) printf '%s' '" + found + "' ;;\n"
            "  *'\"action\":\"flag\"'*'\"flag\":\"flagged\"'*) printf '%s' '{\"ok\":true,\"flag\":\"flagged\",\"value\":true}' ;;\n"
            "  *'\"action\":\"flag\"'*) printf '%s' '{\"ok\":true,\"flag\":\"seen\",\"value\":true}' ;;\n"
            "  *'\"action\":\"move\"'*) printf '%s' '{\"ok\":true,\"moved\":true,\"target\":\"Trash\"}' ;;\n"
            "  *'\"action\":\"attachment\"'*) printf '%s' '{\"ok\":true,\"saved\":true,\"path\":\"/tmp/saved.bin\"}' ;;\n"
            "  *) printf '%s' '" + inbox + "' ;;\n"
            "esac\n";
        QVERIFY(write(mail, script));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        backend.search("hello");
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.searchQuery(), QString("hello"));
        QCOMPARE(backend.messages().first().toMap().value("subject").toString(), QString("Found"));
        QCOMPARE(backend.fileUrl("/tmp/report#1?.pdf"),
                 QUrl::fromLocalFile("/tmp/report#1?.pdf").toString());
        QVERIFY(backend.fileUrl("/tmp/report#1?.pdf").contains("%23"));
        QSignalSpy stateChanged(&backend, &Backend::mailStateChanged);
        backend.setFlag("2", "seen", true);
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.messages().first().toMap().value("unread").toBool(), false);
        QTRY_COMPARE(stateChanged.count(), 1);
        backend.setFlag("2", "flagged", true);
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.messages().first().toMap().value("flagged").toBool(), true);
        QTRY_COMPARE(stateChanged.count(), 2);
        QSignalSpy saved(&backend, &Backend::attachmentSaved);
        backend.saveAttachment("2", 0, "file:///tmp/report.pdf");
        QTRY_COMPARE(saved.count(), 1);
        QCOMPARE(saved.first().first().toString(), QString("/tmp/saved.bin"));
        backend.moveMessage("2", "Trash");
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.messages().isEmpty());
        QTRY_COMPARE(stateChanged.count(), 3);
        backend.clearSearch();
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.searchQuery().isEmpty());
        QCOMPARE(backend.messages().first().toMap().value("subject").toString(), QString("Inbox"));
        QFile requests(dir.path() + "/requests");
        QVERIFY(requests.open(QIODevice::ReadOnly));
        bool searched = false, moved = false, flagged = false, savedPath = false;
        for (const auto &line : requests.readAll().split('\n')) {
            const auto request = QJsonDocument::fromJson(line).object();
            if (request.value("action").toString() == "search") searched = request.value("query").toString() == "hello";
            if (request.value("action").toString() == "move") moved = request.value("target").toString() == "Trash";
            if (request.value("action").toString() == "flag") flagged = true;
            if (request.value("action").toString() == "attachment") savedPath = request.value("path").toString() == "/tmp/report.pdf";
        }
        QVERIFY(searched && moved && flagged && savedPath);
    }

    void deleteClearsMessageDetails() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\nexit 0\n"));
        const QByteArray inbox = R"({"ok":true,"folders":[{"name":"INBOX","label":"Inbox","special":"inbox"}],"messages":[{"uid":"1","from":"A","subject":"Inbox","date":"","unread":false,"flagged":false}]})";
        const QByteArray details = R"({"ok":true,"uid":"1","body":"Body","from":"A","fromAddress":"a@example.test","to":["me@example.test"],"cc":[],"replyTo":[],"subject":"S","date":"","messageId":"<id@example.test>","references":"","attachments":[{"index":0,"filename":"note.txt","contentType":"text/plain","size":4}]})";
        const QByteArray script = "#!/bin/sh\nrequest=$(cat)\nprintf '%s\\n' \"$request\" >> '" + path + "/requests'\n"
            "case \"$request\" in\n"
            "  *'\"action\":\"delete\"'*) printf '%s' '{\"ok\":true,\"deleted\":true}' ;;\n"
            "  *'\"action\":\"read\"'*) printf '%s' '" + details + "' ;;\n"
            "  *) printf '%s' '" + inbox + "' ;;\n"
            "esac\n";
        QVERIFY(write(mail, script));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Backend backend(nullptr, keyring, mail);
        backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        backend.read("1");
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.body(), QString("Body"));
        QCOMPARE(backend.messageDetails().value("attachments").toList().size(), 1);
        QSignalSpy stateChanged(&backend, &Backend::mailStateChanged);
        QSignalSpy readSignal(&backend, &Backend::messageRead);
        backend.deleteMessage("1");
        QTRY_VERIFY(!backend.busy());
        QTRY_VERIFY(backend.body().isEmpty());
        QVERIFY(backend.messageDetails().isEmpty());
        QVERIFY(backend.messages().isEmpty());
        QCOMPARE(stateChanged.size(), 1);
        QCOMPARE(readSignal.size(), 0);
        QTest::qWait(100);
        QFile requests(dir.path() + "/requests");
        QVERIFY(requests.open(QIODevice::ReadOnly));
        const auto calls = requests.readAll();
        QCOMPARE(calls.count("\"action\":\"inbox\""), 1);
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void arrowsNavigateInbox() {
        QTemporaryDir dir;
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\nexit 0\n"));
        QJsonArray testMessages;
        const QStringList senders{"Maya Rivera", "Studio Notes", "Open Source Weekly", "Alex Morgan", "Project Team"};
        const QStringList subjects{"A note for the team", "Ideas for next week", "Your weekly digest", "Coffee tomorrow?", "Project update"};
        for (int i = 0; i < 25; ++i)
            testMessages.append(QJsonObject{{"uid", QString::number(i + 1)}, {"from", senders.at(i % senders.size())}, {"subject", subjects.at(i % subjects.size())}, {"date", "Jun 12, 2026"}, {"unread", i == 19 || i == 17}});
        const QString longBody = QString("Hi there,\n\nThanks for taking a look at the project. I have shared a few ideas for the next update, and I would love to hear what you think.\n\nWe have gathered the notes from everyone and put together a small plan for the next milestone. The first step is to make the experience easier to navigate and to keep the details clear.\n\nWhen you have a moment, please take a look at the proposed changes. There is no rush: we can discuss everything together at our next catch-up.\n\nThanks again for your time and for all the thoughtful feedback.\n\nBest,\nMaya\n\n") + QString("A short example message for testing the reader.\n").repeated(200);
        const QByteArray payload = QJsonDocument(QJsonObject{{"ok", true}, {"body", longBody}, {"messages", testMessages}}).toJson(QJsonDocument::Compact);
        const QByteArray requestsPath = dir.filePath("requests").toUtf8();
        QVERIFY(write(mail, "#!/bin/sh\ncat >> '" + requestsPath + "'\nprintf '\\n' >> '" + requestsPath + "'\nprintf '%s' '" + payload + "'\n"));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        if (qEnvironmentVariableIsSet("OMAMAIL_TEST_RUSSIAN"))
            QVERIFY(write(dir.path() + "/language", "ru\n"));
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, keyring, mail);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        if (qEnvironmentVariableIsSet("OMAMAIL_TEST_SMALL")) window->resize(700, 480);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        backend.connectAccount("second@example.test", "second-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        auto *accountsView = item(window->contentItem(), "accountsView");
        QVERIFY(accountsView);
        QTRY_COMPARE(accountsView->property("count").toInt(), 2);
        QCOMPARE(backend.activeAccount(), 1);
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(window->property("menuIndex").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.activeAccount(), 0);
        QCOMPARE(backend.accountDetails().value("username").toString(), QString("test@example.test"));
        auto *messages = item(window->contentItem(), "messages");
        QVERIFY(messages);
        QTest::keyClick(window, Qt::Key_Right);
        QVERIFY(window->property("inMessageList").toBool());
        for (int i = 0; i < 19; ++i) QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(messages->property("currentIndex").toInt(), 19);
        QTRY_VERIFY(messages->property("contentY").toReal() > 0);
        QVERIFY(backend.messages().at(19).toMap().value("unread").toBool());
        auto *current = messages->property("currentItem").value<QQuickItem *>();
        QVERIFY(current);
        auto *dot = item(current, "unreadDot");
        QVERIFY(dot);
        QVERIFY(dot->isVisible());
        if (const QString shot = qEnvironmentVariable("OMAMAIL_TEST_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(window->grabWindow().save(shot));
        QSignalSpy readSignal(&backend, &Backend::messageRead);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.body(), longBody);
        QTRY_VERIFY(window->property("inReader").toBool());
        QCOMPARE(readSignal.count(), 1);
        const int selected = messages->property("currentIndex").toInt();
        if (const QString shot = qEnvironmentVariable("OMAMAIL_TEST_READER_SHOT"); !shot.isEmpty()) {
            QTest::qWait(100);
            QVERIFY(window->grabWindow().save(shot));
        }
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_VERIFY(window->property("readerScrollPosition").toReal() > 0);
        QCOMPARE(messages->property("currentIndex").toInt(), selected);
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_COMPARE(window->property("readerScrollPosition").toReal(), 0.0);
        auto *readerText = item(window->contentItem(), "readerText");
        QVERIFY(readerText);
        readerText->forceActiveFocus();
        QTRY_VERIFY(readerText->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Left);
        QVERIFY(!window->property("inReader").toBool());
        QVERIFY(messages->hasActiveFocus());
        QVERIFY(window->property("inMessageList").toBool());
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_VERIFY(window->property("inReader").toBool());
        QTRY_COMPARE(readSignal.count(), 2);
        QTRY_VERIFY(!backend.busy());
        QTest::keyClick(window, Qt::Key_Left);
        QVERIFY(!window->property("inReader").toBool());
        QVERIFY(window->property("inMessageList").toBool());
        QVERIFY(!backend.messages().at(19).toMap().value("unread").toBool());
        QTRY_COMPARE(messages->property("currentIndex").toInt(), 19);
        QTRY_VERIFY(messages->property("contentY").toReal() > 0);
        current = messages->property("currentItem").value<QQuickItem *>();
        QVERIFY(current);
        dot = item(current, "unreadDot");
        QVERIFY(dot);
        QVERIFY(!dot->isVisible());
        auto *deleteDialog = window->findChild<QObject *>("deleteDialog");
        auto *markDialog = window->findChild<QObject *>("markAllDialog");
        QVERIFY(deleteDialog && markDialog);
        QSignalSpy mutationSignal(&backend, &Backend::mailStateChanged);
        QTest::keyClick(window, Qt::Key_Delete);
        QTRY_VERIFY(deleteDialog->property("opened").toBool());
        if (const QString prefix = qEnvironmentVariable("OMAMAIL_TEST_DIALOG_PREFIX"); !prefix.isEmpty())
            QVERIFY(window->grabWindow().save(prefix + "-delete.png"));
        QCOMPARE(deleteDialog->property("messageUid").toString(), QString("20"));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!deleteDialog->property("visible").toBool());
        QCOMPARE(readSignal.count(), 2);
        QTest::keyClick(window, Qt::Key_Backspace);
        QTRY_VERIFY(deleteDialog->property("opened").toBool());
        auto *deleteConfirm = deleteDialog->findChild<QObject *>("confirmDelete");
        QVERIFY(deleteConfirm);
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_VERIFY(deleteConfirm->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(mutationSignal.count(), 1);
        QCOMPARE(readSignal.count(), 2);
        QTRY_VERIFY(!backend.busy());
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!deleteDialog->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_R, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(markDialog->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!markDialog->property("visible").toBool());
        QCOMPARE(readSignal.count(), 2);
        auto *markButton = item(window->contentItem(), "markAllButton");
        QVERIFY(markButton);
        const QPoint buttonCenter = markButton->mapToScene(QPointF(markButton->width() / 2, markButton->height() / 2)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, buttonCenter);
        QTRY_VERIFY(markDialog->property("opened").toBool());
        if (const QString prefix = qEnvironmentVariable("OMAMAIL_TEST_DIALOG_PREFIX"); !prefix.isEmpty())
            QVERIFY(window->grabWindow().save(prefix + "-mark.png"));
        auto *markConfirm = markDialog->findChild<QObject *>("confirmMarkAll");
        QVERIFY(markConfirm);
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_VERIFY(markConfirm->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(mutationSignal.count(), 2);
        QCOMPARE(readSignal.count(), 2);
        QTRY_VERIFY(!backend.busy());
        QFile requests(dir.filePath("requests"));
        QVERIFY(requests.open(QIODevice::ReadOnly));
        bool sentDelete = false, sentMarkAll = false, usedSecondAccount = false;
        for (const auto &line : requests.readAll().split('\n')) {
            const auto request = QJsonDocument::fromJson(line).object();
            if (request.value("username").toString() == "second@example.test") usedSecondAccount = true;
            if (request.value("action").toString() == "delete")
                sentDelete = request.value("uid").toString() == "20" && request.value("username").toString() == "test@example.test";
            if (request.value("action").toString() == "mark_all_read")
                sentMarkAll = request.value("username").toString() == "test@example.test";
        }
        QVERIFY(usedSecondAccount);
        QVERIFY(sentDelete);
        QVERIFY(sentMarkAll);
        QTRY_VERIFY(!markDialog->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_N, Qt::ControlModifier);
        auto *compose = window->findChild<QObject *>("compose");
        QVERIFY(compose);
        QTRY_VERIFY(compose->property("opened").toBool());
        if (const QString shot = qEnvironmentVariable("OMAMAIL_TEST_COMPOSE_SHOT"); !shot.isEmpty())
            QVERIFY(window->grabWindow().save(shot));
        auto *recipient = compose->findChild<QObject *>("recipient");
        auto *subject = compose->findChild<QObject *>("subject");
        auto *draft = compose->findChild<QObject *>("draft");
        auto *composeCancel = compose->findChild<QObject *>("composeCancel");
        auto *composeSend = compose->findChild<QObject *>("composeSend");
        QVERIFY(recipient && subject && draft && composeCancel && composeSend);
        QTRY_VERIFY(recipient->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_A);
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_VERIFY(subject->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_VERIFY(draft->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_H);
        QCOMPARE(draft->property("text").toString(), QString("h"));
        QTest::keyClick(window, Qt::Key_Backspace);
        QCOMPARE(draft->property("text").toString(), QString());
        QVERIFY(!deleteDialog->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Down);
        QVERIFY(draft->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Down, Qt::ControlModifier);
        auto *attachButton = compose->findChild<QObject *>("attachButton");
        auto *ccToggle = compose->findChild<QObject *>("ccToggle");
        QVERIFY(attachButton && ccToggle);
        QTRY_VERIFY(attachButton->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_VERIFY(ccToggle->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_VERIFY(composeCancel->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_VERIFY(composeSend->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_VERIFY(composeCancel->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!compose->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Left);
        QVERIFY(!window->property("inMessageList").toBool());
        QTRY_VERIFY(!backend.busy());
        backend.networkOffline();
        QVERIFY(!backend.connected());
        auto *connection = window->findChild<QObject *>("connectionButton");
        QVERIFY(connection);
        QVERIFY(QMetaObject::invokeMethod(connection, "clicked"));
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        QCoreApplication::removeTranslator(&translator);
    }

    void foldersSwitchTheMailbox() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\nexit 0\n"));
        QJsonArray folders{
            QJsonObject{{"name", "INBOX"}, {"label", "Inbox"}, {"special", "inbox"}},
            QJsonObject{{"name", "Sent"}, {"label", "Sent"}, {"special", "sent"}},
            QJsonObject{{"name", "Trash"}, {"label", "Trash"}, {"special", "trash"}}};
        const auto payload = [&](const QString &subject) {
            return QJsonDocument(QJsonObject{
                {"ok", true}, {"folders", folders},
                {"messages", QJsonArray{QJsonObject{{"uid", "1"}, {"from", "Sender"}, {"subject", subject}, {"date", ""}, {"unread", false}}}}}).toJson(QJsonDocument::Compact);
        };
        const QByteArray inbox = payload("Inbox message");
        const QByteArray sent = payload("Sent message");
        const QByteArray script = "#!/bin/sh\nrequest=$(cat)\nprintf '%s\\n' \"$request\" >> '" + path + "/requests'\n"
            "case \"$request\" in\n"
            "  *'\"folder\":\"Sent\"'*) printf '%s' '" + sent + "' ;;\n"
            "  *) printf '%s' '" + inbox + "' ;;\n"
            "esac\n";
        QVERIFY(write(mail, script));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, keyring, mail);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        if (qEnvironmentVariableIsSet("OMAMAIL_TEST_SMALL")) { window->resize(700, 480); QTest::qWait(150); }
        auto *foldersView = item(window->contentItem(), "foldersView");
        QVERIFY(foldersView);
        QTRY_COMPARE(foldersView->property("count").toInt(), 3);
        auto *title = item(window->contentItem(), "folderTitle");
        QVERIFY(title);
        QTRY_COMPARE(title->property("text").toString(), QString("// INBOX"));
        // The menu goes accounts, folders, actions: the active account, then
        // the inbox, then the sent folder.
        QCOMPARE(window->property("menuIndex").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(window->property("menuIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(window->property("menuIndex").toInt(), 2);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!backend.busy());
        QTRY_COMPARE(backend.folder(), QString("Sent"));
        QTRY_COMPARE(title->property("text").toString(), QString("// SENT"));
        QTRY_VERIFY(!backend.messages().isEmpty());
        QCOMPARE(backend.messages().first().toMap().value("subject").toString(), QString("Sent message"));
        if (const QString shot = qEnvironmentVariable("OMAMAIL_TEST_FOLDER_SHOT"); !shot.isEmpty())
            QVERIFY(window->grabWindow().save(shot));
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_COMPARE(window->property("menuIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!backend.busy());
        QTRY_COMPARE(backend.folder(), QString("INBOX"));
        QTRY_COMPARE(title->property("text").toString(), QString("// INBOX"));
        QTRY_VERIFY(!backend.messages().isEmpty());
        QCOMPARE(backend.messages().first().toMap().value("subject").toString(), QString("Inbox message"));
        QCoreApplication::removeTranslator(&translator);
    }

    void replyPrefillsCompose() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\nexit 0\n"));
        const QByteArray inbox = R"({"ok":true,"folders":[{"name":"INBOX","label":"Inbox","special":"inbox"}],"messages":[{"uid":"1","from":"Sender <sender@example.test>","subject":"Hello","date":"Mon, 1 Jan 2026 10:00:00 +0300","unread":false,"flagged":false}]})";
        const QByteArray details = R"({"ok":true,"uid":"1","body":"Original body","from":"Sender <sender@example.test>","fromAddress":"sender@example.test","to":["me@example.test"],"cc":["copy@example.test"],"replyTo":["reply@example.test","second@example.test"],"subject":"Hello","date":"Mon, 1 Jan 2026 10:00:00 +0300","messageId":"<id@example.test>","references":"<root@example.test>","attachments":[{"index":0,"filename":"report.pdf","contentType":"application/pdf","size":46076}]})";
        const QByteArray script = "#!/bin/sh\nrequest=$(cat)\nprintf '%s\\n' \"$request\" >> '" + path + "/requests'\n"
            "case \"$request\" in\n"
            "  *'\"action\":\"read\"'*) printf '%s' '" + details + "' ;;\n"
            "  *'\"action\":\"send\"'*) printf '%s' '{\"ok\":true,\"sent\":true,\"sentCopySaved\":true}' ;;\n"
            "  *) printf '%s' '" + inbox + "' ;;\n"
            "esac\n";
        QVERIFY(write(mail, script));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, keyring, mail);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        if (qEnvironmentVariableIsSet("OMAMAIL_TEST_SMALL")) { window->resize(700, 480); QTest::qWait(150); }
        backend.connectAccount("me@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_VERIFY(window->property("inMessageList").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(window->property("inReader").toBool());
        QTRY_VERIFY(!backend.busy());
        auto *readerAttachmentPanel = item(window->contentItem(), "attachmentPanel");
        QVERIFY(readerAttachmentPanel);
        QTRY_VERIFY(readerAttachmentPanel->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_F);
        auto *forwardCompose = window->findChild<QObject *>("compose");
        QVERIFY(forwardCompose);
        QTRY_VERIFY(forwardCompose->property("opened").toBool());
        QCOMPARE(forwardCompose->property("forwardedAttachments").toList().size(), 1);
        QCOMPARE(forwardCompose->property("forwardUid").toString(), QString("1"));
        auto *forwardRecipient = forwardCompose->findChild<QObject *>("recipient");
        QVERIFY(forwardRecipient);
        forwardRecipient->setProperty("text", "forward@example.test");
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QTRY_VERIFY(!forwardCompose->property("visible").toBool());
        QTRY_VERIFY(!backend.busy());
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        if (const QString shot = qEnvironmentVariable("OMAMAIL_TEST_ATTACH_READER_SHOT"); !shot.isEmpty())
            QVERIFY(window->grabWindow().save(shot));
        QTest::keyClick(window, Qt::Key_R);
        auto *compose = window->findChild<QObject *>("compose");
        QVERIFY(compose);
        QTRY_VERIFY(compose->property("opened").toBool());
        auto *recipient = compose->findChild<QObject *>("recipient");
        auto *subject = compose->findChild<QObject *>("subject");
        auto *draft = compose->findChild<QObject *>("draft");
        auto *ccField = compose->findChild<QObject *>("ccField");
        auto *composeSend = compose->findChild<QObject *>("composeSend");
        QVERIFY(recipient && subject && draft && ccField && composeSend);
        QCOMPARE(recipient->property("text").toString(), QString("reply@example.test"));
        QCOMPARE(subject->property("text").toString(), QString("Re: Hello"));
        QVERIFY(draft->property("text").toString().contains("> Original body"));
        QVERIFY(QMetaObject::invokeMethod(recipient, "forceActiveFocus"));
        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        QTRY_VERIFY(subject->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
        QTRY_VERIFY(recipient->property("activeFocus").toBool());
        QVERIFY(QMetaObject::invokeMethod(draft, "forceActiveFocus"));
        QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
        QTRY_VERIFY(subject->property("activeFocus").toBool());
        QCOMPARE(compose->property("inReplyTo").toString(), QString("<id@example.test>"));
        QCOMPARE(compose->property("references").toString(), QString("<root@example.test> <id@example.test>"));
        if (window->width() > 700) {
            const qreal wide = compose->property("width").toReal();
            const qreal recipientWide = recipient->property("width").toReal();
            window->resize(700, 480);
            QTest::qWait(250);
            QVERIFY2(compose->property("width").toReal() < wide, "compose dialog ignores window resize");
            QVERIFY2(recipient->property("width").toReal() < recipientWide, "compose fields ignore window resize");
        }
        auto *composeColumn = compose->findChild<QObject *>("composeColumn");
        QVERIFY(composeColumn);
        QVERIFY(composeSend->property("width").toReal() > 0);
        QVERIFY2(composeSend->property("x").toReal() + composeSend->property("width").toReal()
                     <= composeColumn->property("width").toReal() + 1,
                 "Send button overflows the compose column");
        if (qEnvironmentVariableIsSet("OMAMAIL_TEST_TINY")) {
            window->setMinimumSize(QSize(1, 1));
            auto *sendItem = qobject_cast<QQuickItem *>(composeSend);
            auto *columnItem = qobject_cast<QQuickItem *>(composeColumn);
            QVERIFY(sendItem && columnItem);
            for (const QSize size : {QSize(310, 375), QSize(310, 174)}) {
                window->resize(size);
                QTest::qWait(350);
                QVERIFY2(compose->property("width").toReal() <= size.width(), "compose dialog wider than the window");
                QVERIFY2(composeSend->property("x").toReal() + composeSend->property("width").toReal()
                             <= composeColumn->property("width").toReal() + 1,
                         "Send button overflows horizontally");
                const QPointF bottom = sendItem->mapToItem(columnItem, QPointF(0, sendItem->height()));
                QVERIFY2(bottom.y() <= columnItem->height() + 1, "Send button is clipped vertically");
                QVERIFY(recipient->property("width").toReal() > 100.0);
                if (const QString shot = qEnvironmentVariable("OMAMAIL_TEST_TINY_SHOT"); !shot.isEmpty()) {
                    QString path = shot;
                    path.replace(".png", QString("-%1.png").arg(size.height()));
                    QVERIFY(window->grabWindow().save(path));
                }
                if (size.height() == 174) {
                    auto *subjectItem = qobject_cast<QQuickItem *>(compose->findChild<QObject *>("subject"));
                    auto *fields = compose->findChild<QObject *>("fieldsScroll");
                    QVERIFY(subjectItem && fields);
                    QMetaObject::invokeMethod(subjectItem, "forceActiveFocus");
                    QTest::qWait(200);
                    if (fields->property("contentY").toReal() <= 0) {
                        QMetaObject::invokeMethod(recipient, "forceActiveFocus");
                        QTest::qWait(100);
                        QMetaObject::invokeMethod(subjectItem, "forceActiveFocus");
                        QTest::qWait(200);
                    }
                    QVERIFY2(fields->property("contentY").toReal() > 0, "focused field is not scrolled into view");
                    auto *draftEdit = compose->findChild<QObject *>("draft");
                    auto *draftView = compose->findChild<QObject *>("draftScroll");
                    QVERIFY(draftEdit && draftView);
                    const QString longText = QString("line\n").repeated(120);
                    draftEdit->setProperty("text", longText);
                    QTest::qWait(150);
                    draftEdit->setProperty("cursorPosition", longText.size());
                    QTest::qWait(300);
                    QVERIFY2(draftView->property("contentY").toReal() > 0, "body does not follow the caret");
                }
            }
        }
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!compose->property("opened").toBool());
        QTRY_VERIFY(!compose->property("visible").toBool());
        QTest::qWait(250);
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        // Reply-all fills Cc from the original To and Cc, minus our own address.
        QTest::keyClick(window, Qt::Key_G);
        QTRY_VERIFY(compose->property("opened").toBool());
        QTRY_VERIFY(compose->property("showCc").toBool());
        QVERIFY(recipient->property("text").toString().contains("reply@example.test"));
        QVERIFY(recipient->property("text").toString().contains("second@example.test"));
        QVERIFY(ccField->property("text").toString().contains("copy@example.test"));
        QVERIFY(!ccField->property("text").toString().contains("me@example.test"));
        QVERIFY(!ccField->property("text").toString().contains("sender@example.test"));
        auto *attachPanel = compose->findChild<QObject *>("attachPanel");
        QVERIFY(attachPanel);
        compose->setProperty("attachments", QVariantList{"file:///tmp/report.pdf", "file:///tmp/photo.jpg"});
        QTRY_VERIFY(attachPanel->property("visible").toBool());
        if (const QString shot = qEnvironmentVariable("OMAMAIL_TEST_REPLY_SHOT"); !shot.isEmpty())
            QVERIFY(window->grabWindow().save(shot));
        compose->setProperty("attachments", QVariantList{});
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QTRY_VERIFY(!compose->property("visible").toBool());
        QTRY_VERIFY(!backend.busy());
        QFile requests(dir.path() + "/requests");
        QVERIFY(requests.open(QIODevice::ReadOnly));
        bool sent = false, forwarded = false;
        for (const auto &line : requests.readAll().split('\n')) {
            const auto request = QJsonDocument::fromJson(line).object();
            if (request.value("action").toString() != "send") continue;
            const auto forward = request.value("forwardAttachments").toObject();
            forwarded = forwarded || (forward.value("uid").toString() == "1"
                && forward.value("folder").toString() == "INBOX"
                && forward.value("indices").toArray() == QJsonArray{0});
            sent = sent || (request.value("inReplyTo").toString() == "<id@example.test>"
                && request.value("references").toString() == "<root@example.test> <id@example.test>"
                && request.value("cc").toString().contains("copy@example.test"));
        }
        QVERIFY(sent);
        QVERIFY(forwarded);
        QCoreApplication::removeTranslator(&translator);
    }

    void searchFromTheKeyboard() {
        QTemporaryDir dir;
        const QByteArray path = dir.path().toUtf8();
        const QString keyring = dir.path() + "/keyring";
        const QString mail = dir.path() + "/mail";
        QVERIFY(write(keyring, "#!/bin/sh\ncat >/dev/null\nexit 0\n"));
        const QByteArray inbox = R"({"ok":true,"folders":[{"name":"INBOX","label":"Inbox","special":"inbox"}],"messages":[{"uid":"1","from":"A","subject":"Inbox","date":"","unread":false,"flagged":false}]})";
        const QByteArray found = R"({"ok":true,"search":"letter","messages":[{"uid":"2","from":"B","subject":"Found","date":"","unread":false,"flagged":false}]})";
        const QByteArray script = "#!/bin/sh\nrequest=$(cat)\nprintf '%s\\n' \"$request\" >> '" + path + "/requests'\n"
            "case \"$request\" in\n"
            "  *'\"action\":\"search\"'*) printf '%s' '" + found + "' ;;\n"
            "  *) printf '%s' '" + inbox + "' ;;\n"
            "esac\n";
        QVERIFY(write(mail, script));
        QVERIFY(QFile::setPermissions(keyring, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(mail, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, keyring, mail);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        backend.connectAccount("test@example.test", "test-password", "imap.example.test", 993, "smtp.example.test", 465);
        QTRY_VERIFY(backend.connected());
        QTRY_VERIFY(!backend.busy());
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
        auto *searchDialog = window->findChild<QObject *>("searchDialog");
        QVERIFY(searchDialog);
        QTRY_VERIFY(searchDialog->property("opened").toBool());
        for (const QChar letter : QStringLiteral("letter"))
            QTest::keyClick(window, Qt::Key(letter.toUpper().unicode()));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!backend.busy());
        QTRY_COMPARE(backend.searchQuery(), QString("letter"));
        QTRY_VERIFY(!searchDialog->property("visible").toBool());
        auto *title = item(window->contentItem(), "folderTitle");
        QVERIFY(title);
        QTRY_VERIFY(title->property("text").toString().contains("SEARCH: LETTER"));
        QTRY_COMPARE(backend.messages().first().toMap().value("subject").toString(), QString("Found"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(backend.searchQuery().isEmpty());
        QTRY_VERIFY(!backend.busy());
        QTRY_COMPARE(backend.messages().first().toMap().value("subject").toString(), QString("Inbox"));
        QFile requests(dir.path() + "/requests");
        QVERIFY(requests.open(QIODevice::ReadOnly));
        bool searched = false;
        for (const auto &line : requests.readAll().split('\n')) {
            const auto request = QJsonDocument::fromJson(line).object();
            if (request.value("action").toString() == "search") searched = request.value("query").toString() == "letter";
        }
        QVERIFY(searched);
        QCoreApplication::removeTranslator(&translator);
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend;

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *account = window->findChild<QObject *>("account");
        QVERIFY(account);
        QCOMPARE(window->property("menuIndex").toInt(), 0);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(window->property("menuIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(account->property("opened").toBool());
        QCOMPARE(account->property("provider").toString(), QString("mailru"));
        QCOMPARE(account->property("imapServer").toString(), QString("imap.mail.ru"));
        QCOMPARE(account->property("imapPortNumber").toInt(), 993);
        QCOMPARE(account->property("smtpServer").toString(), QString("smtp.mail.ru"));
        QCOMPARE(account->property("smtpPortNumber").toInt(), 465);
        auto *manual = account->findChild<QObject *>("manualPreset");
        auto *mailRu = account->findChild<QObject *>("mailRuPreset");
        auto *gmail = account->findChild<QObject *>("gmailPreset");
        auto *yandex = account->findChild<QObject *>("yandexPreset");
        auto *yandexLink = account->findChild<QObject *>("yandexPasswordLink");
        QVERIFY(manual && mailRu && gmail && yandex && yandexLink);
        auto *usernameField = account->findChild<QObject *>("username");
        QVERIFY(usernameField);
        QTRY_VERIFY(usernameField->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_VERIFY(manual->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_VERIFY(yandex->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(account->property("provider").toString(), QString("yandex"));
        QCOMPARE(account->property("imapServer").toString(), QString("imap.yandex.ru"));
        QCOMPARE(account->property("imapPortNumber").toInt(), 993);
        QCOMPARE(account->property("smtpServer").toString(), QString("smtp.yandex.ru"));
        QCOMPARE(account->property("smtpPortNumber").toInt(), 465);
        QVERIFY(yandexLink->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_Left);
        QTRY_VERIFY(gmail->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(account->property("provider").toString(), QString("gmail"));
        QCOMPARE(account->property("imapServer").toString(), QString("imap.gmail.com"));
        QCOMPARE(account->property("imapPortNumber").toInt(), 993);
        QCOMPARE(account->property("smtpServer").toString(), QString("smtp.gmail.com"));
        QCOMPARE(account->property("smtpPortNumber").toInt(), 465);
        QVERIFY(QMetaObject::invokeMethod(manual, "clicked"));
        QCOMPARE(account->property("provider").toString(), QString("manual"));
        QVERIFY(QMetaObject::invokeMethod(mailRu, "clicked"));
        QCOMPARE(account->property("provider").toString(), QString("mailru"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!account->property("visible").toBool());
        auto *connection = window->findChild<QObject *>("connectionButton");
        QVERIFY(connection);
        QVERIFY(QMetaObject::invokeMethod(connection, "clicked"));
        QTRY_VERIFY(account->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!account->property("visible").toBool());

        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(OmaMailTests)
#include "omamail_tests.moc"
