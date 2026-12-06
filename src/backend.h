#pragma once
#include <QObject>
#include <QProcess>
#include <QVariantList>

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList messages READ messages NOTIFY changed)
    Q_PROPERTY(QString body READ body NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
public:
    explicit Backend(QObject *parent = nullptr);
    QVariantList messages() const { return m_messages; }
    QString body() const { return m_body; }
    QString error() const { return m_error; }
    bool busy() const { return m_process.state() != QProcess::NotRunning; }
    bool connected() const { return m_connected; }
    Q_INVOKABLE void connectAccount(const QString &user, const QString &password, const QString &imap, int imapPort, const QString &smtp, int smtpPort);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void read(const QString &uid);
    Q_INVOKABLE void send(const QString &to, const QString &subject, const QString &body);
signals:
    void changed();
    void sent();
private:
    void run(const QString &action, const QVariantMap &extra = {});
    QProcess m_process;
    QVariantMap m_account;
    QVariantList m_messages;
    QString m_body, m_error, m_action;
    bool m_connected = false;
};
