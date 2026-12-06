import QtQuick
import qs.Commons
import qs.Commons as Commons
import qs.Ui

BarWidget {
  id: root
  moduleName: "local.omamail"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight
  property bool popupOpen: false
  readonly property bool opened: popupOpen
  function open() { popupOpen = true }
  function close() { popupOpen = false }
  function toggle() { popupOpen = !popupOpen }
  Translations { id: strings; directory: Qt.resolvedUrl("i18n") }
  ShellIpc { target: "local.omamail"; function toggle(): void { root.toggle() }
    function open(): void { root.open() }
    function close(): void { root.close() } }
  WidgetButton {
    id: button; anchors.fill: parent; bar: root.bar
    text: "󰇮"
    tooltipText: strings.t("open")
    onPressed: function(mouseButton) { root.toggle() }
  }
  PopupCard {
    id: popup; anchorItem: root; bar: root.bar; owner: root; open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(280))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)
    Column {
      id: column; width: parent.width; spacing: Style.space(10)
      Text { text: ">_ OMAMAIL"; textFormat: Text.PlainText; color: Commons.Color.popups.text; font.family: Style.font.family; font.pixelSize: Style.font.subtitle; font.bold: true }
      Text { width: parent.width; text: strings.t("description"); textFormat: Text.PlainText; color: Commons.Color.popups.text; font.family: Style.font.family; font.pixelSize: Style.font.body; wrapMode: Text.Wrap }
      Text { text: strings.t("launch"); textFormat: Text.PlainText; color: Commons.Color.popups.text; font.family: Style.font.family; font.pixelSize: Style.font.body; font.underline: true
        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: { root.close(); if (root.bar) root.bar.run("omamail") } }
      }
    }
  }
}
