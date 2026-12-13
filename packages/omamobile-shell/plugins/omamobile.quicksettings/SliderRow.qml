// SPDX-License-Identifier: MIT
import QtQuick
import qs.Commons
import qs.Commons as Commons
import qs.Ui

// A full-width slider row for the quick settings sheet: a 44px tappable glyph
// (mute for volume), Omarchy's PanelSlider stretched to a thumb-sized hit area,
// and the value as a percentage.
Item {
  id: root

  property string icon: ""
  property real value: 0
  property real minimum: 0
  property real maximum: 1
  property real step: 0.05
  property bool available: true
  property string unavailableText: ""
  property color foreground: Commons.Color.popups.text
  readonly property bool dragging: slider.dragging

  signal moved(real value)
  signal released(real value)
  signal iconClicked()

  readonly property int touchSize: Math.max(44, Style.space(44))

  implicitHeight: touchSize
  opacity: available ? 1 : 0.45

  Item {
    id: iconButton
    width: root.touchSize
    height: root.touchSize
    anchors.left: parent.left
    anchors.verticalCenter: parent.verticalCenter

    Rectangle {
      anchors.fill: parent
      radius: Style.cornerRadius
      color: iconTouch.pressed ? Style.pressedFillFor(root.foreground, Commons.Color.accent) : "transparent"
    }

    Text {
      anchors.centerIn: parent
      textFormat: Text.PlainText
      text: root.icon
      color: root.foreground
      font.family: Style.font.family
      font.pixelSize: Style.font.display
    }

    MouseArea {
      id: iconTouch
      anchors.fill: parent
      enabled: root.available
      onClicked: root.iconClicked()
    }
  }

  PanelSlider {
    id: slider
    visible: root.available
    anchors.left: iconButton.right
    anchors.leftMargin: Style.spacing.lg
    anchors.right: valueText.left
    anchors.rightMargin: Style.spacing.lg
    anchors.verticalCenter: parent.verticalCenter
    height: root.touchSize
    value: root.value
    minimum: root.minimum
    maximum: root.maximum
    step: root.step
    trackHeight: Math.max(6, Style.space(6))
    knobSize: Math.max(22, Style.space(22))
    trackColor: Style.selectedFillFor(root.foreground, Commons.Color.accent)
    fillColor: Commons.Color.accent
    knobColor: root.foreground
    tickColor: Commons.Color.popups.background
    onMoved: function(value) { root.moved(value) }
    onReleased: function(value) { root.released(value) }
  }

  Text {
    visible: !root.available
    anchors.left: iconButton.right
    anchors.leftMargin: Style.spacing.lg
    anchors.verticalCenter: parent.verticalCenter
    textFormat: Text.PlainText
    text: root.unavailableText
    color: Qt.darker(root.foreground, 1.4)
    font.family: Style.font.family
    font.pixelSize: Style.font.body
  }

  Text {
    id: valueText
    anchors.right: parent.right
    anchors.verticalCenter: parent.verticalCenter
    width: root.available ? Style.space(40) : 0
    horizontalAlignment: Text.AlignRight
    textFormat: Text.PlainText
    text: root.available ? Math.round(slider.liveValue * 100) + "%" : ""
    color: root.foreground
    font.family: Style.font.family
    font.pixelSize: Style.font.body
  }
}
