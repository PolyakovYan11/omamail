import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1100; height: 700
    minimumWidth: 700; minimumHeight: 480
    visible: true
    title: "OmaMail"
    color: theme.background
    font.family: "monospace"
    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color lineColor: theme.colors.selection || theme.foreground
    readonly property color panelColor: theme.colors.lighter_background || theme.background

    component TerminalButton: Button {
        id: control
        property bool selected: false
        implicitHeight: 36
        padding: 8
        font.family: "monospace"
        font.pixelSize: 13
        background: Rectangle {
            color: control.selected || control.down || control.hovered || control.activeFocus ? win.panelColor : "transparent"
            border.color: control.selected || control.activeFocus || control.hovered ? theme.accent : win.lineColor
            border.width: 1
            radius: Math.min(4, theme.radius)
            opacity: control.enabled ? 1 : 0.45
        }
        contentItem: Text {
            text: "[ " + control.text + " ]"
            textFormat: Text.PlainText
            font: control.font
            color: control.enabled ? theme.foreground : win.lineColor
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }
    component TerminalField: TextField {
        id: field
        font.family: "monospace"
        font.pixelSize: 14
        color: theme.foreground
        placeholderTextColor: theme.foreground
        selectByMouse: true
        leftPadding: 12; rightPadding: 12; topPadding: 9; bottomPadding: 9
        implicitHeight: 40
        background: Rectangle {
            color: theme.background
            border.color: field.activeFocus ? theme.accent : win.lineColor
            radius: Math.min(4, theme.radius)
        }
    }

    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "F1"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+O"; enabled: !backend.busy && !account.opened && !compose.opened; onActivated: account.open() }
    Shortcut { sequence: "Ctrl+R"; enabled: backend.connected && !backend.busy && !account.opened && !compose.opened; onActivated: backend.refresh() }
    Shortcut { sequence: "Ctrl+N"; enabled: backend.connected && !backend.busy && !account.opened && !compose.opened; onActivated: compose.open() }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 16
            spacing: 0
            Rectangle {
                Layout.fillWidth: true; Layout.preferredHeight: 52
                color: win.panelColor; border.color: win.lineColor
                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: 16; anchors.rightMargin: 16
                    Label { text: ">_"; color: theme.accent; font.bold: true; font.pixelSize: 20 }
                    Label { text: "OMAMAIL"; color: theme.foreground; font.bold: true; font.pixelSize: 16; font.letterSpacing: 1 }
                    Label { text: " / mail client"; color: theme.foreground; opacity: 0.55; font.pixelSize: 12 }
                    Item { Layout.fillWidth: true }
                    Label {
                        text: "[ " + (backend.busy ? qsTr("WORKING") : (backend.connected ? qsTr("CONNECTED") : qsTr("DISCONNECTED"))) + " ]"
                        color: backend.connected ? theme.accent : theme.foreground
                        opacity: backend.connected ? 1 : 0.65; font.pixelSize: 12
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.topMargin: 10; Layout.bottomMargin: 10
                spacing: 10
                Rectangle {
                    Layout.preferredWidth: 220; Layout.fillHeight: true
                    color: "transparent"; border.color: win.lineColor
                    ColumnLayout {
                        anchors.fill: parent; anchors.margins: 14; spacing: 10
                        Label { text: "// " + qsTr("MAILBOX"); color: theme.accent; font.bold: true; font.pixelSize: 12 }
                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.lineColor }
                        Label { text: "> " + qsTr("Inbox"); color: theme.foreground; font.bold: true; font.pixelSize: 13 }
                        Item { Layout.fillHeight: true }
                        Label { text: "// " + qsTr("ACTIONS"); color: theme.accent; font.bold: true; font.pixelSize: 12 }
                        TerminalButton { Layout.fillWidth: true; text: qsTr("Connect"); enabled: !backend.busy; onClicked: account.open() }
                        TerminalButton { Layout.fillWidth: true; text: qsTr("Refresh"); enabled: backend.connected && !backend.busy; onClicked: backend.refresh() }
                        TerminalButton { Layout.fillWidth: true; text: qsTr("Compose"); enabled: backend.connected && !backend.busy; onClicked: compose.open() }
                    }
                }
                Rectangle {
                    Layout.fillWidth: true; Layout.fillHeight: true
                    color: "transparent"; border.color: win.lineColor
                    ColumnLayout {
                        anchors.fill: parent; anchors.margins: 14; spacing: 10
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: "// " + qsTr("INBOX"); color: theme.accent; font.bold: true; font.pixelSize: 12 }
                            Item { Layout.fillWidth: true }
                            Label { text: backend.connected ? String(backend.messages.length) : "--"; color: theme.foreground; opacity: 0.6 }
                        }
                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.lineColor }
                        Label { Layout.fillWidth: true; visible: backend.error !== ""; text: "! " + backend.error; color: theme.colors.red || theme.accent; wrapMode: Text.Wrap; textFormat: Text.PlainText }
                        Item {
                            visible: !backend.connected; Layout.fillWidth: true; Layout.fillHeight: true
                            ColumnLayout {
                                anchors.centerIn: parent; width: Math.min(parent.width - 32, 500); spacing: 12
                                Label { Layout.alignment: Qt.AlignHCenter; text: "[ _ ]"; font.pixelSize: 30; color: theme.accent }
                                Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; text: qsTr("Connect an IMAP account to read your inbox."); color: theme.foreground }
                                Label { Layout.alignment: Qt.AlignHCenter; text: "$ connect --account _"; color: theme.accent; opacity: 0.8 }
                            }
                        }
                        SplitView {
                            visible: backend.connected; Layout.fillWidth: true; Layout.fillHeight: true
                            ListView {
                                id: messages; objectName: "messages"; SplitView.preferredWidth: Math.min(330, parent.width * 0.45); clip: true; model: backend.messages
                                spacing: 4
                                delegate: ItemDelegate {
                                    id: messageDelegate
                                    required property var modelData
                                    required property int index
                                    width: ListView.view.width; height: 76
                                    onClicked: { messages.currentIndex = index; backend.read(modelData.uid) }
                                    background: Rectangle {
                                        color: messageDelegate.ListView.isCurrentItem ? win.panelColor : "transparent"
                                        border.color: messageDelegate.ListView.isCurrentItem ? theme.accent : win.lineColor
                                    }
                                    contentItem: ColumnLayout {
                                        spacing: 2
                                        Label { Layout.fillWidth: true; text: "> " + modelData.from; elide: Text.ElideRight; font.bold: true; color: theme.accent; textFormat: Text.PlainText }
                                        Label { Layout.fillWidth: true; text: modelData.subject || qsTr("(No subject)"); elide: Text.ElideRight; textFormat: Text.PlainText }
                                        Label { Layout.fillWidth: true; text: modelData.date; elide: Text.ElideRight; opacity: 0.6; font.pixelSize: 11; textFormat: Text.PlainText }
                                    }
                                }
                            }
                            ScrollView {
                                SplitView.fillWidth: true; clip: true
                                TextArea { text: backend.body; readOnly: true; wrapMode: TextEdit.Wrap; textFormat: TextEdit.PlainText; selectByMouse: true; font.family: "monospace"; placeholderText: qsTr("Select a message") }
                            }
                        }
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true; Layout.preferredHeight: 36; color: win.panelColor; border.color: win.lineColor
                Label { anchors.fill: parent; leftPadding: 14; rightPadding: 14; verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight; text: qsTr("Ctrl+O connect  |  Ctrl+R refresh  |  Ctrl+N compose  |  F1 help  |  Ctrl+Q quit"); font.pixelSize: 11; opacity: 0.8 }
            }
        }
    }
    Dialog {
        id: account; objectName: "account"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        closePolicy: Popup.CloseOnEscape
        property bool mailRu: true
        readonly property string imapServer: mailRu ? "imap.mail.ru" : imap.text
        readonly property int imapPortNumber: mailRu ? 993 : Number(imapPort.text)
        readonly property string smtpServer: mailRu ? "smtp.mail.ru" : smtp.text
        readonly property int smtpPortNumber: mailRu ? 465 : Number(smtpPort.text)
        onOpened: {
            const saved = backend.accountDetails
            if (saved.username) {
                username.text = saved.username
                mailRu = saved.imapHost === "imap.mail.ru" && Number(saved.imapPort) === 993
                         && saved.smtpHost === "smtp.mail.ru" && Number(saved.smtpPort) === 465
                imap.text = saved.imapHost
                imapPort.text = String(saved.imapPort)
                smtp.text = saved.smtpHost
                smtpPort.text = String(saved.smtpPort)
                password.text = ""
                password.forceActiveFocus()
            } else username.forceActiveFocus()
        }
        onAccepted: backend.connectAccount(username.text, password.text, imapServer, imapPortNumber, smtpServer, smtpPortNumber)
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            implicitWidth: Math.min(440, win.width - 100); spacing: 10
            Label { text: ">_ " + qsTr("Connect account"); color: theme.accent; font.bold: true; font.pixelSize: 16 }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.lineColor }
            RowLayout {
                TerminalButton { objectName: "mailRuPreset"; text: "Mail.ru"; selected: account.mailRu; onClicked: account.mailRu = true }
                TerminalButton { objectName: "manualPreset"; text: qsTr("Other provider"); selected: !account.mailRu; onClicked: account.mailRu = false }
                Item { Layout.fillWidth: true }
            }
            TerminalField { id: username; Layout.fillWidth: true; placeholderText: qsTr("Email or username") }
            TerminalField { id: password; Layout.fillWidth: true; placeholderText: account.mailRu ? qsTr("App password") : qsTr("Password or app password"); echoMode: TextInput.Password }
            TerminalButton {
                objectName: "mailRuPasswordLink"; Layout.fillWidth: true; visible: account.mailRu
                text: qsTr("Create a Mail.ru app password")
                onClicked: Qt.openUrlExternally("https://account.mail.ru/user/2-step-auth/passwords/")
            }
            RowLayout {
                visible: !account.mailRu
                TerminalField { id: imap; Layout.fillWidth: true; placeholderText: qsTr("IMAP server") }
                TerminalField { id: imapPort; Layout.preferredWidth: 90; text: "993"; placeholderText: qsTr("Port"); validator: IntValidator { bottom: 1; top: 65535 } }
            }
            RowLayout {
                visible: !account.mailRu
                TerminalField { id: smtp; Layout.fillWidth: true; placeholderText: qsTr("SMTP server") }
                TerminalField { id: smtpPort; Layout.preferredWidth: 90; text: "587"; placeholderText: qsTr("Port"); validator: IntValidator { bottom: 1; top: 65535 } }
            }
            Label { Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.7; font.pixelSize: 12; text: qsTr("After a successful login, the account is saved in the system keyring.") }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { text: qsTr("Cancel"); onClicked: account.reject() }
                TerminalButton { text: qsTr("Connect"); enabled: username.text.trim() !== "" && password.text !== "" && (account.mailRu || (imap.text.trim() !== "" && smtp.text.trim() !== "" && imapPort.acceptableInput && smtpPort.acceptableInput)); onClicked: account.accept() }
            }
        }
    }
    Dialog {
        id: compose; objectName: "compose"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        closePolicy: Popup.NoAutoClose
        onOpened: recipient.forceActiveFocus()
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            implicitWidth: Math.min(540, win.width - 100); spacing: 10
            Label { text: ">_ " + qsTr("Compose"); color: theme.accent; font.bold: true; font.pixelSize: 16 }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.lineColor }
            Label { Layout.fillWidth: true; visible: backend.error !== ""; text: backend.error; color: theme.colors.red || theme.accent; wrapMode: Text.Wrap; textFormat: Text.PlainText }
            TerminalField { id: recipient; Layout.fillWidth: true; placeholderText: qsTr("To") }
            TerminalField { id: subject; Layout.fillWidth: true; placeholderText: qsTr("Subject") }
            ScrollView {
                Layout.fillWidth: true; Layout.preferredHeight: 200
                TextArea { id: draft; placeholderText: qsTr("Message"); wrapMode: TextEdit.Wrap; font.family: "monospace"; selectByMouse: true; background: Rectangle { color: theme.background; border.color: draft.activeFocus ? theme.accent : win.lineColor } }
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { text: qsTr("Cancel"); onClicked: compose.close() }
                TerminalButton { text: qsTr("Send"); enabled: !backend.busy && recipient.text.trim() !== ""; onClicked: backend.send(recipient.text, subject.text, draft.text) }
            }
        }
    }
    Connections { target: backend; function onSent() { compose.close(); recipient.clear(); subject.clear(); draft.clear() } }
    Popup {
        id: help; objectName: "help"; anchors.centerIn: Overlay.overlay; modal: true; focus: true; padding: 24
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            Label { text: ">_ " + qsTr("Keyboard shortcuts"); color: theme.accent; font.bold: true }
            Label { text: qsTr("Ctrl+O — connect account") }
            Label { text: qsTr("Ctrl+R — refresh inbox") }
            Label { text: qsTr("Ctrl+N — compose") }
            Label { text: qsTr("F1 — show or hide shortcuts") }
            Label { text: qsTr("Ctrl+Q — quit") }
        }
    }
}
