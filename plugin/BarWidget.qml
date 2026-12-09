import QtQuick
import qs.Commons
import qs.Commons as Commons
import qs.Ui
import "." as Shared
import "Tooltip.js" as Tooltip

BarWidget {
  id: root
  moduleName: "local.omamail"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight
  property bool popupOpen: false
  readonly property var service: Shared.Service
  readonly property bool hasUnread: monitoringEnabled && service ? service.hasUnread : false
  readonly property var unreadAccounts: {
    // Track locale explicitly: the formatter is called by the imported JS.
    var locale = Commons.I18n.language
    return monitoringEnabled && service ? Tooltip.accounts(service.unreadAccounts, function(n) { return Commons.I18n.formatNumber(n) }) : []
  }
  readonly property var failedAccounts: monitoringEnabled && service ? Tooltip.failures(service.failures, strings.t("authError"), strings.t("error")) : []
  readonly property string statusText: Tooltip.text(monitorStatus, hasUnread, unreadAccounts, strings.t("unreadHeader"), strings.t("unread"), strings.t("partial"), strings.t("authError"), strings.t("error"), strings.t("open"), strings.t("disabled"), strings.t("noAccount"), strings.t("checking"), strings.t("noUnread")) + (failedAccounts.length ? "\n" + failedAccounts.join("\n") : "")
  readonly property string monitorStatus: !monitoringEnabled ? "disabled" : service ? service.monitorStatus : "starting"
  readonly property bool monitoringEnabled: setting("monitorEnabled", true) !== false
  property bool ready: false
  readonly property bool opened: popupOpen
  function open() { popupOpen = true }
  function close() { popupOpen = false }
  function toggle() { popupOpen = !popupOpen }
  function refreshMonitor() {
    if (monitoringEnabled && service && moduleName !== "preview") service.refresh()
  }
  function toggleMonitoring() {
    var entry = { id: root.moduleName }
    for (var key in root.settings) if (key !== "id") entry[key] = root.settings[key]
    entry.monitorEnabled = !root.monitoringEnabled
    root.settings = entry
    if (root.bar && root.bar.shell && typeof root.bar.shell.updateEntryInline === "function")
      root.bar.shell.updateEntryInline(root.moduleName, entry)
  }
  onMonitoringEnabledChanged: if (ready && service && moduleName !== "preview") service.setEnabled(monitoringEnabled)
  onServiceChanged: if (ready && service && moduleName !== "preview") service.setEnabled(monitoringEnabled)
  Component.onCompleted: {
    ready = true
    if (moduleName !== "preview") { service.attachWidget(); service.setEnabled(monitoringEnabled) }
  }
  Component.onDestruction: if (ready && moduleName !== "preview") service.detachWidget()
  Translations { id: strings; directory: Qt.resolvedUrl("i18n") }
  ShellIpc {
    target: "local.omamail"
    function toggle(): void { root.toggle() }
    function open(): void { root.open() }
    function close(): void { root.close() }
    function refresh(): void { root.refreshMonitor() }
  }
  WidgetButton {
    id: button; anchors.fill: parent; bar: root.bar
    text: "󰇮"
    tooltipText: root.statusText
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
        text: root.statusText
        color: Commons.Color.popups.text; font.family: Style.font.family; font.pixelSize: Style.font.body; wrapMode: Text.Wrap
      }
      Text { width: parent.width; text: strings.t("background"); textFormat: Text.PlainText; color: Commons.Color.popups.text; font.family: Style.font.family; font.pixelSize: Style.font.body; wrapMode: Text.Wrap }
      Button { text: root.monitoringEnabled ? strings.t("disable") : strings.t("enable"); focusable: true; foreground: Commons.Color.popups.text
        onClicked: root.toggleMonitoring()
      }
      Button { text: strings.t("launch"); focusable: true; foreground: Commons.Color.popups.text
        onClicked: { root.close(); if (root.bar) root.bar.run("omamail") }
      }
    }
  }
}
