// Standalone Qt/QML regression tests; no real keyring or mail server is used.
// Build: mkdir -p build-ui && $(pkg-config --variable=libexecdir Qt6Core)/moc tests/ui_regressions.cpp -o build-ui/ui_regressions.moc
// c++ -std=c++17 -fPIC -Ibuild-ui tests/ui_regressions.cpp -o build-ui/ui_regressions $(pkg-config --cflags --libs Qt6Quick Qt6QuickControls2 Qt6Qml Qt6Test)
// Run from repository root: QT_QPA_PLATFORM=offscreen ./build-ui/ui_regressions
#include <QtTest>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QColor>

class FakeTheme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QColor background MEMBER background CONSTANT)
    Q_PROPERTY(QColor foreground MEMBER foreground CONSTANT)
    Q_PROPERTY(QColor accent MEMBER accent CONSTANT)
    Q_PROPERTY(QVariantMap colors MEMBER colors CONSTANT)
    Q_PROPERTY(bool light MEMBER light CONSTANT)
    Q_PROPERTY(int radius MEMBER radius CONSTANT)
public:
    QColor background{"#0e0e10"}, foreground{"#e6e6e9"}, accent{"#ffd60a"};
    QVariantMap colors{{"selection", QColor("#3a3a40")}};
    bool light = false; int radius = 4;
};
class FakeTranslator : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString language MEMBER language CONSTANT)
public: QString language = "en";
};
class FakeBackend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList messages MEMBER messages NOTIFY messagesChanged)
    Q_PROPERTY(QVariantList accounts MEMBER accounts NOTIFY accountsChanged)
    Q_PROPERTY(QVariantList folders MEMBER folders NOTIFY foldersChanged)
    Q_PROPERTY(QVariantMap messageDetails MEMBER details NOTIFY changed)
    Q_PROPERTY(QVariantMap accountDetails MEMBER accountDetails NOTIFY changed)
    Q_PROPERTY(QString body MEMBER body NOTIFY changed)
    Q_PROPERTY(QString error MEMBER error NOTIFY changed)
    Q_PROPERTY(QString folder MEMBER folder NOTIFY folderChanged)
    Q_PROPERTY(QString folderLabel MEMBER folderLabel NOTIFY folderChanged)
    Q_PROPERTY(QString folderSpecial MEMBER folderSpecial NOTIFY folderChanged)
    Q_PROPERTY(QString searchQuery MEMBER searchQuery NOTIFY searchChanged)
    Q_PROPERTY(QString downloadDir MEMBER downloadDir CONSTANT)
    Q_PROPERTY(bool busy MEMBER busy NOTIFY changed)
    Q_PROPERTY(bool connected MEMBER connected NOTIFY changed)
    Q_PROPERTY(bool hasAccount MEMBER hasAccount NOTIFY changed)
    Q_PROPERTY(bool retryable MEMBER retryable NOTIFY changed)
    Q_PROPERTY(bool corruptKeyring MEMBER corruptKeyring NOTIFY changed)
    Q_PROPERTY(int activeAccount MEMBER activeAccount NOTIFY accountsChanged)
    Q_PROPERTY(int unreadOmitted MEMBER unreadOmitted NOTIFY changed)
    Q_PROPERTY(int messagesMissing MEMBER messagesMissing NOTIFY changed)
    Q_PROPERTY(int searchOmitted MEMBER searchOmitted NOTIFY changed)
    Q_PROPERTY(bool searchIncomplete MEMBER searchIncomplete NOTIFY changed)
public:
    QVariantList messages, accounts{QVariantMap{{"address", "me@example.test"}}}, folders{QVariantMap{{"name", "INBOX"}, {"label", "Inbox"}}};
    QVariantMap details, accountDetails{{"username", "me@example.test"}};
    QString body, error, folder="INBOX", folderLabel="Inbox", folderSpecial="inbox", searchQuery, downloadDir="/tmp";
    bool busy=false, connected=true, hasAccount=true, retryable=false, corruptKeyring=false;
    int activeAccount=0, unreadOmitted=0, messagesMissing=0, searchOmitted=0, removed=-1, replaced=0;
    bool searchIncomplete=false;
    Q_INVOKABLE void removeAccount(int index) { removed = index; }
    Q_INVOKABLE void replaceCorruptKeyring() { ++replaced; }
    Q_INVOKABLE void clearMessage() { details.clear(); body.clear(); emit changed(); }
    Q_INVOKABLE void selectAccount(int) {}
    Q_INVOKABLE void selectFolder(QString) {}
    Q_INVOKABLE void refresh() {}
    Q_INVOKABLE void reconnect() {}
    Q_INVOKABLE void read(QString) {}
    Q_INVOKABLE void search(QString) {}
    Q_INVOKABLE void clearSearch() {}
    Q_INVOKABLE void moveMessage(QString, QString) {}
    Q_INVOKABLE void setFlag(QString, QString, bool) {}
    Q_INVOKABLE void deleteMessage(QString, bool) {}
    Q_INVOKABLE void markAllRead() {}
    Q_INVOKABLE void send(QVariantMap) {}
    Q_INVOKABLE void connectAccount(QString, QString, QString, int, QString, int) {}
    Q_INVOKABLE QString fileUrl(QString p) { return QUrl::fromLocalFile(p).toString(); }
    Q_INVOKABLE void saveAttachment(QString, int, QString) {}
signals:
    void changed(); void messagesChanged(); void accountsChanged(); void foldersChanged(); void folderChanged(); void searchChanged();
    void sent(); void messageRead(); void attachmentSaved(QString path);
};
class UiRegressions : public QObject {
    Q_OBJECT
private slots:
    void corruptKeyringOffersExplicitRecovery() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend; backend.corruptKeyring = true;
        QQmlApplicationEngine engine; engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *button = win->findChild<QObject *>("replaceKeyringButton"); QVERIFY(button);
        QVERIFY(button->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
        auto *confirm = win->findChild<QObject *>("replaceKeyringDialog"); QVERIFY(confirm);
        QTRY_VERIFY(confirm->property("opened").toBool()); QCOMPARE(backend.replaced, 0);
        QVERIFY(QMetaObject::invokeMethod(confirm, "reject")); QCOMPARE(backend.replaced, 0);
        QTRY_VERIFY(!confirm->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(button, "clicked")); QTRY_VERIFY(confirm->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(confirm, "accept")); QCOMPARE(backend.replaced, 1);
    }
    void quitShortcutAsksBeforeDiscarding() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend; QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win)); win->requestActivate();
        auto *compose = win->findChild<QObject *>("compose"); QVERIFY(compose); QVERIFY(QMetaObject::invokeMethod(compose, "openFor", Q_ARG(QVariant, "new"))); QTRY_VERIFY(compose->property("opened").toBool());
        auto *draft = compose->findChild<QObject *>("draft"); QVERIFY(draft); draft->setProperty("text", "draft");
        QTest::keyClick(win, Qt::Key_Q, Qt::ControlModifier);
        auto *confirm = win->findChild<QObject *>("quitDraftDialog"); QVERIFY(confirm); QTRY_VERIFY(confirm->property("opened").toBool()); QVERIFY(win->isVisible());
    }
    void rtlMirrorsDialogContent() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend; QQmlApplicationEngine engine;
        QGuiApplication::setLayoutDirection(Qt::RightToLeft);
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *compose = win->findChild<QObject *>("compose"); QVERIFY(compose); QVERIFY(QMetaObject::invokeMethod(compose, "openFor", Q_ARG(QVariant, "new"))); QTRY_VERIFY(compose->property("opened").toBool());
        auto *send = compose->findChild<QObject *>("composeSend"); auto *cancel = compose->findChild<QObject *>("composeCancel"); QVERIFY(send && cancel);
        QVERIFY2(send->property("x").toReal() < cancel->property("x").toReal(), "compose actions are still LTR");
        QGuiApplication::setLayoutDirection(Qt::LeftToRight);
    }
    void modalScrimIsDark() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend; QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        QTest::qWait(200); const QColor before = win->grabWindow().pixelColor(10, 10);
        auto *compose = win->findChild<QObject *>("compose"); QVERIFY(compose); QVERIFY(QMetaObject::invokeMethod(compose, "openFor", Q_ARG(QVariant, "new"))); QTRY_VERIFY(compose->property("opened").toBool()); QTest::qWait(300);
        const QColor after = win->grabWindow().pixelColor(10, 10);
        QVERIFY2(after.lightness() <= before.lightness(), qPrintable(QString("scrim lightened background %1 -> %2").arg(before.name(), after.name())));
    }
    void readerShowsHeadersAndEmptyState() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        backend.details = {{"uid", "7"}, {"from", "Sender Name"}, {"to", QStringList{"long@example.test"}}, {"cc", QStringList{"copy@example.test"}}, {"subject", "A long subject"}, {"date", "date"}};
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *headers = win->findChild<QObject *>("readerHeaders"); QVERIFY(headers);
        QVERIFY(headers->property("text").toString().contains("long@example.test"));
        QVERIFY(headers->property("text").toString().contains("copy@example.test"));
        QVERIFY(headers->property("text").toString().contains("A long subject"));
        auto *empty = win->findChild<QObject *>("emptyMessages"); QVERIFY(empty); QVERIFY(empty->property("visible").toBool());
    }
    void changingAccountCannotSendOldForward() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        backend.details = {{"uid", "7"}, {"subject", "x"}, {"attachments", QVariantList{QVariantMap{{"index", 0}, {"filename", "secret.txt"}}}}};
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *compose = win->findChild<QObject *>("compose"); QVERIFY(compose);
        QVERIFY(QMetaObject::invokeMethod(compose, "openFor", Q_ARG(QVariant, "forward")));
        auto *to = compose->findChild<QObject *>("recipient"); auto *send = compose->findChild<QObject *>("composeSend"); QVERIFY(to && send);
        to->setProperty("text", "other@example.test"); QTRY_VERIFY(send->property("enabled").toBool());
        backend.accountDetails = {{"username", "second@example.test"}}; emit backend.changed();
        QVERIFY2(!send->property("enabled").toBool(), "old account's attachment can be sent from new account");
    }
    void composeKeyboardMovesFromBodyToAttach() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend; QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win)); win->requestActivate();
        auto *compose = win->findChild<QObject *>("compose"); QVERIFY(compose); QVERIFY(QMetaObject::invokeMethod(compose, "openFor", Q_ARG(QVariant, "new"))); QTRY_VERIFY(compose->property("opened").toBool());
        auto *draft = compose->findChild<QObject *>("draft"); auto *attach = compose->findChild<QObject *>("attachButton"); QVERIFY(draft && attach);
        QVERIFY(QMetaObject::invokeMethod(draft, "forceActiveFocus")); QTest::keyClick(win, Qt::Key_Down, Qt::ControlModifier); QTRY_VERIFY(attach->property("activeFocus").toBool());
    }
    void attachmentsAccumulateAndRemoveIndividually() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *compose = win->findChild<QObject *>("compose"); QVERIFY(compose);
        QVERIFY(QMetaObject::invokeMethod(compose, "addAttachments", Q_ARG(QVariant, QVariantList{"file:///a.txt"})));
        QVERIFY(QMetaObject::invokeMethod(compose, "addAttachments", Q_ARG(QVariant, QVariantList{"file:///b.txt"})));
        QCOMPARE(compose->property("attachments").toList().size(), 2);
        QVERIFY(QMetaObject::invokeMethod(compose, "removeAttachment", Q_ARG(QVariant, 0)));
        QCOMPARE(compose->property("attachments").toList(), QVariantList{"file:///b.txt"});
        compose->setProperty("forwardedAttachments", QVariantList{QVariantMap{{"index", 1}, {"filename", "private.txt"}}});
        QVERIFY(QMetaObject::invokeMethod(compose, "removeAttachment", Q_ARG(QVariant, 0)));
        QCOMPARE(compose->property("forwardedAttachments").toList().size(), 0);
        QCOMPARE(compose->property("attachments").toList().size(), 1);
    }
    void compactDialogsFitWindow() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); win->setMinimumSize(QSize(1,1)); win->resize(500, 400); QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *account = win->findChild<QObject *>("account"); auto *help = win->findChild<QObject *>("help"); QVERIFY(account && help);
        account->setProperty("provider", "manual"); QVERIFY(QMetaObject::invokeMethod(account, "open")); QTRY_VERIFY(account->property("opened").toBool());
        QVERIFY2(account->property("width").toReal() <= 500 && account->property("height").toReal() <= 400, "account exceeds window");
        auto *username = account->findChild<QObject *>("username"); QVERIFY(username);
        QVERIFY2(username->property("width").toReal() <= account->property("availableWidth").toReal() + 1, "account field overflows dialog");
        QVERIFY(QMetaObject::invokeMethod(account, "close")); QTRY_VERIFY(!account->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(help, "open")); QTRY_VERIFY(help->property("opened").toBool());
        QVERIFY2(help->property("width").toReal() <= 500 && help->property("height").toReal() <= 400, "help exceeds window");
        auto *scroll = help->findChild<QObject *>("helpScroll"); QVERIFY2(scroll, "help has no scrollable viewport");
        win->resize(310, 375); QTest::qWait(200);
        QVERIFY(help->property("width").toReal() <= 310); QVERIFY(scroll->property("contentHeight").toReal() > scroll->property("height").toReal());
    }
    void emptyReaderAndMenuBounds() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        QVariant result;
        QVERIFY(QMetaObject::invokeMethod(win, "menuEnabled", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, -1))); QVERIFY(!result.toBool());
        QVERIFY(QMetaObject::invokeMethod(win, "menuEnabled", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, 999))); QVERIFY(!result.toBool());
        win->setProperty("menuIndex", 999); emit backend.foldersChanged();
        QVERIFY(win->property("menuIndex").toInt() <= 4);
    }
    void accountRemovalRequiresConfirmationAndSameTarget() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        QVERIFY(QMetaObject::invokeMethod(win, "requestAccountRemoval", Q_ARG(QVariant, 0)));
        auto *confirm = win->findChild<QObject *>("removeAccountDialog"); QVERIFY(confirm);
        QTRY_VERIFY(confirm->property("opened").toBool()); QCOMPARE(backend.removed, -1);
        backend.accounts[0] = QVariantMap{{"address", "replacement@example.test"}}; emit backend.accountsChanged();
        QVERIFY(QMetaObject::invokeMethod(confirm, "accept")); QCOMPARE(backend.removed, -1);
    }
    void searchLimitAndFolderWideAction() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        backend.searchQuery = "needle";
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme); engine.rootContext()->setContextProperty("translator", &translator); engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml")); QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *search = win->findChild<QObject *>("searchInput"); QVERIFY(search);
        QCOMPARE(search->property("maximumLength").toInt(), 500);
        auto *mark = win->findChild<QObject *>("markAllButton"); QVERIFY(mark);
        QVERIFY(!mark->property("visible").toBool() || !mark->property("enabled").toBool());
    }
    void helpEscapeDoesNotCloseCompose() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win);
        QVERIFY(QTest::qWaitForWindowExposed(win)); win->requestActivate();
        auto *compose = win->findChild<QObject *>("compose"); QVERIFY(compose);
        auto *help = win->findChild<QObject *>("help"); QVERIFY(help);
        QVERIFY(QMetaObject::invokeMethod(compose, "openFor", Q_ARG(QVariant, "new")));
        QTRY_VERIFY(compose->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(help, "open")); QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(win, Qt::Key_Escape); QTRY_VERIFY(!help->property("opened").toBool());
        QVERIFY2(compose->property("opened").toBool(), "Escape also closed compose");
    }
    void replyAllAvoidsSelfAndDuplicatesAndForwardKeepsPrefix() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        backend.details = {{"uid", "1"}, {"fromAddress", "me@example.test"},
                           {"replyTo", QStringList{"me@example.test", "Other@example.test", "other@example.test"}},
                           {"to", QStringList{"me@example.test", "other@example.test", "friend@example.test"}},
                           {"subject", "Fwd: Already"}};
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win);
        QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *compose = win->findChild<QObject *>("compose"); QVERIFY(compose);
        QVERIFY(QMetaObject::invokeMethod(compose, "openFor", Q_ARG(QVariant, "replyAll")));
        auto *to = compose->findChild<QObject *>("recipient"); QVERIFY(to);
        auto *cc = compose->findChild<QObject *>("ccField"); QVERIFY(cc);
        QCOMPARE(to->property("text").toString(), QString("Other@example.test"));
        QCOMPARE(cc->property("text").toString(), QString("friend@example.test"));
        backend.details["replyTo"] = QStringList{"me@example.test"}; emit backend.changed();
        QVERIFY(QMetaObject::invokeMethod(compose, "openFor", Q_ARG(QVariant, "replyAll")));
        QCOMPARE(to->property("text").toString(), QString("other@example.test"));
        QCOMPARE(cc->property("text").toString(), QString("friend@example.test"));
        QVERIFY(QMetaObject::invokeMethod(compose, "openFor", Q_ARG(QVariant, "forward")));
        auto *subject = compose->findChild<QObject *>("subject"); QVERIFY(subject);
        QCOMPARE(subject->property("text").toString(), QString("Fwd: Already"));
    }
    void foldersRemainVisibleWithMultipleAccounts() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        backend.accounts = {QVariantMap{{"address", "one@example.test"}}, QVariantMap{{"address", "two@example.test"}}, QVariantMap{{"address", "three@example.test"}}};
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first()); QVERIFY(win);
        win->resize(700, 480); QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *folders = win->findChild<QObject *>("foldersView"); QVERIFY(folders);
        QTest::qWait(100);
        QVERIFY2(folders->property("height").toReal() >= 30, "folders collapsed at minimum window height");
        auto *scroll = win->findChild<QObject *>("sideScroll"); QVERIFY(scroll);
        QVERIFY(QMetaObject::invokeMethod(win, "moveMenu", Q_ARG(QVariant, 1)));
        QVERIFY(QMetaObject::invokeMethod(win, "moveMenu", Q_ARG(QVariant, 1)));
        QVERIFY(QMetaObject::invokeMethod(win, "moveMenu", Q_ARG(QVariant, 1)));
        QVERIFY(QMetaObject::invokeMethod(win, "moveMenu", Q_ARG(QVariant, 1)));
        QTRY_VERIFY(scroll->property("contentY").toReal() > 0);
    }
    void quitWithDraftAsksAndKeepsText() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *compose = win->findChild<QObject *>("compose"); QVERIFY(compose);
        QVERIFY(QMetaObject::invokeMethod(compose, "openFor", Q_ARG(QVariant, "new")));
        QTRY_VERIFY(compose->property("opened").toBool());
        auto *draft = compose->findChild<QObject *>("draft"); QVERIFY(draft);
        draft->setProperty("text", "unsaved");
        win->close();
        QVERIFY(win->isVisible());
        auto *confirm = win->findChild<QObject *>("quitDraftDialog"); QVERIFY(confirm);
        QTRY_VERIFY(confirm->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(confirm, "close"));
        QCOMPARE(draft->property("text").toString(), QString("unsaved"));
        QVERIFY(compose->property("opened").toBool());
    }
    void keyboardComposeStartsClean() {
        FakeTheme theme; FakeTranslator translator; FakeBackend backend;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl::fromLocalFile(QDir::currentPath() + "/src/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(win); QVERIFY(QTest::qWaitForWindowExposed(win));
        auto *compose = win->findChild<QObject *>("compose"); QVERIFY(compose);
        auto *to = compose->findChild<QObject *>("recipient"); QVERIFY(to);
        to->setProperty("text", "old@example.test");
        compose->setProperty("forwardUid", "123");
        compose->setProperty("forwardedAttachments", QVariantList{QVariantMap{{"index", 2}, {"filename", "private.txt"}}});
        win->setProperty("menuIndex", 4); // 1 account + 1 folder + Compose
        QVERIFY(QMetaObject::invokeMethod(win, "activateSelection"));
        QTRY_VERIFY(compose->property("opened").toBool());
        QCOMPARE(to->property("text").toString(), QString());
        QCOMPARE(compose->property("forwardUid").toString(), QString());
        QCOMPARE(compose->property("forwardedAttachments").toList().size(), 0);
    }
};
QTEST_MAIN(UiRegressions)
#include "ui_regressions.moc"
