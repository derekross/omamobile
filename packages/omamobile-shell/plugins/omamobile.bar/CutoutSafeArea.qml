// SPDX-License-Identifier: MIT
import QtQuick
import Quickshell
import Quickshell.Hyprland
import Quickshell.Wayland
import "StatusModel.js" as StatusModel

// Invisible wlr-layer-shell safe-area strip for a rotated camera cutout.
// Upright (transform 0), the top status bar already spans the cutout; when the
// display rotates to 90, 180 or 270 degrees and bar-cutout.json provides a
// cutout depth, this Bottom-layer window reserves that edge so maximized
// windows stay clear of the camera hole without blocking input or pushing the
// top bar.
PanelWindow {
  id: safeArea

  property var targetScreen: null
  property var cutout: ({})
  property int barHeight: 44

  readonly property var monitor: targetScreen ? Hyprland.monitorFor(targetScreen) : null
  readonly property int outputTransform: {
    var ipc = monitor ? monitor.lastIpcObject : null
    return ipc && ipc.transform !== undefined ? Number(ipc.transform) : 0
  }
  readonly property real screenWidth: targetScreen ? targetScreen.width : 0
  readonly property real screenHeight: targetScreen ? targetScreen.height : 0
  onScreenWidthChanged: Hyprland.refreshMonitors()
  onScreenHeightChanged: Hyprland.refreshMonitors()

  readonly property var area: StatusModel.rotatedCutoutSafeArea(
    cutout, outputTransform, screenWidth, screenHeight, barHeight)
  readonly property string edge: area ? area.edge : ""
  readonly property int depth: area ? area.depth : 0

  screen: targetScreen
  visible: area !== null && targetScreen !== null
  anchors {
    left: edge === "left" || edge === "bottom"
    right: edge === "right" || edge === "bottom"
    top: edge === "left" || edge === "right"
    bottom: edge === "left" || edge === "right" || edge === "bottom"
  }
  implicitWidth: edge === "left" || edge === "right" ? depth : 0
  implicitHeight: edge === "bottom" ? depth : 0
  WlrLayershell.namespace: "omamobile-cutout-safe-area"
  WlrLayershell.layer: WlrLayer.Bottom
  WlrLayershell.keyboardFocus: WlrKeyboardFocus.None
  exclusionMode: ExclusionMode.Normal
  exclusiveZone: depth
  color: "transparent"
  mask: Region {}
}
