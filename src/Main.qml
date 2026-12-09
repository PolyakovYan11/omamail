import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Controls.Material
import QtQuick.Dialogs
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
    property bool allowWindowClose: false
    onClosing: function(close) {
        if (!allowWindowClose && compose.opened && compose.hasDraft()) {
            close.accepted = false
            quitDraftDialog.open()
        }
    }
    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color lineColor: theme.colors.selection || theme.foreground
    readonly property color panelColor: theme.colors.lighter_background || theme.background

    component TerminalButton: Button {
        id: control
        property bool selected: false
        implicitHeight: 36
        Layout.minimumWidth: 0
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
            color: theme.foreground
            opacity: control.enabled ? 1 : 0.55
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }
    component TerminalField: Basic.TextField {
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
        if (nextIndex < 0 && previousUid !== "") { win.inReader = false; backend.clearMessage() }
        if (nextIndex < 0 && updated.length > 0) nextIndex = Math.max(0, Math.min(previousIndex, updated.length - 1))
        visibleMessages = updated
        messages.currentIndex = nextIndex
        if (nextIndex >= 0) Qt.callLater(function() { if (messages.currentIndex >= 0) messages.positionViewAtIndex(messages.currentIndex, ListView.Contain) })
    }
    property int menuIndex: 0
    property bool inMessageList: false
    property bool inReader: false
    property string pendingCompose: ""
    property string savedNotice: ""
    function formatMailDate(value) {
        // The translator changes Qt's default locale when the language changes.
        const language = translator.language
        const parsed = new Date(String(value || ""))
        return isNaN(parsed.getTime()) ? String(value || "") : parsed.toLocaleString(Qt.locale(), Locale.ShortFormat)
    }
    readonly property real readerScrollPosition: readerBar.position
    readonly property bool navigating: !account.opened && !compose.opened && !help.opened && !deleteDialog.opened && !markAllDialog.opened && !searchDialog.opened && !moveDialog.opened && !removeAccountDialog.opened && !quitDraftDialog.opened && !replaceKeyringDialog.opened
    readonly property int accountCount: backend.accounts.length
    readonly property int folderCount: backend.folders.length
    // Menu order: the accounts, then the folders of the active account, then
    // the three actions.
    readonly property int actionOffset: accountCount + folderCount
    function menuEnabled(index) {
        if (backend.busy || index < 0 || index >= actionOffset + 3) return false
        if (index < accountCount) return true
        if (index < actionOffset) return backend.connected
        return index === actionOffset || backend.connected
    }
    function moveMenu(direction) {
        const total = actionOffset + 3
        let next = Math.min(menuIndex, total - 1)
        for (let i = 0; i < total; ++i) {
            next = (next + direction + total) % total
            if (menuEnabled(next)) {
                menuIndex = next
                if (next < accountCount) accountsView.positionViewAtIndex(next, ListView.Contain)
                else if (next < actionOffset) foldersView.positionViewAtIndex(next - accountCount, ListView.Contain)
                Qt.callLater(function() {
                    const target = next < accountCount ? accountsView : next < actionOffset ? foldersView : next === actionOffset ? sideAdd : next === actionOffset + 1 ? sideRefresh : sideCompose
                    sideScroll.reveal(target)
                })
                return
            }
        }
    }
    function openSelectedMessage() {
        const index = messages.currentIndex
        if (backend.busy || !backend.connected || index < 0 || index >= visibleMessages.length) return
        pendingCompose = ""
        readerBar.position = 0
        inReader = true
        backend.read(visibleMessages[index].uid)
    }
    function selectedUid() {
        const index = messages.currentIndex
        return index >= 0 && index < visibleMessages.length ? visibleMessages[index].uid : ""
    }
    function selectedEntry() {
        const index = messages.currentIndex
        return index >= 0 && index < visibleMessages.length ? visibleMessages[index] : null
    }
    function composeFromMessage(kind) {
        if (backend.busy || !backend.connected) return
        const uid = selectedUid()
        if (uid === "") return
        if (backend.messageDetails.uid !== undefined && String(backend.messageDetails.uid) === String(uid)) {
            compose.openFor(kind)
            return
        }
        pendingCompose = kind
        if (inReader) backend.read(uid)
        else { openSelectedMessage(); pendingCompose = kind }
    }
    function openMove() {
        const uid = selectedUid()
        if (uid === "" || backend.busy || !backend.connected) return
        moveDialog.openFor(uid)
    }
    function archiveSelected() {
        const uid = selectedUid()
        if (uid === "" || backend.busy || !backend.connected) return
        let target = ""
        for (let i = 0; i < backend.folders.length; ++i)
            if (backend.folders[i].special === "archive") { target = backend.folders[i].name; break }
        if (target !== "" && target !== backend.folder) backend.moveMessage(uid, target)
        else openMove()
    }
    function toggleRead() {
        const entry = selectedEntry()
        if (!entry) return
        backend.setFlag(entry.uid, "seen", entry.unread === true)
    }
    function toggleFlag() {
        const entry = selectedEntry()
        if (!entry) return
        backend.setFlag(entry.uid, "flagged", entry.flagged !== true)
    }
    function restoreFocus() {
        if (compose.opened) { recipient.forceActiveFocus(); return }
        if (account.opened) { username.forceActiveFocus(); return }
        if (searchDialog.opened) { searchInput.forceActiveFocus(); return }
        if (inMessageList) messages.forceActiveFocus()
        else win.contentItem.forceActiveFocus()
    }
    function requestAccountRemoval(index) {
        if (backend.busy || index < 0 || index >= backend.accounts.length) return
        removeAccountDialog.accountIndex = index
        removeAccountDialog.accountAddress = String(backend.accounts[index].address || "")
        removeAccountDialog.accountSnapshot = JSON.stringify(backend.accounts)
        removeAccountDialog.targetValid = true
        removeAccountDialog.open()
    }
    function activateSelection() {
        if (inReader) return
        if (inMessageList) {
            openSelectedMessage()
        } else if (menuEnabled(menuIndex)) {
            if (menuIndex < accountCount) {
                inReader = false; backend.selectAccount(menuIndex)
            } else if (menuIndex < actionOffset) {
                inReader = false; inMessageList = false
                backend.selectFolder(backend.folders[menuIndex - accountCount].name)
            } else if (menuIndex === actionOffset) account.open()
            else if (menuIndex === actionOffset + 1) backend.refresh()
            else if (menuIndex === actionOffset + 2) compose.openFor("new")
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
    Shortcut { sequence: "Ctrl+Shift+R"; enabled: win.navigating && backend.connected && !backend.busy && backend.searchQuery === ""; onActivated: markAllDialog.open() }
    Shortcut { sequence: "Ctrl+F"; enabled: win.navigating && backend.connected && !backend.busy; onActivated: searchDialog.open() }
    Shortcut { sequence: "Escape"; enabled: win.navigating && backend.searchQuery !== ""; onActivated: backend.clearSearch() }
    readonly property bool messageShortcuts: win.navigating && backend.connected && !backend.busy && (win.inMessageList || win.inReader)
    Shortcut { sequence: "R"; enabled: win.messageShortcuts; onActivated: win.composeFromMessage("reply") }
    Shortcut { sequence: "G"; enabled: win.messageShortcuts; onActivated: win.composeFromMessage("replyAll") }
    Shortcut { sequence: "F"; enabled: win.messageShortcuts; onActivated: win.composeFromMessage("forward") }
    Shortcut { sequence: "M"; enabled: win.messageShortcuts; onActivated: win.openMove() }
    Shortcut { sequence: "A"; enabled: win.messageShortcuts; onActivated: win.archiveSelected() }
    Shortcut { sequence: "U"; enabled: win.messageShortcuts; onActivated: win.toggleRead() }
    Shortcut { sequence: "S"; enabled: win.messageShortcuts; onActivated: win.toggleFlag() }
    function requestDelete() {
        const index = messages.currentIndex
        if (index < 0 || index >= visibleMessages.length || backend.busy) return
        deleteDialog.messageUid = visibleMessages[index].uid
        deleteDialog.messageSubject = visibleMessages[index].subject || qsTr("(No subject)")
        deleteDialog.open()
    }

    Shortcut { sequence: "Ctrl+Q"; context: Qt.ApplicationShortcut; onActivated: win.close() }
    Shortcut { sequence: "F1"; enabled: win.navigating || help.opened; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+O"; enabled: !backend.busy && win.navigating; onActivated: account.open() }
    Shortcut { sequence: "Ctrl+R"; enabled: backend.hasAccount && !backend.busy && win.navigating; onActivated: backend.reconnect() }
    Shortcut { sequence: "Ctrl+N"; enabled: backend.connected && !backend.busy && win.navigating; onActivated: compose.openFor("new") }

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
                    RowLayout {
                        LayoutMirroring.enabled: false; LayoutMirroring.childrenInherit: true
                        Label { text: ">_"; color: theme.accent; font.bold: true; font.pixelSize: 20 }
                        Label { text: "OMAMAIL"; color: theme.foreground; font.bold: true; font.pixelSize: 16; font.letterSpacing: 1 }
                        Label { text: " / " + qsTr("mail client"); color: theme.foreground; opacity: 0.55; font.pixelSize: 12 }
                    }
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
                    Flickable {
                        id: sideScroll; objectName: "sideScroll"; anchors.fill: parent; anchors.margins: 14
                        clip: true; contentWidth: width; contentHeight: sideColumn.implicitHeight
                        function reveal(item) {
                            const top = item.mapToItem(sideColumn, 0, 0).y
                            if (top < contentY) contentY = Math.max(0, top)
                            else if (top + item.height > contentY + height) contentY = Math.min(Math.max(0, contentHeight - height), top + item.height - height)
                        }
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                    ColumnLayout {
                        id: sideColumn
                        width: parent.width; spacing: 10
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
                                    TerminalButton {
                                        text: "×"; Layout.preferredWidth: 36; Layout.maximumWidth: 36; implicitHeight: 28; padding: 0
                                        Accessible.name: qsTr("Remove account")
                                        ToolTip.visible: hovered; ToolTip.text: qsTr("Remove account")
                                        onClicked: win.requestAccountRemoval(accountEntry.index)
                                    }
                                }
                            }
                        }
                        Label { visible: backend.accounts.length === 0; text: qsTr("No accounts"); opacity: 0.6; font.pixelSize: 12 }
                        Label { text: "// " + qsTr("FOLDERS"); color: theme.accent; font.bold: true; font.pixelSize: 12 }
                        ListView {
                            id: foldersView; objectName: "foldersView"
                            Layout.fillWidth: true; Layout.preferredHeight: Math.max(60, Math.min(contentHeight, 160))
                            clip: true; spacing: 2; model: backend.folders
                            delegate: ItemDelegate {
                                id: folderEntry
                                required property int index
                                required property var modelData
                                objectName: "folderEntry"
                                width: ListView.view.width
                                height: Math.max(30, folderLabel.implicitHeight + 8)
                                enabled: !backend.busy && backend.connected
                                onClicked: {
                                    win.inReader = false; win.inMessageList = false
                                    win.menuIndex = win.accountCount + folderEntry.index
                                    backend.selectFolder(folderEntry.modelData.name)
                                }
                                background: Rectangle {
                                    color: !win.inMessageList && win.menuIndex === win.accountCount + folderEntry.index ? win.panelColor : "transparent"
                                    border.color: !win.inMessageList && win.menuIndex === win.accountCount + folderEntry.index ? theme.accent : win.lineColor
                                    radius: Math.min(4, theme.radius)
                                }
                                contentItem: RowLayout {
                                    spacing: 6
                                    Label { text: folderEntry.modelData.name === backend.folder ? "*" : " "; color: theme.accent; font.family: "monospace" }
                                    Text {
                                        id: folderLabel; objectName: "folderLabel"
                                        Layout.fillWidth: true
                                        text: folderEntry.modelData.label
                                        textFormat: Text.PlainText; elide: Text.ElideRight
                                        color: theme.foreground; font.family: "monospace"; font.pixelSize: 12
                                    }
                                }
                            }
                        }
                        Label { text: "// " + qsTr("ACTIONS"); color: theme.accent; font.bold: true; font.pixelSize: 12 }
                        TerminalButton { id: sideAdd; Layout.fillWidth: true; text: qsTr("Add account"); selected: !win.inMessageList && win.menuIndex === win.actionOffset; enabled: !backend.busy; onClicked: { win.inMessageList = false; win.menuIndex = win.actionOffset; account.open() } }
                        TerminalButton { id: sideRefresh; Layout.fillWidth: true; text: qsTr("Refresh"); selected: !win.inMessageList && win.menuIndex === win.actionOffset + 1; enabled: backend.connected && !backend.busy; onClicked: { win.inMessageList = false; win.menuIndex = win.actionOffset + 1; backend.refresh() } }
                        TerminalButton { id: sideCompose; Layout.fillWidth: true; text: qsTr("Compose"); selected: !win.inMessageList && win.menuIndex === win.actionOffset + 2; enabled: backend.connected && !backend.busy; onClicked: { win.inMessageList = false; win.menuIndex = win.actionOffset + 2; compose.openFor("new") } }
                    }
                    }
                }
                Rectangle {
                    Layout.fillWidth: true; Layout.fillHeight: true
                    color: "transparent"; border.color: win.lineColor
                    ColumnLayout {
                        anchors.fill: parent; anchors.margins: 14; spacing: 10
                        RowLayout {
                            Layout.fillWidth: true
                            Label { objectName: "folderTitle"; Layout.fillWidth: true; text: "// " + (backend.searchQuery !== "" ? qsTr("SEARCH: %1").arg(backend.searchQuery) : (backend.folderLabel || qsTr("INBOX"))).toUpperCase(); color: theme.accent; font.bold: true; font.pixelSize: 12; elide: Text.ElideRight; textFormat: Text.PlainText }
                            TerminalButton { objectName: "markAllButton"; visible: backend.searchQuery === ""; text: qsTr("Mark all read"); enabled: backend.connected && !backend.busy; onClicked: markAllDialog.open() }
                            TerminalButton { objectName: "clearSearchButton"; visible: backend.searchQuery !== ""; text: qsTr("Clear search"); enabled: backend.connected && !backend.busy; onClicked: backend.clearSearch() }
                            Label { text: backend.connected ? String(backend.messages.length) : "--"; color: theme.foreground; opacity: 0.6 }
                        }
                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.lineColor }
                        Label { Layout.fillWidth: true; visible: backend.error !== ""; text: "! " + backend.error; color: theme.colors.red || theme.accent; wrapMode: Text.Wrap; textFormat: Text.PlainText }
                        Label { Layout.fillWidth: true; visible: backend.messagesMissing > 0; text: qsTr("%n messages could not be loaded.", "", backend.messagesMissing); color: theme.accent; wrapMode: Text.Wrap }
                        Label { Layout.fillWidth: true; visible: backend.searchIncomplete; text: qsTr("Not all search results are shown."); color: theme.accent; wrapMode: Text.Wrap }
                        TerminalButton {
                            objectName: "replaceKeyringButton"; visible: backend.corruptKeyring === true
                            enabled: !backend.busy && backend.activeAccount >= 0
                            text: qsTr("Replace damaged keyring")
                            onClicked: replaceKeyringDialog.open()
                        }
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
                                Label {
                                    objectName: "emptyMessages"; anchors.centerIn: parent
                                    width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                                    visible: messages.count === 0 && !backend.busy
                                    text: backend.searchQuery !== "" ? qsTr("No search results.") : qsTr("This folder is empty.")
                                    opacity: 0.7
                                }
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
                                            Label { visible: modelData.flagged === true; text: "★"; color: theme.accent; font.pixelSize: 12 }
                                            Label { Layout.fillWidth: true; text: modelData.from; elide: Text.ElideRight; font.bold: modelData.unread === true; color: theme.accent; textFormat: Text.PlainText }
                                        }
                                        Label { Layout.fillWidth: true; text: modelData.subject || qsTr("(No subject)"); elide: Text.ElideRight; textFormat: Text.PlainText }
                                        Label { Layout.fillWidth: true; text: win.formatMailDate(modelData.date); elide: Text.ElideRight; opacity: 0.6; font.pixelSize: 11; textFormat: Text.PlainText }
                                    }
                                }
                            }
                            Item {
                                SplitView.fillWidth: true; SplitView.minimumWidth: 160
                                ColumnLayout {
                                    anchors.fill: parent; spacing: 4
                                    ScrollView {
                                        Layout.fillWidth: true; Layout.preferredWidth: 1
                                        Layout.preferredHeight: Math.min(100, headerText.implicitHeight + 12)
                                        visible: backend.messageDetails.uid !== undefined
                                        clip: true
                                        Basic.TextArea {
                                            id: headerText; objectName: "readerHeaders"
                                            readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap; textFormat: TextEdit.PlainText
                                            text: qsTr("From: %1").arg(backend.messageDetails.from || "") + "\n"
                                                + qsTr("To: %1").arg((backend.messageDetails.to || []).join(", ")) + "\n"
                                                + qsTr("Cc: %1").arg((backend.messageDetails.cc || []).join(", ")) + "\n"
                                                + qsTr("Subject: %1").arg(backend.messageDetails.subject || "") + "\n"
                                                + qsTr("Date: %1").arg(win.formatMailDate(backend.messageDetails.date || ""))
                                            background: Item {}
                                        }
                                    }
                                    Rectangle {
                                        id: attachmentPanel; objectName: "attachmentPanel"
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: Math.min(attachmentList.count * 26, 78) + 6
                                        visible: attachmentList.count > 0
                                        color: win.panelColor; border.color: theme.accent; radius: Math.min(4, theme.radius)
                                        ListView {
                                            id: attachmentList; objectName: "attachmentList"
                                            anchors.fill: parent; anchors.margins: 3
                                            clip: true; spacing: 2
                                            model: backend.messageDetails.attachments || []
                                            delegate: ItemDelegate {
                                                id: attachmentEntry
                                                required property var modelData
                                                width: ListView.view.width; height: 25
                                                ToolTip.visible: hovered
                                                ToolTip.text: qsTr("Save attachment")
                                                onClicked: {
                                                    saveAttachmentDialog.attachmentUid = String(backend.messageDetails.uid || "")
                                                    saveAttachmentDialog.attachmentIndex = modelData.index
                                                    saveAttachmentDialog.attachmentName = modelData.filename
                                                    saveAttachmentDialog.open()
                                                }
                                                background: Rectangle { color: attachmentEntry.hovered ? win.panelColor : "transparent"; radius: Math.min(3, theme.radius) }
                                                contentItem: Label {
                                                    text: "📎 " + modelData.filename + "  ·  " + (modelData.size < 1024 ? qsTr("%1 B").arg(modelData.size) : modelData.size >= 1048576 ? qsTr("%1 MB").arg((modelData.size / 1048576).toFixed(1)) : qsTr("%1 KB").arg(Math.round(modelData.size / 1024)))
                                                    elide: Text.ElideMiddle; font.family: "monospace"; font.pixelSize: 11; color: theme.foreground
                                                    textFormat: Text.PlainText
                                                }
                                            }
                                        }
                                    }
                                    ScrollView {
                                        id: reader; objectName: "reader"
                                        Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                                        background: Rectangle { color: "transparent"; border.color: win.inReader ? theme.accent : win.lineColor; radius: Math.min(4, theme.radius) }
                                        ScrollBar.vertical: ScrollBar {
                                            id: readerBar
                                            stepSize: Math.min(1, 50 / Math.max(50, reader.contentHeight))
                                        }
                                        Basic.TextArea {
                                            id: readerText; objectName: "readerText"
                                            text: backend.body; readOnly: true; wrapMode: TextEdit.Wrap; textFormat: TextEdit.PlainText
                                            placeholderText: qsTr("Select a message"); placeholderTextColor: theme.foreground
                                            topPadding: 8; leftPadding: 10; rightPadding: 10; bottomPadding: 8
                                            selectByMouse: true; font.family: "monospace"
                                            onActiveFocusChanged: if (activeFocus && backend.connected && backend.messageDetails.uid !== undefined) { win.inMessageList = true; win.inReader = true }
                                            background: Item {}
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true; Layout.preferredHeight: 36; color: win.panelColor; border.color: win.lineColor
                Label { anchors.fill: parent; leftPadding: 14; rightPadding: 14; verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight; text: win.savedNotice !== "" ? win.savedNotice : (win.inReader ? qsTr("Up/Down scroll  |  Left back to messages  |  F1 help") : qsTr("Arrow keys navigate  |  Enter select  |  F1 help  |  Ctrl+Q quit")); font.pixelSize: 11; opacity: 0.8 }
            }
        }
    }
    Dialog {
        id: account; objectName: "account"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        Overlay.modal: Rectangle { color: "#cc08080c" }
        width: Math.min(520, win.width - 24)
        closePolicy: Popup.CloseOnEscape
        property string provider: "mailru"
        property string smtpSecurity: ""
        function moveFocus(direction) {
            const all = [mailRuOption, gmailOption, yandexOption, manualOption, username, password, mailPasswordLink, googlePasswordLink, yandexPasswordLink, imap, imapPort, smtp, smtpPort, fromAddress, securityAuto, securitySsl, securityStarttls, accountCancel, accountConnect]
            const stops = all.filter(function(control) { return control.visible && control.enabled })
            if (!stops.length) return
            let index = stops.findIndex(function(control) { return control.activeFocus })
            index = index < 0 ? 0 : (index + direction + stops.length) % stops.length
            stops[index].forceActiveFocus()
            Qt.callLater(function() { accountScroll.reveal(stops[index]) })
        }
        function horizontalFocus(direction) {
            let group = [mailRuOption, gmailOption, yandexOption, manualOption]
            if (securityAuto.activeFocus || securitySsl.activeFocus || securityStarttls.activeFocus) group = [securityAuto, securitySsl, securityStarttls]
            if (accountCancel.activeFocus || accountConnect.activeFocus) group = [accountCancel, accountConnect]
            group = group.filter(function(control) { return control.visible && control.enabled })
            const index = group.findIndex(function(control) { return control.activeFocus })
            if (index >= 0) group[(index + direction + group.length) % group.length].forceActiveFocus()
        }
        readonly property bool horizontalNavigation: mailRuOption.activeFocus || gmailOption.activeFocus || yandexOption.activeFocus || manualOption.activeFocus || accountCancel.activeFocus || accountConnect.activeFocus || securityAuto.activeFocus || securitySsl.activeFocus || securityStarttls.activeFocus
        readonly property var presets: ({
            "mailru": { imap: "imap.mail.ru", smtp: "smtp.mail.ru" },
            "gmail": { imap: "imap.gmail.com", smtp: "smtp.gmail.com" },
            "yandex": { imap: "imap.yandex.ru", smtp: "smtp.yandex.ru" }
        })
        readonly property var preset: presets[provider] || null
        readonly property string imapServer: preset ? preset.imap : imap.text
        readonly property int imapPortNumber: preset ? 993 : Number(imapPort.text)
        readonly property string smtpServer: preset ? preset.smtp : smtp.text
        readonly property int smtpPortNumber: preset ? 465 : Number(smtpPort.text)
        onOpened: {
            username.text = ""
            password.text = ""
            fromAddress.text = ""
            account.smtpSecurity = ""
            username.forceActiveFocus()
        }
        onClosed: win.restoreFocus()
        Shortcut { sequence: "Up"; enabled: account.opened; onActivated: account.moveFocus(-1) }
        Shortcut { sequence: "Down"; enabled: account.opened; onActivated: account.moveFocus(1) }
        Shortcut { sequence: "Left"; enabled: account.opened && account.horizontalNavigation; onActivated: account.horizontalFocus(-1) }
        Shortcut { sequence: "Right"; enabled: account.opened && account.horizontalNavigation; onActivated: account.horizontalFocus(1) }
        onAccepted: backend.connectAccount(username.text.trim(), password.text, imapServer.trim(), imapPortNumber, smtpServer.trim(), smtpPortNumber, fromAddress.text.trim(), account.smtpSecurity)
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        Flickable {
            id: accountScroll; objectName: "accountScroll"
            implicitWidth: account.availableWidth
            implicitHeight: Math.min(accountFields.implicitHeight, Math.max(40, win.height - account.padding * 2 - 24))
            contentWidth: width; contentHeight: accountFields.implicitHeight; clip: true
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            function reveal(item) {
                const top = item.mapToItem(accountFields, 0, 0).y
                if (top < contentY) contentY = Math.max(0, top)
                else if (top + item.height > contentY + height) contentY = Math.min(Math.max(0, contentHeight - height), top + item.height - height)
            }
        ColumnLayout {
            id: accountFields; width: accountScroll.width; spacing: 10
            LayoutMirroring.enabled: win.rightToLeft; LayoutMirroring.childrenInherit: true
            Label { text: ">_ " + qsTr("Connect account"); color: theme.accent; font.bold: true; font.pixelSize: 16 }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.lineColor }
            Flow {
                Layout.fillWidth: true
                spacing: 8
                TerminalButton { id: mailRuOption; objectName: "mailRuPreset"; text: "Mail.ru"; selected: account.provider === "mailru"; onClicked: account.provider = "mailru" }
                TerminalButton { id: gmailOption; objectName: "gmailPreset"; text: "Gmail"; selected: account.provider === "gmail"; onClicked: account.provider = "gmail" }
                TerminalButton { id: yandexOption; objectName: "yandexPreset"; text: qsTr("Yandex"); selected: account.provider === "yandex"; onClicked: account.provider = "yandex" }
                TerminalButton { id: manualOption; objectName: "manualPreset"; text: qsTr("Other provider"); selected: account.provider === "manual"; onClicked: account.provider = "manual" }
            }
            TerminalField { id: username; objectName: "username"; Layout.fillWidth: true; Layout.preferredWidth: 1; placeholderText: qsTr("Email or username"); onAccepted: if (accountConnect.enabled) account.accept() }
            TerminalField { id: password; Layout.fillWidth: true; Layout.preferredWidth: 1; placeholderText: account.provider !== "manual" ? qsTr("App password") : qsTr("Password or app password"); echoMode: TextInput.Password; onAccepted: if (accountConnect.enabled) account.accept() }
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
            TerminalButton {
                id: yandexPasswordLink; objectName: "yandexPasswordLink"; Layout.fillWidth: true; visible: account.provider === "yandex"
                text: qsTr("Create a Yandex app password")
                onClicked: Qt.openUrlExternally("https://id.yandex.ru/security/app-passwords")
            }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; visible: account.provider === "gmail"; wrapMode: Text.Wrap; opacity: 0.7; font.pixelSize: 12; text: qsTr("Google requires 2-Step Verification for app passwords.") }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; visible: account.provider === "yandex"; wrapMode: Text.Wrap; opacity: 0.7; font.pixelSize: 12; text: qsTr("In Yandex Mail, enable IMAP access for mail clients and allow app passwords.") }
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
            TerminalField { id: fromAddress; objectName: "fromAddress"; Layout.fillWidth: true; Layout.preferredWidth: 1; placeholderText: qsTr("Sender email (optional)"); onAccepted: if (accountConnect.enabled) account.accept() }
            RowLayout {
                visible: account.provider === "manual"
                spacing: 4
                Label { text: qsTr("Encryption"); color: theme.foreground; opacity: 0.7; font.pixelSize: 12 }
                // A Flow wraps onto a second line instead of widening the dialog.
                Flow {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    spacing: 4
                    TerminalButton { id: securityAuto; objectName: "securityAuto"; text: qsTr("Auto"); selected: account.smtpSecurity === ""; onClicked: account.smtpSecurity = "" }
                    TerminalButton { id: securitySsl; objectName: "securitySsl"; text: qsTr("SSL/TLS"); selected: account.smtpSecurity === "ssl"; onClicked: account.smtpSecurity = "ssl" }
                    TerminalButton { id: securityStarttls; objectName: "securityStarttls"; text: qsTr("STARTTLS"); selected: account.smtpSecurity === "starttls"; onClicked: account.smtpSecurity = "starttls" }
                }
            }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; wrapMode: Text.Wrap; opacity: 0.7; font.pixelSize: 12; text: qsTr("After a successful login, the account is saved in the system keyring.") }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { id: accountCancel; objectName: "accountCancel"; text: qsTr("Cancel"); onClicked: account.reject() }
                TerminalButton { id: accountConnect; objectName: "accountConnect"; text: qsTr("Connect"); enabled: username.text.trim() !== "" && password.text !== "" && (account.provider !== "manual" || (imap.text.trim() !== "" && smtp.text.trim() !== "" && imapPort.acceptableInput && smtpPort.acceptableInput)); onClicked: account.accept() }
            }
        }
        }
    }
    Dialog {
        id: deleteDialog; objectName: "deleteDialog"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        Overlay.modal: Rectangle { color: "#cc08080c" }
        width: Math.min(480, win.width - 24)
        closePolicy: Popup.CloseOnEscape
        property string messageUid: ""
        property string messageSubject: ""
        onOpened: deleteCancel.forceActiveFocus()
        onClosed: win.restoreFocus()
        Shortcut { sequence: "Left"; enabled: deleteDialog.opened; onActivated: deleteCancel.forceActiveFocus() }
        Shortcut { sequence: "Up"; enabled: deleteDialog.opened; onActivated: deleteCancel.forceActiveFocus() }
        Shortcut { sequence: "Right"; enabled: deleteDialog.opened && deleteConfirm.enabled; onActivated: deleteConfirm.forceActiveFocus() }
        Shortcut { sequence: "Down"; enabled: deleteDialog.opened && deleteConfirm.enabled; onActivated: deleteConfirm.forceActiveFocus() }
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            spacing: 12
            LayoutMirroring.enabled: win.rightToLeft; LayoutMirroring.childrenInherit: true
            Item { Layout.preferredWidth: Math.max(0, deleteDialog.availableWidth); Layout.preferredHeight: 0 }
            Label { text: backend.folderSpecial === "trash" ? qsTr("Delete message permanently?") : qsTr("Move message to trash?"); color: theme.accent; font.bold: true; font.pixelSize: 16; Layout.fillWidth: true; Layout.preferredWidth: 1; wrapMode: Text.Wrap }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; text: deleteDialog.messageSubject; textFormat: Text.PlainText; wrapMode: Text.Wrap }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; text: backend.folderSpecial === "trash" ? qsTr("The message will be deleted from the server permanently.") : qsTr("The message will be moved to the server's trash."); textFormat: Text.PlainText; wrapMode: Text.Wrap }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { id: deleteCancel; text: qsTr("Cancel"); onClicked: deleteDialog.close() }
                TerminalButton { id: deleteConfirm; objectName: "confirmDelete"; text: backend.folderSpecial === "trash" ? qsTr("Delete") : qsTr("Move to trash"); enabled: backend.connected && !backend.busy; onClicked: { deleteDialog.close(); backend.deleteMessage(deleteDialog.messageUid, backend.folderSpecial === "trash") } }
            }
        }
    }
    Dialog {
        id: markAllDialog; objectName: "markAllDialog"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        Overlay.modal: Rectangle { color: "#cc08080c" }
        width: Math.min(480, win.width - 24)
        closePolicy: Popup.CloseOnEscape
        onOpened: markAllCancel.forceActiveFocus()
        onClosed: win.restoreFocus()
        Shortcut { sequence: "Left"; enabled: markAllDialog.opened; onActivated: markAllCancel.forceActiveFocus() }
        Shortcut { sequence: "Up"; enabled: markAllDialog.opened; onActivated: markAllCancel.forceActiveFocus() }
        Shortcut { sequence: "Right"; enabled: markAllDialog.opened && markAllConfirm.enabled; onActivated: markAllConfirm.forceActiveFocus() }
        Shortcut { sequence: "Down"; enabled: markAllDialog.opened && markAllConfirm.enabled; onActivated: markAllConfirm.forceActiveFocus() }
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            spacing: 12
            LayoutMirroring.enabled: win.rightToLeft; LayoutMirroring.childrenInherit: true
            Item { Layout.preferredWidth: Math.max(0, markAllDialog.availableWidth); Layout.preferredHeight: 0 }
            Label { text: qsTr("Mark all as read?"); color: theme.accent; font.bold: true; font.pixelSize: 16; Layout.fillWidth: true; Layout.preferredWidth: 1; wrapMode: Text.Wrap }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; text: qsTr("All unread messages in this folder will be marked as read on the server."); textFormat: Text.PlainText; wrapMode: Text.Wrap }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; text: backend.accountDetails.username || ""; textFormat: Text.PlainText; elide: Text.ElideRight }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { id: markAllCancel; text: qsTr("Cancel"); onClicked: markAllDialog.close() }
                TerminalButton { id: markAllConfirm; objectName: "confirmMarkAll"; text: qsTr("Mark all read"); enabled: backend.connected && !backend.busy; onClicked: { markAllDialog.close(); backend.markAllRead() } }
            }
        }
    }
    Dialog {
        id: compose; objectName: "compose"; anchors.centerIn: Overlay.overlay; modal: true
        Overlay.modal: Rectangle { color: "#cc08080c" }
        padding: win.height < 360 ? 8 : 12
        closePolicy: Popup.CloseOnEscape
        // The dialog follows the window instead of keeping a fixed width.
        width: Math.min(720, win.width - 24)
        property string mode: "new"
        property string inReplyTo: ""
        property string references: ""
        property var attachments: []
        property var forwardedAttachments: []
        property string forwardUid: ""
        property string forwardFolder: ""
        property string sourceAccount: ""
        readonly property string currentAccount: JSON.stringify(backend.accountDetails || {})
        property bool showCc: false
        function hasDraft() {
            return recipient.text !== "" || ccField.text !== "" || bccField.text !== "" || subject.text !== "" || draft.text !== "" || attachments.length > 0 || forwardedAttachments.length > 0
        }
        function addAttachments(files) { attachments = attachments.concat(Array.from(files)) }
        function removeAttachment(index) {
            if (index < 0 || index >= forwardedAttachments.length + attachments.length) return
            if (index < forwardedAttachments.length)
                forwardedAttachments = forwardedAttachments.filter(function(_, i) { return i !== index })
            else {
                const localIndex = index - forwardedAttachments.length
                attachments = attachments.filter(function(_, i) { return i !== localIndex })
            }
        }
        function sendMessage() {
            if (backend.busy || recipient.text.trim() === "" || sourceAccount !== currentAccount) return
            backend.send({to: recipient.text, cc: ccField.text, bcc: bccField.text, subject: subject.text, body: draft.text, inReplyTo: compose.inReplyTo, references: compose.references, attachments: compose.attachments, forwardAttachments: compose.forwardedAttachments.length ? {uid: compose.forwardUid, folder: compose.forwardFolder, indices: compose.forwardedAttachments.map(function(item) { return item.index })} : null})
        }
        function resetFields() {
            recipient.text = ""; ccField.text = ""; bccField.text = ""; subject.text = ""; draft.text = ""
            inReplyTo = ""; references = ""; attachments = []; showCc = false; mode = "new"
            forwardedAttachments = []; forwardUid = ""; forwardFolder = ""; sourceAccount = ""
        }
        function quote(text) {
            return String(text || "").split("\n").map(function(line) { return "> " + line }).join("\n")
        }
        function forwardHeader(details) {
            return qsTr("---------- Forwarded message ----------") + "\n"
                + qsTr("From: %1").arg(details.from || "") + "\n"
                + qsTr("Date: %1").arg(details.date || "") + "\n"
                + qsTr("Subject: %1").arg(details.subject || "") + "\n"
                + qsTr("To: %1").arg((details.to || []).join(", "))
        }
        function fileName(url) {
            const text = String(url)
            const leaf = text.substring(text.lastIndexOf("/") + 1)
            try { return decodeURIComponent(leaf) } catch (error) { return leaf }
        }
        function openFor(kind) {
            const details = backend.messageDetails
            if (kind !== "new" && details.uid === undefined) return
            resetFields()
            sourceAccount = currentAccount
            mode = kind
            if (kind === "new") { open(); recipient.forceActiveFocus(); return }
            if (kind === "forward") {
                subject.text = details.subject ? (/^fwd:/i.test(details.subject) ? details.subject : "Fwd: " + details.subject) : ""
                draft.text = compose.forwardHeader(details) + "\n" + (details.body || "")
                forwardedAttachments = details.attachments || []
                forwardUid = String(details.uid)
                forwardFolder = backend.folder
            } else {
                const targets = (details.replyTo && details.replyTo.length) ? details.replyTo : [details.fromAddress]
                const cleaned = targets.filter(function(address) { return String(address || "") !== "" })
                recipient.text = cleaned[0] || ""
                subject.text = details.subject ? (details.subject.toLowerCase().indexOf("re:") === 0 ? details.subject : "Re: " + details.subject) : ""
                if (kind === "replyAll") {
                    const own = String(backend.accountDetails.username || "").toLowerCase()
                    const toKeys = {}
                    const recipients = []
                    cleaned.forEach(function(address) {
                        const key = String(address || "").trim().toLowerCase()
                        if (key && key !== own && !toKeys[key]) { toKeys[key] = true; recipients.push(address) }
                    })
                    // Keep our own address only when there are no other recipients.
                    const hasOther = (details.to || []).concat(details.cc || []).some(function(address) {
                        const key = String(address || "").trim().toLowerCase()
                        return key && key !== own
                    })
                    if (!recipients.length && cleaned.length && !hasOther) {
                        recipients.push(cleaned[0]); toKeys[String(cleaned[0]).trim().toLowerCase()] = true
                    }
                    recipient.text = recipients.join(", ")
                    const seen = {}
                    const copies = []
                    const add = function(address) {
                        const key = String(address || "").trim().toLowerCase()
                        if (!key || key === own || key in toKeys || seen[key]) return
                        seen[key] = true
                        copies.push(address)
                    }
                    ;(details.to || []).forEach(add)
                    ;(details.cc || []).forEach(add)
                    if (!recipients.length && copies.length) {
                        recipient.text = copies.shift()
                    }
                    ccField.text = copies.join(", ")
                    showCc = copies.length > 0
                }
                inReplyTo = details.messageId || ""
                references = ((details.references ? details.references + " " : "") + (details.messageId || "")).trim()
                draft.text = "\n\n" + qsTr("On %1, %2 wrote:").arg(details.date || "").arg(details.from || "") + "\n" + compose.quote(details.body || "")
            }
            draft.cursorPosition = 0
            open()
            recipient.forceActiveFocus()
        }
        onOpened: recipient.forceActiveFocus()
        onClosed: { resetFields(); win.restoreFocus() }
        function moveFocus(direction) {
            const stops = [recipient, ccField, bccField, subject, draft, attachButton, ccToggle, composeCancel, composeSend].filter(function(control) { return control.visible && control.enabled })
            if (!stops.length) return
            let index = stops.findIndex(function(control) { return control.activeFocus })
            index = index < 0 ? 0 : (index + direction + stops.length) % stops.length
            stops[index].forceActiveFocus()
        }
        readonly property bool horizontalNavigation: attachButton.activeFocus || ccToggle.activeFocus || composeCancel.activeFocus || composeSend.activeFocus
        function horizontalFocus(direction) {
            const stops = [attachButton, ccToggle, composeCancel, composeSend].filter(function(control) { return control.visible && control.enabled })
            const index = stops.findIndex(function(control) { return control.activeFocus })
            if (index >= 0) stops[(index + direction + stops.length) % stops.length].forceActiveFocus()
        }
        Shortcut { sequence: "Up"; enabled: compose.opened && !draft.activeFocus; onActivated: compose.moveFocus(-1) }
        Shortcut { sequence: "Down"; enabled: compose.opened && !draft.activeFocus; onActivated: compose.moveFocus(1) }
        Shortcut { sequence: "Ctrl+Up"; enabled: compose.opened; onActivated: compose.moveFocus(-1) }
        Shortcut { sequence: "Ctrl+Down"; enabled: compose.opened; onActivated: compose.moveFocus(1) }
        Shortcut { sequence: "Shift+Up"; enabled: compose.opened; onActivated: compose.moveFocus(-1) }
        Shortcut { sequence: "Shift+Down"; enabled: compose.opened; onActivated: compose.moveFocus(1) }
        Shortcut { sequence: "Left"; enabled: compose.opened && compose.horizontalNavigation; onActivated: compose.horizontalFocus(-1) }
        Shortcut { sequence: "Right"; enabled: compose.opened && compose.horizontalNavigation; onActivated: compose.horizontalFocus(1) }
        Shortcut { sequence: "Escape"; enabled: compose.opened && !help.opened && !quitDraftDialog.opened; onActivated: compose.close() }
        Shortcut { sequence: "Ctrl+Return"; enabled: compose.opened; onActivated: compose.sendMessage() }
        Shortcut { sequence: "Ctrl+Enter"; enabled: compose.opened; onActivated: compose.sendMessage() }
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            id: composeColumn; objectName: "composeColumn"
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true
            // Popup sizes its content item to the implicit width, so a zero-height
            // spacer reserves exactly the dialog's usable width.
            spacing: win.height < 360 ? 2 : 4
            Label { text: ">_ " + qsTr("Compose"); color: theme.accent; font.bold: true; font.pixelSize: 16 }
            Item { Layout.preferredWidth: Math.max(0, compose.availableWidth); Layout.preferredHeight: 0 }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.lineColor }
            Label { Layout.fillWidth: true; visible: backend.error !== ""; text: backend.error; color: theme.colors.red || theme.accent; wrapMode: Text.Wrap; textFormat: Text.PlainText }
            Flickable {
                id: fieldsScroll; objectName: "fieldsScroll"
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                Layout.preferredHeight: Math.min(fieldsColumn.implicitHeight,
                    Math.max(30, win.height - (win.height < 360 ? 140 : 145)))
                clip: true
                contentWidth: width
                contentHeight: fieldsColumn.implicitHeight
                function reveal(item) {
                    const top = item.mapToItem(fieldsColumn, 0, 0).y
                    const bottom = top + item.height
                    if (top < contentY) contentY = Math.max(0, top)
                    else if (bottom > contentY + height) contentY = Math.min(Math.max(0, contentHeight - height), bottom - height)
                }
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                ColumnLayout {
                    id: fieldsColumn
                    width: fieldsScroll.width
                    spacing: 4
                    TerminalField { id: recipient; objectName: "recipient"; Layout.fillWidth: true; Layout.preferredWidth: 1; placeholderText: qsTr("To"); onActiveFocusChanged: if (activeFocus) fieldsScroll.reveal(recipient) }
                    RowLayout {
                        visible: compose.showCc
                        TerminalField { id: ccField; objectName: "ccField"; Layout.fillWidth: true; Layout.preferredWidth: 1; placeholderText: qsTr("Cc"); onActiveFocusChanged: if (activeFocus) fieldsScroll.reveal(ccField) }
                        TerminalField { id: bccField; objectName: "bccField"; Layout.fillWidth: true; Layout.preferredWidth: 1; placeholderText: qsTr("Bcc"); onActiveFocusChanged: if (activeFocus) fieldsScroll.reveal(bccField) }
                    }
                    TerminalField { id: subject; objectName: "subject"; Layout.fillWidth: true; Layout.preferredWidth: 1; placeholderText: qsTr("Subject"); onActiveFocusChanged: if (activeFocus) fieldsScroll.reveal(subject) }
                    Flickable {
                        id: draftScroll; objectName: "draftScroll"
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        Layout.preferredHeight: Math.max(40, Math.min(compose.attachments.length + compose.forwardedAttachments.length > 0 ? 100 : 170,
                            win.height - 300))
                        clip: true
                        contentWidth: width
                        contentHeight: draft.height
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                        Basic.TextArea {
                            id: draft; objectName: "draft"
                            width: draftScroll.width
                            height: Math.max(draftScroll.height, implicitHeight)
                            placeholderText: qsTr("Message"); placeholderTextColor: theme.foreground
                            topPadding: 8; leftPadding: 10; rightPadding: 10; bottomPadding: 8
                            wrapMode: TextEdit.Wrap; font.family: "monospace"; selectByMouse: true
                            background: Rectangle { color: theme.background; border.color: draft.activeFocus ? theme.accent : win.lineColor }
                            onActiveFocusChanged: if (activeFocus) fieldsScroll.reveal(draftScroll)
                            Keys.onPressed: function(event) {
                                if (event.key === Qt.Key_Up && (event.modifiers & Qt.ShiftModifier)) {
                                    compose.moveFocus(-1); event.accepted = true
                                } else if (event.key === Qt.Key_Down && (event.modifiers & Qt.ShiftModifier)) {
                                    compose.moveFocus(1); event.accepted = true
                                }
                            }
                            function revealCursor() {
                                const top = cursorRectangle.y
                                const bottom = top + cursorRectangle.height
                                const maxY = Math.max(0, draftScroll.contentHeight - draftScroll.height)
                                if (top < draftScroll.contentY) draftScroll.contentY = Math.max(0, top)
                                else if (bottom > draftScroll.contentY + draftScroll.height) draftScroll.contentY = Math.min(maxY, bottom - draftScroll.height)
                            }
                            // Height and contentHeight settle after the key event, so defer.
                            onCursorRectangleChanged: Qt.callLater(revealCursor)
                            onHeightChanged: if (activeFocus) Qt.callLater(revealCursor)
                        }
                    }
                    Rectangle {
                        id: attachPanel; objectName: "attachPanel"
                        visible: compose.attachments.length + compose.forwardedAttachments.length > 0
                        Layout.fillWidth: true
                        Layout.preferredHeight: attachHeader.implicitHeight + Math.min(compose.attachments.length + compose.forwardedAttachments.length, 3) * 25 + 18
                        color: win.panelColor; border.color: theme.accent; radius: Math.min(4, theme.radius)
                        ColumnLayout {
                            anchors.fill: parent; anchors.margins: 6; spacing: 2
                            Label {
                                id: attachHeader; Layout.fillWidth: true
                                text: qsTr("Attachments: %1").arg(compose.attachments.length + compose.forwardedAttachments.length)
                                color: theme.accent; font.bold: true; font.pixelSize: 11
                            }
                            ListView {
                                Layout.fillWidth: true
                                Layout.preferredHeight: Math.min(compose.attachments.length + compose.forwardedAttachments.length, 3) * 25
                                clip: true; model: compose.forwardedAttachments.map(function(item) { return item.filename }).concat(compose.attachments.map(compose.fileName)); spacing: 1
                                delegate: Item {
                                    required property var modelData
                                    required property int index
                                    width: ListView.view.width; height: 24
                                    Label { anchors.left: parent.left; anchors.right: removeFile.left; anchors.verticalCenter: parent.verticalCenter; text: "📎 " + modelData; elide: Text.ElideMiddle; font.pixelSize: 11; textFormat: Text.PlainText }
                                    Button { id: removeFile; anchors.right: parent.right; width: 28; height: 24; text: "×"; Accessible.name: qsTr("Remove attachment"); onClicked: compose.removeAttachment(index) }
                                }
                            }
                        }
                    }
                }
            }
            RowLayout {
                id: buttonRow
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: 0
                TerminalButton { id: attachButton; objectName: "attachButton"; text: qsTr("Attach"); font.pixelSize: 12; padding: 4; onClicked: attachDialog.open() }
                TerminalButton { id: ccToggle; objectName: "ccToggle"; text: compose.showCc ? qsTr("Hide Cc") : qsTr("Cc"); font.pixelSize: 12; padding: 4; onClicked: compose.showCc = !compose.showCc }
                Item { Layout.fillWidth: true }
            }
            RowLayout {
                id: actionRow
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: 0
                Item { Layout.fillWidth: true }
                TerminalButton { id: composeCancel; objectName: "composeCancel"; text: qsTr("Cancel"); font.pixelSize: 12; padding: 4; onClicked: compose.close() }
                TerminalButton { id: composeSend; objectName: "composeSend"; text: qsTr("Send"); font.pixelSize: 12; padding: 4; enabled: !backend.busy && compose.sourceAccount === compose.currentAccount && recipient.text.trim() !== ""; onClicked: compose.sendMessage() }
            }
        }
    }
    Dialog {
        id: removeAccountDialog; objectName: "removeAccountDialog"
        Overlay.modal: Rectangle { color: "#cc08080c" }
        anchors.centerIn: Overlay.overlay; modal: true
        width: Math.min(440, win.width - 24)
        property int accountIndex: -1
        property string accountAddress: ""
        property string accountSnapshot: ""
        property bool targetValid: false
        title: qsTr("Remove account?")
        standardButtons: Dialog.Cancel | Dialog.Ok
        onAccepted: {
            if (targetValid && !backend.busy && accountIndex >= 0 && accountIndex < backend.accounts.length
                    && JSON.stringify(backend.accounts) === accountSnapshot
                    && String(backend.accounts[accountIndex].address || "") === accountAddress)
                backend.removeAccount(accountIndex)
        }
        onClosed: win.restoreFocus()
        Label { text: removeAccountDialog.accountAddress; textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere }
    }
    Dialog {
        id: replaceKeyringDialog; objectName: "replaceKeyringDialog"
        anchors.centerIn: Overlay.overlay; modal: true; width: Math.min(480, win.width - 24)
        Overlay.modal: Rectangle { color: "#cc08080c" }
        title: qsTr("Replace damaged keyring?")
        standardButtons: Dialog.Cancel | Dialog.Ok
        onAccepted: if (backend.corruptKeyring && !backend.busy && backend.activeAccount >= 0) backend.replaceCorruptKeyring()
        onClosed: win.restoreFocus()
        contentItem: Item {
            implicitWidth: Math.max(0, Math.min(480, win.width - 24) - 24)
            implicitHeight: warningLabel.implicitHeight
            Label { id: warningLabel; width: Math.max(0, Math.min(480, win.width - 24) - 24); wrapMode: Text.Wrap; text: qsTr("This replaces the damaged saved account data with the accounts currently in memory. Other accounts in that record may be lost.") }
        }
    }
    Dialog {
        id: quitDraftDialog; objectName: "quitDraftDialog"
        Overlay.modal: Rectangle { color: "#cc08080c" }
        anchors.centerIn: Overlay.overlay; modal: true
        title: qsTr("Discard draft and quit?")
        standardButtons: Dialog.Cancel | Dialog.Discard
        onDiscarded: { win.allowWindowClose = true; win.close() }
        onClosed: if (!win.allowWindowClose) win.restoreFocus()
    }
    FileDialog {
        id: attachDialog; title: qsTr("Attach files"); fileMode: FileDialog.OpenFiles
        onAccepted: compose.addAttachments(selectedFiles)
    }
    FileDialog {
        id: saveAttachmentDialog; title: qsTr("Save attachment"); fileMode: FileDialog.SaveFile
        property string attachmentUid: ""
        property int attachmentIndex: 0
        property string attachmentName: ""
        currentFolder: backend.fileUrl(backend.downloadDir)
        currentFile: backend.fileUrl(backend.downloadDir + "/" + attachmentName)
        onAccepted: backend.saveAttachment(attachmentUid, attachmentIndex, selectedFile)
    }
    Dialog {
        id: searchDialog; objectName: "searchDialog"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        Overlay.modal: Rectangle { color: "#cc08080c" }
        width: Math.min(480, win.width - 24)
        closePolicy: Popup.CloseOnEscape
        onOpened: { searchInput.text = backend.searchQuery; searchInput.forceActiveFocus() }
        onClosed: win.restoreFocus()
        Shortcut { sequence: "Left"; enabled: searchDialog.opened && searchConfirm.activeFocus; onActivated: searchCancel.forceActiveFocus() }
        Shortcut { sequence: "Right"; enabled: searchDialog.opened && searchCancel.activeFocus && searchConfirm.enabled; onActivated: searchConfirm.forceActiveFocus() }
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            spacing: 10
            LayoutMirroring.enabled: win.rightToLeft; LayoutMirroring.childrenInherit: true
            Item { Layout.preferredWidth: Math.max(0, searchDialog.availableWidth); Layout.preferredHeight: 0 }
            Label { text: ">_ " + qsTr("Search"); color: theme.accent; font.bold: true; font.pixelSize: 16 }
            TerminalField {
                id: searchInput; objectName: "searchInput"; Layout.fillWidth: true
                maximumLength: 500
                placeholderText: qsTr("Text to search in this folder")
                onAccepted: if (text.trim() !== "") { backend.search(text); searchDialog.close() }
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { id: searchCancel; text: qsTr("Cancel"); onClicked: searchDialog.close() }
                TerminalButton { id: searchConfirm; objectName: "searchConfirm"; text: qsTr("Search"); enabled: searchInput.text.trim() !== "" && backend.connected && !backend.busy; onClicked: { backend.search(searchInput.text); searchDialog.close() } }
            }
        }
    }
    Dialog {
        id: moveDialog; objectName: "moveDialog"; anchors.centerIn: Overlay.overlay; modal: true; padding: 20
        Overlay.modal: Rectangle { color: "#cc08080c" }
        width: Math.min(460, win.width - 24)
        closePolicy: Popup.CloseOnEscape
        property string uid: ""
        property var targets: []
        function openFor(messageUid) {
            uid = messageUid
            targets = backend.folders.filter(function(folder) { return folder.name !== backend.folder })
            moveList.currentIndex = targets.length > 0 ? 0 : -1
            open()
        }
        function choose(index) {
            if (index < 0 || index >= targets.length) return
            backend.moveMessage(uid, targets[index].name)
            close()
        }
        onOpened: moveList.forceActiveFocus()
        onClosed: win.restoreFocus()
        Shortcut { sequence: "Up"; enabled: moveDialog.opened; onActivated: moveList.decrementCurrentIndex() }
        Shortcut { sequence: "Down"; enabled: moveDialog.opened; onActivated: moveList.incrementCurrentIndex() }
        Shortcut { sequence: "Return"; enabled: moveDialog.opened; onActivated: moveDialog.choose(moveList.currentIndex) }
        Shortcut { sequence: "Enter"; enabled: moveDialog.opened; onActivated: moveDialog.choose(moveList.currentIndex) }
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        ColumnLayout {
            spacing: 10
            LayoutMirroring.enabled: win.rightToLeft; LayoutMirroring.childrenInherit: true
            Item { Layout.preferredWidth: Math.max(0, moveDialog.availableWidth); Layout.preferredHeight: 0 }
            Label { text: ">_ " + qsTr("Move message"); color: theme.accent; font.bold: true; font.pixelSize: 16 }
            ListView {
                id: moveList; objectName: "moveList"
                Layout.fillWidth: true; Layout.preferredWidth: 1; Layout.preferredHeight: Math.min(Math.max(moveDialog.targets.length * 30, 30), Math.max(30, Math.min(240, win.height - 155)))
                clip: true; spacing: 2; model: moveDialog.targets
                delegate: ItemDelegate {
                    required property int index
                    required property var modelData
                    width: ListView.view.width; height: 30
                    onClicked: moveDialog.choose(index)
                    background: Rectangle {
                        color: ListView.isCurrentItem ? win.panelColor : "transparent"
                        border.color: ListView.isCurrentItem ? theme.accent : win.lineColor
                        radius: Math.min(4, theme.radius)
                    }
                    contentItem: Label { text: modelData.label; elide: Text.ElideRight; textFormat: Text.PlainText; font.pixelSize: 12 }
                }
            }
            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; visible: moveDialog.targets.length === 0; text: qsTr("No other folders on the server."); opacity: 0.7; wrapMode: Text.Wrap }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                TerminalButton { text: qsTr("Cancel"); onClicked: moveDialog.close() }
            }
        }
    }
    // While the window is active, verify the server and retry transient failures.
    Timer {
        interval: 60000; repeat: true
        running: win.active && backend.hasAccount && (backend.connected || backend.retryable) && !account.opened && !compose.opened && !deleteDialog.opened && !markAllDialog.opened && !searchDialog.opened && !moveDialog.opened
        onTriggered: if (!backend.busy) backend.refresh()
    }
    Timer { id: noticeTimer; interval: 6000; onTriggered: win.savedNotice = "" }
    Connections { target: backend; function onAccountsChanged() { removeAccountDialog.targetValid = false; if (backend.activeAccount >= 0) win.menuIndex = backend.activeAccount; else win.menuIndex = Math.min(win.menuIndex, win.actionOffset + 2) } }
    Connections { target: backend; function onFoldersChanged() { win.menuIndex = Math.max(0, Math.min(win.menuIndex, win.actionOffset + 2)) } }
    Connections { target: backend; function onChanged() { if (backend.error !== "") { win.pendingCompose = ""; if (backend.messageDetails.uid === undefined) win.inReader = false } if (!backend.connected) { win.inReader = false; win.inMessageList = false } } }
    Connections { target: backend; function onMessagesChanged() { win.syncMessages() } }
    Connections { target: backend; function onSent() { compose.resetFields(); compose.close() } }
    Connections { target: backend; function onMessageRead() { if (win.pendingCompose !== "") { const kind = win.pendingCompose; win.pendingCompose = ""; compose.openFor(kind) } } }
    Connections { target: backend; function onAttachmentSaved(path) { win.savedNotice = qsTr("Saved: %1").arg(path); noticeTimer.restart() } }
    Popup {
        id: help; objectName: "help"; anchors.centerIn: Overlay.overlay; modal: true; focus: true; padding: 24
        Overlay.modal: Rectangle { color: "#cc08080c" }
        width: Math.min(600, win.width - 24)
        onClosed: win.restoreFocus()
        background: Rectangle { color: theme.background; border.color: theme.accent; radius: theme.radius }
        Flickable {
            objectName: "helpScroll"; id: helpScroll
            implicitWidth: help.availableWidth
            implicitHeight: Math.min(helpColumn.implicitHeight, Math.max(30, win.height - help.padding * 2 - 24))
            contentWidth: width; contentHeight: helpColumn.implicitHeight; clip: true
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        ColumnLayout {
            id: helpColumn; width: helpScroll.width
            LayoutMirroring.enabled: win.rightToLeft; LayoutMirroring.childrenInherit: true
            component HelpLine: Label { Layout.fillWidth: true; Layout.preferredWidth: 1; wrapMode: Text.Wrap }
            Label { text: ">_ " + qsTr("Keyboard shortcuts"); color: theme.accent; font.bold: true }
            HelpLine { text: qsTr("Arrow keys — navigate; Enter or Right — open") }
            HelpLine { text: qsTr("In a message: Up/Down — scroll; Left — back") }
            HelpLine { text: qsTr("In dialogs: Up/Down — move; Left/Right — buttons") }
            HelpLine { text: qsTr("Ctrl+O — connect account") }
            HelpLine { text: qsTr("Ctrl+R — refresh folder") }
            HelpLine { text: qsTr("Ctrl+N — compose") }
            HelpLine { text: qsTr("Ctrl+F — search this folder; Esc — clear search") }
            HelpLine { text: qsTr("R — reply; G — reply all; F — forward") }
            HelpLine { text: qsTr("M — move to folder; A — archive") }
            HelpLine { text: qsTr("U — read or unread; S — star") }
            HelpLine { text: qsTr("Compose: Ctrl+Enter — send; Esc — cancel") }
            HelpLine { text: qsTr("Compose: Tab / Ctrl+Up/Down / Shift+Up/Down — move between fields") }
            HelpLine { text: qsTr("Delete / Backspace — move message to trash") }
            HelpLine { text: qsTr("Ctrl+Shift+R — mark all as read") }
            HelpLine { text: qsTr("F1 — show or hide shortcuts") }
            HelpLine { text: qsTr("Ctrl+Q — quit") }
        }
        }
    }
}
