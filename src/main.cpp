#include <QGuiApplication>
#include <QIcon>
#include <QNetworkInformation>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QProcess>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#include "backend.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("omamail");
    app.setApplicationVersion("0.2.0");

    // Matches the window to omamail.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("omamail");
    app.setWindowIcon(QIcon::fromTheme("omamail", QIcon(":/omamail.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Backend backend;
    if (QNetworkInformation::loadDefaultBackend()) {
        if (auto *network = QNetworkInformation::instance()) {
            QObject::connect(network, &QNetworkInformation::reachabilityChanged, &backend,
                             [&backend](QNetworkInformation::Reachability state) {
                if (state == QNetworkInformation::Reachability::Disconnected) {
                    if (backend.connected() || backend.retryable()) backend.networkOffline();
                }
                else if (state != QNetworkInformation::Reachability::Unknown && !backend.connected() && backend.retryable()) backend.networkAvailable();
            });
        }
    }
    QTimer indicatorDebounce;
    indicatorDebounce.setSingleShot(true);
    indicatorDebounce.setInterval(750);
    QObject::connect(&indicatorDebounce, &QTimer::timeout, &app, [] {
        QProcess::startDetached("omarchy", {"shell", "-q", "local.omamail", "refresh"});
    });
    QObject::connect(&backend, &Backend::accountStored, &app, [&indicatorDebounce] { indicatorDebounce.start(); });
    QVariantList previousAccounts = backend.accounts();
    QObject::connect(&backend, &Backend::accountsChanged, &app, [&backend, &indicatorDebounce, &previousAccounts] {
        const QVariantList current = backend.accounts();
        // Removal is emitted only after keyring persistence. Additions wait for
        // accountStored; account selection does not change the public list.
        if (current.size() < previousAccounts.size()) indicatorDebounce.start();
        previousAccounts = current;
    });
    // IMAP IDLE (or the monitor's polling fallback) observes mail changes;
    // restarting for read/flag/move would reconnect every saved account.

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    if (!qEnvironmentVariableIsSet("OMARCHY_LOOK_SCREENSHOT"))
        QTimer::singleShot(0, &backend, &Backend::restoreAccount);

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
