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
        Keys.onReturnPressed: function(event) { if (control.enabled) { control.clicked(); event.accepted = true } }
        Keys.onEnterPressed: function(event) { if (control.enabled) { control.clicked(); event.accepted = true } }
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

    // Arrow keys navigate the mailbox only when no text-entry dialog is open.
    property var visibleMessages: []
    function syncMessages() {
        const previousIndex = messages.currentIndex
        const previousUid = previousIndex >= 0 && previousIndex < visibleMessages.length ? visibleMessages[previousIndex].uid : ""
        const updated = backend.messages
        let nextIndex = -1
        for (let i = 0; i < updated.length; ++i) {
            if (updated[i].uid === previousUid) { nextIndex = i; break }
        }
        if (nextIndex < 0 && previousUid !== "") win.inReader = false
        if (nextIndex < 0 && updated.length > 0) nextIndex = Math.max(0, Math.min(previousIndex, updated.length - 1))
        visibleMessages = updated
        messages.currentIndex = nextIndex
        if (nextIndex >= 0) Qt.callLater(function() { if (messages.currentIndex >= 0) messages.positionViewAtIndex(messages.currentIndex, ListView.Contain) })
    }
    property int menuIndex: 0
    property bool inMessageList: false
    property bool inReader: false
    readonly property real readerScrollPosition: readerBar.position
    readonly property bool navigating: !account.opened && !compose.opened && !help.opened && !deleteDialog.opened && !markAllDialog.opened
    function menuEnabled(index) {
        const count = backend.accounts.length
        if (backend.busy) return false
        return index < count + 2 || backend.connected
    }
    function moveMenu(direction) {
        const total = backend.accounts.length + 4
        let next = Math.min(menuIndex, total - 1)
        for (let i = 0; i < total; ++i) {
            next = (next + direction + total) % total
            if (menuEnabled(next)) {
                menuIndex = next
                if (next < backend.accounts.length) accountsView.positionViewAtIndex(next, ListView.Contain)
                return
            }
        }
    }
    function openSelectedMessage() {
        const index = messages.currentIndex
        if (backend.busy || !backend.connected || index < 0 || index >= visibleMessages.length) return
        readerBar.position = 0
        inReader = true
        backend.read(visibleMessages[index].uid)
    }
    function activateSelection() {
        if (inReader) return
        if (inMessageList) {
            openSelectedMessage()
        } else if (menuEnabled(menuIndex)) {
            const count = backend.accounts.length
            if (menuIndex < count) { inReader = false; backend.selectAccount(menuIndex) }
            else if (menuIndex === count && backend.connected && messages.count > 0) {
                inMessageList = true
                if (messages.currentIndex < 0) messages.currentIndex = 0
            } else if (menuIndex === count + 1) account.open()
            else if (menuIndex === count + 2) backend.refresh()
            else if (menuIndex === count + 3) compose.open()
        }
    }
    Shortcut { sequence: "Up"; enabled: win.navigating; onActivated: { if (win.inReader) readerBar.decrease(); else if (win.inMessageList) messages.decrementCurrentIndex(); else win.moveMenu(-1) } }
    Shortcut { sequence: "Down"; enabled: win.navigating; onActivated: { if (win.inReader) readerBar.increase(); else if (win.inMessageList) messages.incrementCurrentIndex(); else win.moveMenu(1) } }
    Shortcut { sequence: "Left"; enabled: win.navigating; onActivated: { if (win.inReader) { win.inReader = false; messages.forceActiveFocus() } else win.inMessageList = false } }
    Shortcut {
        sequence: "Right"; enabled: win.navigating && backend.connected && !backend.busy && messages.count > 0 && !win.inReader
        onActivated: {
            if (!win.inMessageList) { win.inMessageList = true; if (messages.currentIndex < 0) messages.currentIndex = 0 }
            else win.openSelectedMessage()
        }
    }
    Shortcut { sequence: "Return"; enabled: win.navigating; onActivated: win.activateSelection() }
    Shortcut { sequence: "Enter"; enabled: win.navigating; onActivated: win.activateSelection() }

    Shortcut {
        sequence: "Delete"; enabled: win.navigating && win.inMessageList && backend.connected && !backend.busy && messages.currentIndex >= 0
        onActivated: win.requestDelete()
    }
    Shortcut {
        sequence: "Backspace"; enabled: win.navigating && win.inMessageList && backend.connected && !backend.busy && messages.currentIndex >= 0
        onActivated: win.requestDelete()
    }
    Shortcut { sequence: "Ctrl+Shift+R"; enabled: win.navigating && backend.connected && !backend.busy; onActivated: markAllDialog.open() }
    function requestDelete() {
        const index = messages.currentIndex
        if (index < 0 || index >= visibleMessages.length || backend.busy) return
        deleteDialog.messageUid = visibleMessages[index].uid
        deleteDialog.messageSubject = visibleMessages[index].subject || qsTr("(No subject)")
        deleteDialog.open()
    }

    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "F1"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+O"; enabled: !backend.busy && win.navigating; onActivated: account.open() }
    Shortcut { sequence: "Ctrl+R"; enabled: backend.hasAccount && !backend.busy && win.navigating; onActivated: backend.reconnect() }
    Shortcut { sequence: "Ctrl+N"; enabled: backend.connected && !backend.busy && win.navigating; onActivated: compose.open() }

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
                    TerminalButton {
                        objectName: "connectionButton"
                        text: backend.busy ? qsTr("WORKING") : (backend.connected ? qsTr("CONNECTED") : qsTr("DISCONNECTED"))
                        enabled: !backend.busy
                        Accessible.name: qsTr("Check connection")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Check connection")
                        onClicked: { if (backend.hasAccount) backend.reconnect(); else account.open() }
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
                        ListView {
                            id: accountsView; objectName: "accountsView"
                            Layout.fillWidth: true; Layout.preferredHeight: Math.min(Math.max(backend.accounts.length * 40, contentHeight), 160)
                            clip: true; spacing: 4; model: backend.accounts
                            delegate: ItemDelegate {
                                id: accountEntry
                                required property int index
                                required property var modelData
                                objectName: "accountEntry"
                                width: ListView.view.width; height: Math.max(36, accountLabel.implicitHeight + 12)
                                enabled: !backend.busy
                                onClicked: { win.inReader = false; win.inMessageList = false; win.menuIndex = index; backend.selectAccount(index) }
                                background: Rectangle {
                                    color: !win.inMessageList && win.menuIndex === accountEntry.index ? win.panelColor : "transparent"
                                    border.color: !win.inMessageList && win.menuIndex === accountEntry.index ? theme.accent : win.lineColor
                                    radius: Math.min(4, theme.radius)
                                }
                                contentItem: RowLayout {
                                    spacing: 6
                                    Label { text: accountEntry.index === backend.activeAccount ? "*" : " "; color: theme.accent; font.family: "monospace" }
                                    Text {
                                        id: accountLabel; objectName: "accountAddress"
                                        Layout.fillWidth: true
                                        text: accountEntry.modelData.address
                                        textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere
                                        color: theme.foreground; font.family: "monospace"; font.pixelSize: 12
                                    }
                                }
                            }
                        }
                        Label { visible: backend.accounts.length === 0; text: qsTr("No accounts"); opacity: 0.6; font.pixelSize: 12 }
                        Label { text: (win.menuIndex === backend.accounts.length && !win.inMessageList ? "> " : "  ") + qsTr("Inbox"); color: win.menuIndex === backend.accounts.length && !win.inMessageList ? theme.accent : theme.foreground; font.bold: true; font.pixelSize: 13 }
                        Item { Layout.fillHeight: true }
                        Label { text: "// " + qsTr("ACTIONS"); color: theme.accent; font.bold: true; font.pixelSize: 12 }
                        TerminalButton { Layout.fillWidth: true; text: qsTr("Add account"); selected: !win.inMessageList && win.menuIndex === backend.accounts.length + 1; enabled: !backend.busy; onClicked: { win.inMessageList = false; win.menuIndex = backend.accounts.length + 1; account.open() } }
                        TerminalButton { Layout.fillWidth: true; text: qsTr("Refresh"); selected: !win.inMessageList && win.menuIndex === backend.accounts.length + 2; enabled: backend.connected && !backend.busy; onClicked: { win.inMessageList = false; win.menuIndex = backend.accounts.length + 2; backend.refresh() } }
                        TerminalButton { Layout.fillWidth: true; text: qsTr("Compose"); selected: !win.inMessageList && win.menuIndex === backend.accounts.length + 3; enabled: backend.connected && !backend.busy; onClicked: { win.inMessageList = false; win.menuIndex = backend.accounts.length + 3; compose.open() } }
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
                            TerminalButton { objectName: "markAllButton"; text: qsTr("Mark all read"); enabled: backend.connected && !backend.busy; onClicked: markAllDialog.open() }
                            Label { text: backend.connected ? String(backend.messages.length) : "--"; color: theme.foreground; opacity: 0.6 }
                        }
                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.lineColor }
                        Label { Layout.fillWidth: true; visible: backend.error !== ""; text: "! " + backend.error; color: theme.colors.red || theme.accent; wrapMode: Text.Wrap; textFormat: Text.PlainText }
                        Label { Layout.fillWidth: true; visible: backend.unreadOmitted > 0; text: qsTr("More unread messages are not shown."); color: theme.accent; wrapMode: Text.Wrap }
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
                                id: messages; objectName: "messages"; SplitView.preferredWidth: Math.min(330, parent.width * 0.45); clip: true; model: win.visibleMessages
                                spacing: 4
                                onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
                                onCountChanged: if (currentIndex >= 0) Qt.callLater(function() { if (messages.currentIndex >= 0) messages.positionViewAtIndex(messages.currentIndex, ListView.Contain) })
                                delegate: ItemDelegate {
                                    id: messageDelegate
                                    required property var modelData
                                    required property int index
                                    width: ListView.view.width; height: 76
                                    onClicked: { if (!backend.busy) { win.inMessageList = true; messages.currentIndex = index; win.openSelectedMessage() } }
                                    background: Rectangle {
                                        color: messageDelegate.ListView.isCurrentItem ? win.panelColor : "transparent"
                                        border.color: messageDelegate.ListView.isCurrentItem && win.inMessageList && !win.inReader ? theme.accent : win.lineColor
                                    }
                                    contentItem: ColumnLayout {
                                        spacing: 2
                                        RowLayout {
                                            Layout.fillWidth: true; spacing: 7
                                            Rectangle { objectName: "unreadDot"; Layout.preferredWidth: 7; Layout.preferredHeight: 7; radius: width / 2; color: theme.colors.red || theme.accent; visible: modelData.unread === true }
                                            Label { Layout.fillWidth: true; text: modelData.from; elide: Text.ElideRight; font.bold: modelData.unread === true; color: theme.accent; textFormat: Text.PlainText }
                                        }
                                        Label { Layout.fillWidth: true; text: modelData.subject || qsTr("(No subject)"); elide: Text.ElideRight; textFormat: Text.PlainText }
                                        Label { Layout.fillWidth: true; text: modelData.date; elide: Text.ElideRight; opacity: 0.6; font.pixelSize: 11; textFormat: Text.PlainText }
                                    }
                                }
                            }
                            ScrollView {
                                id: reader; objectName: "reader"
                                SplitView.fillWidth: true; clip: true
                                background: Rectangle { color: "transparent"; border.color: win.inReader ? theme.accent : win.lineColor; radius: Math.min(4, theme.radius) }
                                ScrollBar.vertical: ScrollBar {
                                    id: readerBar
                                    stepSize: Math.min(1, 50 / Math.max(50, reader.contentHeight))
                                }
                                TextArea {
                                    objectName: "readerText"
                                    text: backend.body; readOnly: true; wrapMode: TextEdit.Wrap; textFormat: TextEdit.PlainText
                                    selectByMouse: true; font.family: "monospace"; placeholderText: text === "" ? qsTr("Select a message") : ""
                                    onActiveFocusChanged: if (activeFocus && backend.connected && messages.currentIndex >= 0) { win.inMessageList = true; win.inReader = true }
                                    background: Item {}
                                }
                            }
                        }
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true; Layout.preferredHeight: 36; color: win.panelColor; border.color: win.lineColor
                Label { anchors.fill: parent; leftPadding: 14; rightPadding: 14; verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight; text: win.inReader ? qsTr("Up/Down scroll  |  Left back to messages  |  F1 help") : qsTr("Arrow keys navigate  |  Enter select  |  F1 help  |  Ctrl+Q quit"); font.pixelSize: 11; opacity: 0.8 }
            }
        }
    }
    Dialog {
        id: account; objectName: "account"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        closePolicy: Popup.CloseOnEscape
        property string provider: "mailru"
        function moveFocus(direction) {
            const all = [mailRuOption, gmailOption, manualOption, username, password, mailPasswordLink, googlePasswordLink, imap, imapPort, smtp, smtpPort, accountCancel, accountConnect]
            const stops = all.filter(function(control) { return control.visible && control.enabled })
            if (!stops.length) return
            let index = stops.findIndex(function(control) { return control.activeFocus })
            index = index < 0 ? 0 : (index + direction + stops.length) % stops.length
            stops[index].forceActiveFocus()
        }
        function horizontalFocus(direction) {
            let group = [mailRuOption, gmailOption, manualOption]
            if (accountCancel.activeFocus || accountConnect.activeFocus) group = [accountCancel, accountConnect]
            group = group.filter(function(control) { return control.visible && control.enabled })
            const index = group.findIndex(function(control) { return control.activeFocus })
            if (index >= 0) group[(index + direction + group.length) % group.length].forceActiveFocus()
        }
        readonly property bool horizontalNavigation: mailRuOption.activeFocus || gmailOption.activeFocus || manualOption.activeFocus || accountCancel.activeFocus || accountConnect.activeFocus
        readonly property string imapServer: provider === "mailru" ? "imap.mail.ru" : provider === "gmail" ? "imap.gmail.com" : imap.text
        readonly property int imapPortNumber: provider !== "manual" ? 993 : Number(imapPort.text)
        readonly property string smtpServer: provider === "mailru" ? "smtp.mail.ru" : provider === "gmail" ? "smtp.gmail.com" : smtp.text
        readonly property int smtpPortNumber: provider !== "manual" ? 465 : Number(smtpPort.text)
        onOpened: {
            username.text = ""
            password.text = ""
            username.forceActiveFocus()
        }
        Shortcut { sequence: "Up"; enabled: account.opened; onActivated: account.moveFocus(-1) }
        Shortcut { sequence: "Down"; enabled: account.opened; onActivated: account.moveFocus(1) }
        Shortcut { sequence: "Left"; enabled: account.opened && account.horizontalNavigation; onActivated: account.horizontalFocus(-1) }
        Shortcut { sequence: "Right"; enabled: account.opened && account.horizontalNavigation; onActivated: account.horizontalFocus(1) }
        onAccepted: backend.connectAccount(username.text, password.text, imapServer, imapPortNumber, smtpServer, smtpPortNumber)
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            implicitWidth: Math.min(440, win.width - 100); spacing: 10
            Label { text: ">_ " + qsTr("Connect account"); color: theme.accent; font.bold: true; font.pixelSize: 16 }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.lineColor }
            RowLayout {
                TerminalButton { id: mailRuOption; objectName: "mailRuPreset"; text: "Mail.ru"; selected: account.provider === "mailru"; onClicked: account.provider = "mailru" }
                TerminalButton { id: gmailOption; objectName: "gmailPreset"; text: "Gmail"; selected: account.provider === "gmail"; onClicked: account.provider = "gmail" }
                TerminalButton { id: manualOption; objectName: "manualPreset"; text: qsTr("Other provider"); selected: account.provider === "manual"; onClicked: account.provider = "manual" }
                Item { Layout.fillWidth: true }
            }
            TerminalField { id: username; objectName: "username"; Layout.fillWidth: true; placeholderText: qsTr("Email or username") }
            TerminalField { id: password; Layout.fillWidth: true; placeholderText: account.provider !== "manual" ? qsTr("App password") : qsTr("Password or app password"); echoMode: TextInput.Password }
            TerminalButton {
                id: mailPasswordLink; objectName: "mailRuPasswordLink"; Layout.fillWidth: true; visible: account.provider === "mailru"
                text: qsTr("Create a Mail.ru app password")
                onClicked: Qt.openUrlExternally("https://account.mail.ru/user/2-step-auth/passwords/")
            }
            TerminalButton {
                id: googlePasswordLink; objectName: "gmailPasswordLink"; Layout.fillWidth: true; visible: account.provider === "gmail"
                text: qsTr("Create a Google app password")
                onClicked: Qt.openUrlExternally("https://myaccount.google.com/apppasswords")
            }
            Label { Layout.fillWidth: true; visible: account.provider === "gmail"; wrapMode: Text.Wrap; opacity: 0.7; font.pixelSize: 12; text: qsTr("Google requires 2-Step Verification for app passwords.") }
            RowLayout {
                visible: account.provider === "manual"
                TerminalField { id: imap; Layout.fillWidth: true; placeholderText: qsTr("IMAP server") }
                TerminalField { id: imapPort; Layout.preferredWidth: 90; text: "993"; placeholderText: qsTr("Port"); validator: IntValidator { bottom: 1; top: 65535 } }
            }
            RowLayout {
                visible: account.provider === "manual"
                TerminalField { id: smtp; Layout.fillWidth: true; placeholderText: qsTr("SMTP server") }
                TerminalField { id: smtpPort; Layout.preferredWidth: 90; text: "587"; placeholderText: qsTr("Port"); validator: IntValidator { bottom: 1; top: 65535 } }
            }
            Label { Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.7; font.pixelSize: 12; text: qsTr("After a successful login, the account is saved in the system keyring.") }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { id: accountCancel; objectName: "accountCancel"; text: qsTr("Cancel"); onClicked: account.reject() }
                TerminalButton { id: accountConnect; objectName: "accountConnect"; text: qsTr("Connect"); enabled: username.text.trim() !== "" && password.text !== "" && (account.provider !== "manual" || (imap.text.trim() !== "" && smtp.text.trim() !== "" && imapPort.acceptableInput && smtpPort.acceptableInput)); onClicked: account.accept() }
            }
        }
    }
    Dialog {
        id: deleteDialog; objectName: "deleteDialog"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        closePolicy: Popup.CloseOnEscape
        property string messageUid: ""
        property string messageSubject: ""
        onOpened: deleteCancel.forceActiveFocus()
        Shortcut { sequence: "Left"; enabled: deleteDialog.opened; onActivated: deleteCancel.forceActiveFocus() }
        Shortcut { sequence: "Up"; enabled: deleteDialog.opened; onActivated: deleteCancel.forceActiveFocus() }
        Shortcut { sequence: "Right"; enabled: deleteDialog.opened && deleteConfirm.enabled; onActivated: deleteConfirm.forceActiveFocus() }
        Shortcut { sequence: "Down"; enabled: deleteDialog.opened && deleteConfirm.enabled; onActivated: deleteConfirm.forceActiveFocus() }
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            implicitWidth: Math.min(440, win.width - 100); spacing: 12
            Label { text: qsTr("Move message to trash?"); color: theme.accent; font.bold: true; font.pixelSize: 16 }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; text: deleteDialog.messageSubject; textFormat: Text.PlainText; wrapMode: Text.Wrap }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; text: qsTr("The message will be moved to the server's trash."); textFormat: Text.PlainText; wrapMode: Text.Wrap }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { id: deleteCancel; text: qsTr("Cancel"); onClicked: deleteDialog.close() }
                TerminalButton { id: deleteConfirm; objectName: "confirmDelete"; text: qsTr("Move to trash"); enabled: backend.connected && !backend.busy; onClicked: { deleteDialog.close(); backend.deleteMessage(deleteDialog.messageUid) } }
            }
        }
    }
    Dialog {
        id: markAllDialog; objectName: "markAllDialog"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        closePolicy: Popup.CloseOnEscape
        onOpened: markAllCancel.forceActiveFocus()
        Shortcut { sequence: "Left"; enabled: markAllDialog.opened; onActivated: markAllCancel.forceActiveFocus() }
        Shortcut { sequence: "Up"; enabled: markAllDialog.opened; onActivated: markAllCancel.forceActiveFocus() }
        Shortcut { sequence: "Right"; enabled: markAllDialog.opened && markAllConfirm.enabled; onActivated: markAllConfirm.forceActiveFocus() }
        Shortcut { sequence: "Down"; enabled: markAllDialog.opened && markAllConfirm.enabled; onActivated: markAllConfirm.forceActiveFocus() }
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            implicitWidth: Math.min(440, win.width - 100); spacing: 12
            Label { text: qsTr("Mark all as read?"); color: theme.accent; font.bold: true; font.pixelSize: 16 }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; text: qsTr("All unread messages in this inbox will be marked as read on the server."); textFormat: Text.PlainText; wrapMode: Text.Wrap }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; text: backend.accountDetails.username || ""; textFormat: Text.PlainText; elide: Text.ElideRight }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { id: markAllCancel; text: qsTr("Cancel"); onClicked: markAllDialog.close() }
                TerminalButton { id: markAllConfirm; objectName: "confirmMarkAll"; text: qsTr("Mark all read"); enabled: backend.connected && !backend.busy; onClicked: { markAllDialog.close(); backend.markAllRead() } }
            }
        }
    }
    Dialog {
        id: compose; objectName: "compose"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        closePolicy: Popup.NoAutoClose
        onOpened: recipient.forceActiveFocus()
        function moveFocus(direction) {
            const stops = [recipient, subject, draft, composeCancel, composeSend].filter(function(control) { return control.visible && control.enabled })
            if (!stops.length) return
            let index = stops.findIndex(function(control) { return control.activeFocus })
            index = index < 0 ? 0 : (index + direction + stops.length) % stops.length
            stops[index].forceActiveFocus()
        }
        readonly property bool horizontalNavigation: composeCancel.activeFocus || composeSend.activeFocus
        function horizontalFocus(direction) {
            const stops = [composeCancel, composeSend].filter(function(control) { return control.enabled })
            const index = stops.findIndex(function(control) { return control.activeFocus })
            if (index >= 0) stops[(index + direction + stops.length) % stops.length].forceActiveFocus()
        }
        Shortcut { sequence: "Up"; enabled: compose.opened && !draft.activeFocus; onActivated: compose.moveFocus(-1) }
        Shortcut { sequence: "Down"; enabled: compose.opened && !draft.activeFocus; onActivated: compose.moveFocus(1) }
        Shortcut { sequence: "Ctrl+Up"; enabled: compose.opened; onActivated: compose.moveFocus(-1) }
        Shortcut { sequence: "Ctrl+Down"; enabled: compose.opened; onActivated: compose.moveFocus(1) }
        Shortcut { sequence: "Left"; enabled: compose.opened && compose.horizontalNavigation; onActivated: compose.horizontalFocus(-1) }
        Shortcut { sequence: "Right"; enabled: compose.opened && compose.horizontalNavigation; onActivated: compose.horizontalFocus(1) }
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            implicitWidth: Math.min(540, win.width - 100); spacing: 10
            Label { text: ">_ " + qsTr("Compose"); color: theme.accent; font.bold: true; font.pixelSize: 16 }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.lineColor }
            Label { Layout.fillWidth: true; visible: backend.error !== ""; text: backend.error; color: theme.colors.red || theme.accent; wrapMode: Text.Wrap; textFormat: Text.PlainText }
            TerminalField { id: recipient; objectName: "recipient"; Layout.fillWidth: true; placeholderText: qsTr("To") }
            TerminalField { id: subject; objectName: "subject"; Layout.fillWidth: true; placeholderText: qsTr("Subject") }
            ScrollView {
                Layout.fillWidth: true; Layout.preferredHeight: 200
                TextArea { id: draft; objectName: "draft"; placeholderText: qsTr("Message"); wrapMode: TextEdit.Wrap; font.family: "monospace"; selectByMouse: true; background: Rectangle { color: theme.background; border.color: draft.activeFocus ? theme.accent : win.lineColor } }
            }
            Label { Layout.fillWidth: true; text: qsTr("Tab or Ctrl+Up/Down moves between fields"); opacity: 0.7; font.pixelSize: 12; wrapMode: Text.Wrap }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { id: composeCancel; objectName: "composeCancel"; text: qsTr("Cancel"); onClicked: compose.close() }
                TerminalButton { id: composeSend; objectName: "composeSend"; text: qsTr("Send"); enabled: !backend.busy && recipient.text.trim() !== ""; onClicked: backend.send(recipient.text, subject.text, draft.text) }
            }
        }
    }
    // While the window is active, verify the server and retry transient failures.
    Timer {
        interval: 60000; repeat: true
        running: win.active && backend.hasAccount && (backend.connected || backend.retryable) && !account.opened && !compose.opened && !deleteDialog.opened && !markAllDialog.opened
        onTriggered: if (!backend.busy) backend.refresh()
    }
    Connections { target: backend; function onAccountsChanged() { if (backend.activeAccount >= 0) win.menuIndex = backend.activeAccount; else win.menuIndex = Math.min(win.menuIndex, backend.accounts.length + 3) } }
    Connections { target: backend; function onChanged() { if (!backend.connected) { win.inReader = false; win.inMessageList = false } } }
    Connections { target: backend; function onMessagesChanged() { win.syncMessages() } }
    Connections { target: backend; function onSent() { compose.close(); recipient.clear(); subject.clear(); draft.clear() } }
    Popup {
        id: help; objectName: "help"; anchors.centerIn: Overlay.overlay; modal: true; focus: true; padding: 24
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            Label { text: ">_ " + qsTr("Keyboard shortcuts"); color: theme.accent; font.bold: true }
            Label { text: qsTr("Arrow keys — navigate; Enter or Right — open") }
            Label { text: qsTr("In a message: Up/Down — scroll; Left — back") }
            Label { text: qsTr("In dialogs: Up/Down — move; Left/Right — buttons") }
            Label { text: qsTr("Ctrl+O — connect account") }
            Label { text: qsTr("Ctrl+R — refresh inbox") }
            Label { text: qsTr("Ctrl+N — compose") }
            Label { text: qsTr("Delete / Backspace — move message to trash") }
            Label { text: qsTr("Ctrl+Shift+R — mark all as read") }
            Label { text: qsTr("F1 — show or hide shortcuts") }
            Label { text: qsTr("Ctrl+Q — quit") }
        }
    }
}
