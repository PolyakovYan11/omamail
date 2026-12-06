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
    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "F1"; onActivated: help.opened ? help.close() : help.open() }
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true
        ColumnLayout {
            anchors.fill: parent
            spacing: 0
            Rectangle {
                Layout.fillWidth: true; Layout.preferredHeight: 64
                color: theme.colors.lighter_background || theme.background
                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: 24; anchors.rightMargin: 24
                    Label { text: ">_ OMAMAIL"; color: theme.accent; font.family: "monospace"; font.bold: true; font.pixelSize: 20 }
                    Item { Layout.fillWidth: true }
                    Label { text: backend.busy ? qsTr("WORKING") : (backend.connected ? qsTr("CONNECTED") : qsTr("DISCONNECTED")); color: theme.foreground; opacity: 0.65; font.family: "monospace"; font.pixelSize: 12 }
                }
            }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: theme.colors.selection || theme.foreground; opacity: 0.5 }
            RowLayout {
                Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0
                Rectangle {
                    Layout.preferredWidth: 220; Layout.fillHeight: true
                    color: theme.colors.lighter_background || theme.background
                    ColumnLayout {
                        anchors.fill: parent; anchors.margins: 24; spacing: 18
                        Label { text: qsTr("MAILBOX"); color: theme.accent; font.family: "monospace"; font.bold: true }
                        Label { text: qsTr("  Inbox"); font.family: "monospace" }
                        Item { Layout.fillHeight: true }
                        Button { text: qsTr("Connect account"); enabled: !backend.busy; onClicked: account.open() }
                        Button { text: qsTr("Refresh"); enabled: backend.connected && !backend.busy; onClicked: backend.refresh() }
                        Button { text: qsTr("Compose"); enabled: backend.connected && !backend.busy; onClicked: compose.open() }
                    }
                }
                Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: theme.colors.selection || theme.foreground; opacity: 0.5 }
                ColumnLayout {
                    Layout.fillWidth: true; Layout.fillHeight: true; Layout.margins: 24
                    Label { Layout.fillWidth: true; visible: backend.error !== ""; text: backend.error; color: theme.colors.red || theme.accent; wrapMode: Text.Wrap; textFormat: Text.PlainText }
                    Label { visible: !backend.connected; Layout.fillWidth: true; Layout.fillHeight: true; verticalAlignment: Text.AlignVCenter; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; font.family: "monospace"; text: qsTr("Connect an IMAP account to read your inbox.") }
                    SplitView {
                        visible: backend.connected; Layout.fillWidth: true; Layout.fillHeight: true
                        ListView {
                            id: messages; SplitView.preferredWidth: 330; clip: true; model: backend.messages
                            delegate: ItemDelegate {
                                required property var modelData
                                required property int index
                                width: ListView.view.width; height: 74
                                onClicked: { messages.currentIndex = index; backend.read(modelData.uid) }
                                contentItem: ColumnLayout {
                                    Label { Layout.fillWidth: true; text: modelData.from; elide: Text.ElideRight; font.bold: true; textFormat: Text.PlainText }
                                    Label { Layout.fillWidth: true; text: modelData.subject || qsTr("(No subject)"); elide: Text.ElideRight; textFormat: Text.PlainText }
                                    Label { Layout.fillWidth: true; text: modelData.date; elide: Text.ElideRight; opacity: 0.6; textFormat: Text.PlainText }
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
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: theme.colors.selection || theme.foreground; opacity: 0.5 }
            Label { Layout.fillWidth: true; Layout.preferredHeight: 36; leftPadding: 24; verticalAlignment: Text.AlignVCenter; text: qsTr("F1 shortcuts   ·   Ctrl+Q quit"); font.family: "monospace"; opacity: 0.65 }
        }
    }
    Dialog {
        id: account; anchors.centerIn: Overlay.overlay; modal: true; title: qsTr("Connect account"); standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: backend.connectAccount(username.text, password.text, imap.text, Number(imapPort.text), smtp.text, Number(smtpPort.text))
        background: Rectangle { color: theme.background; border.color: theme.colors.selection || theme.foreground; radius: theme.radius }
        ColumnLayout {
            implicitWidth: 380
            TextField { id: username; Layout.fillWidth: true; placeholderText: qsTr("Email or username") }
            TextField { id: password; Layout.fillWidth: true; placeholderText: qsTr("Password or app password"); echoMode: TextInput.Password }
            TextField { id: imap; Layout.fillWidth: true; placeholderText: qsTr("IMAP server") }
            TextField { id: imapPort; Layout.fillWidth: true; text: "993"; placeholderText: qsTr("IMAP TLS port"); validator: IntValidator { bottom: 1; top: 65535 } }
            TextField { id: smtp; Layout.fillWidth: true; placeholderText: qsTr("SMTP server") }
            TextField { id: smtpPort; Layout.fillWidth: true; text: "587"; placeholderText: qsTr("SMTP TLS port"); validator: IntValidator { bottom: 1; top: 65535 } }
            Label { Layout.fillWidth: true; wrapMode: Text.Wrap; text: qsTr("Password is kept in memory for this session only.") }
        }
    }
    Dialog {
        id: compose; anchors.centerIn: Overlay.overlay; modal: true; title: qsTr("Compose"); standardButtons: Dialog.Cancel
        closePolicy: Popup.NoAutoClose
        background: Rectangle { color: theme.background; border.color: theme.colors.selection || theme.foreground; radius: theme.radius }
        ColumnLayout {
            implicitWidth: 500
            Label { Layout.fillWidth: true; visible: backend.error !== ""; text: backend.error; color: theme.colors.red || theme.accent; wrapMode: Text.Wrap; textFormat: Text.PlainText }
            TextField { id: recipient; Layout.fillWidth: true; placeholderText: qsTr("To") }
            TextField { id: subject; Layout.fillWidth: true; placeholderText: qsTr("Subject") }
            ScrollView { Layout.fillWidth: true; Layout.preferredHeight: 200; TextArea { id: draft; placeholderText: qsTr("Message"); wrapMode: TextEdit.Wrap } }
            Button { text: qsTr("Send"); enabled: !backend.busy && recipient.text.trim() !== ""; onClicked: backend.send(recipient.text, subject.text, draft.text) }
        }
    }
    Connections { target: backend; function onSent() { compose.close(); recipient.clear(); subject.clear(); draft.clear() } }
    Popup {
        id: help; objectName: "help"; anchors.centerIn: Overlay.overlay; modal: true; focus: true; padding: 24
        background: Rectangle { color: theme.background; border.color: theme.colors.selection || theme.foreground; radius: theme.radius }
        ColumnLayout {
            Label { text: qsTr("Keyboard shortcuts"); font.bold: true }
            Label { text: qsTr("F1 — show or hide shortcuts") }
            Label { text: qsTr("Ctrl+Q — quit") }
        }
    }
}
