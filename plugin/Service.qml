pragma Singleton
import QtQuick
import Quickshell.Io
import Quickshell.Networking

// One instance per enabled plugin, shared by every bar surface.
QtObject {
  id: root
  property bool enabled: false
  property bool hasUnread: false
  property var unreadAccounts: []
  property var failures: []
  property string monitorStatus: "disabled"
  property bool restartRequested: false
  property int retryDelay: 5000
  property int widgetCount: 0
  function attachWidget() { ++widgetCount }
  function detachWidget() {
    widgetCount = Math.max(0, widgetCount - 1)
    if (widgetCount === 0) setEnabled(false)
  }
  readonly property bool networkOnline: Networking.connectivity === NetworkConnectivity.Full
  onNetworkOnlineChanged: if (networkOnline) networkRecovered()

  function setEnabled(value) {
    if (enabled === value) return
    enabled = value
    retry.stop()
    if (enabled) { monitorStatus = "starting"; refresh() }
    else {
      restartRequested = false
      monitor.running = false
      hasUnread = false
      unreadAccounts = []
      failures = []
      monitorStatus = "disabled"
    }
  }
  function networkRecovered() {
    if (enabled && monitorStatus === "error") refresh()
  }
  function refresh() {
    if (!enabled) return
    retry.stop()
    monitorStatus = "starting"
    hasUnread = false
    unreadAccounts = []
    failures = []
    if (monitor.running) { restartRequested = true; monitor.running = false }
    else { restartRequested = false; monitor.running = true }
  }
  function applyStatus(line) {
    if (!enabled || line.length > 120000) return
    try {
      var parsed = JSON.parse(line)
      if (["online", "partial", "error", "auth_error", "no_account"].indexOf(parsed.status) < 0) return
      if ((parsed.status === "online" || parsed.status === "partial") && (typeof parsed.unread !== "number" || !Number.isInteger(parsed.unread) || parsed.unread < 0 || parsed.unread > 9999999999)) return
      monitorStatus = parsed.status
      hasUnread = (parsed.status === "online" || parsed.status === "partial") && parsed.unread > 0
      unreadAccounts = parsed.accounts || []
      failures = parsed.failures || []
      if (parsed.status === "online" || parsed.status === "partial") retryDelay = 5000
    } catch (e) { /* Ignore malformed helper output. */ }
  }
  property Process monitor: Process {
    command: ["omamail-monitor"]
    stdout: SplitParser { onRead: function(line) { root.applyStatus(line) } }
    onExited: function(exitCode) {
      if (!root.enabled) return
      if (root.restartRequested) { root.restartRequested = false; monitor.running = true }
      else if (exitCode !== 0) {
        root.hasUnread = false
        root.unreadAccounts = []
        root.monitorStatus = "error"
        retry.interval = root.retryDelay
        root.retryDelay = Math.min(root.retryDelay * 2, 60000)
        retry.start()
      }
    }
  }
  property Timer retry: Timer { onTriggered: if (root.enabled) monitor.running = true }
}
