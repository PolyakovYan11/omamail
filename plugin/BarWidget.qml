import QtQuick
import Quickshell.Io
import Quickshell.Networking
import qs.Commons
import qs.Commons as Commons
import qs.Ui
import "Tooltip.js" as Tooltip

BarWidget {
  id: root
  moduleName: "local.omamail"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight
  property bool popupOpen: false
  property bool hasUnread: false
  property var unreadAccounts: []
  property string monitorStatus: "starting"
  readonly property bool monitoringEnabled: setting("monitorEnabled", true) !== false
  property bool restartRequested: false
  property bool ready: false
  readonly property bool networkOnline: Networking.connectivity === NetworkConnectivity.Full
  onNetworkOnlineChanged: if (ready && networkOnline && monitoringEnabled && monitorStatus !== "auth_error") refreshMonitor()
  readonly property bool opened: popupOpen
  function open() { popupOpen = true }
  function close() { popupOpen = false }
  function toggle() { popupOpen = !popupOpen }
  function refreshMonitor() {
    if (!monitoringEnabled || moduleName === "preview") return
    hasUnread = false
    unreadAccounts = []
    monitorStatus = "starting"
    if (monitor.running) { restartRequested = true; monitor.running = false }
    else monitor.running = true
  }
  function toggleMonitoring() {
    var entry = { id: root.moduleName }
    for (var key in root.settings) if (key !== "id") entry[key] = root.settings[key]
    entry.monitorEnabled = !root.monitoringEnabled
    root.settings = entry
    if (root.bar && root.bar.shell && typeof root.bar.shell.updateEntryInline === "function")
      root.bar.shell.updateEntryInline(root.moduleName, entry)
  }
  function applyStatus(line) {
    if (line.length > 120000) return
    try {
      var parsed = JSON.parse(line)
      if (["online", "partial", "error", "auth_error", "no_account"].indexOf(parsed.status) < 0) return
      if ((parsed.status === "online" || parsed.status === "partial") && (typeof parsed.unread !== "number" || !Number.isInteger(parsed.unread) || parsed.unread < 0 || parsed.unread > 9999999999)) return
      monitorStatus = parsed.status
      hasUnread = (parsed.status === "online" || parsed.status === "partial") && parsed.unread > 0
      unreadAccounts = Tooltip.accounts(parsed.accounts)
    } catch (e) { /* Ignore malformed output from the helper. */ }
  }
  onMonitoringEnabledChanged: {
    if (!ready) return
    if (monitoringEnabled) refreshMonitor()
    else { restartRequested = false; monitor.running = false; hasUnread = false; unreadAccounts = []; monitorStatus = "disabled" }
  }
  Component.onCompleted: { ready = true; if (moduleName !== "preview" && monitoringEnabled) refreshMonitor() }
  Translations { id: strings; directory: Qt.resolvedUrl("i18n") }
  ShellIpc {
    target: "local.omamail"
    function toggle(): void { root.toggle() }
    function open(): void { root.open() }
    function close(): void { root.close() }
    function refresh(): void { root.broadcast("refreshMonitor") }
  }
  Process {
    id: monitor
    command: ["omamail-monitor"]
    stdout: SplitParser { onRead: function(line) { root.applyStatus(line) } }
    onExited: function(exitCode) {
      if (root.restartRequested && root.monitoringEnabled) {
        root.restartRequested = false
        monitor.running = true
      } else if (exitCode !== 0 && root.monitoringEnabled) {
        root.hasUnread = false
        root.monitorStatus = "error"
      }
    }
  }
  WidgetButton {
    id: button; anchors.fill: parent; bar: root.bar
    text: "󰇮"
    tooltipText: Tooltip.text(root.monitorStatus, root.hasUnread, root.unreadAccounts, strings.t("unreadHeader"), strings.t("unread"), strings.t("partial"), strings.t("authError"), strings.t("error"), strings.t("open"))
    onPressed: function(mouseButton) { root.toggle() }
    Rectangle {
      visible: root.hasUnread
      width: Math.max(6, Style.space(6)); height: width; radius: width / 2
      anchors.horizontalCenter: parent.horizontalCenter
      anchors.horizontalCenterOffset: Style.space(8)
      anchors.verticalCenter: parent.verticalCenter
      anchors.verticalCenterOffset: -Style.space(7)
      color: Commons.Color.urgent
      border.color: Commons.Color.background
      border.width: 1
    }
  }
  PopupCard {
    id: popup; anchorItem: root; bar: root.bar; owner: root; open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(300))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)
    Column {
      id: column; width: parent.width; spacing: Style.space(10)
      Text { text: ">_ OMAMAIL"; textFormat: Text.PlainText; color: Commons.Color.popups.text; font.family: Style.font.family; font.pixelSize: Style.font.subtitle; font.bold: true }
      Text {
        width: parent.width; textFormat: Text.PlainText
        text: !root.monitoringEnabled ? strings.t("disabled") : root.monitorStatus === "no_account" ? strings.t("noAccount") : root.monitorStatus === "starting" ? strings.t("checking") : root.monitorStatus === "online" && !root.hasUnread ? strings.t("noUnread") : Tooltip.text(root.monitorStatus, root.hasUnread, root.unreadAccounts, strings.t("unreadHeader"), strings.t("unread"), strings.t("partial"), strings.t("authError"), strings.t("error"), strings.t("open"))
        color: Commons.Color.popups.text; font.family: Style.font.family; font.pixelSize: Style.font.body; wrapMode: Text.Wrap
      }
      Text { width: parent.width; text: strings.t("background"); textFormat: Text.PlainText; color: Commons.Color.popups.text; font.family: Style.font.family; font.pixelSize: Style.font.body; wrapMode: Text.Wrap }
      Text { text: root.monitoringEnabled ? strings.t("disable") : strings.t("enable"); textFormat: Text.PlainText; color: Commons.Color.popups.text; font.family: Style.font.family; font.pixelSize: Style.font.body; font.underline: true
        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.toggleMonitoring() }
      }
      Text { text: strings.t("launch"); textFormat: Text.PlainText; color: Commons.Color.popups.text; font.family: Style.font.family; font.pixelSize: Style.font.body; font.underline: true
        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: { root.close(); if (root.bar) root.bar.run("omamail") } }
      }
    }
  }
}
