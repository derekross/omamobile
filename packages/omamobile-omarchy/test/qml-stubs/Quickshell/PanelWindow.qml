// SPDX-License-Identifier: MIT
import QtQuick

QtObject {
  component PanelAnchors: QtObject {
    property bool top: false
    property bool bottom: false
    property bool left: false
    property bool right: false
  }
  property bool visible: false
  property color color: "transparent"
  property int exclusionMode: 0
  readonly property PanelAnchors anchors: PanelAnchors {}
  property Item contentItem: Item {}
  default property list<QtObject> data
}
