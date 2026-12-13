// SPDX-License-Identifier: MIT
// Exercises Tile.qml's touchSpent long-press flag and sub-sheet swallow guard
// under real touch events via qmltestrunner.
import QtQuick
import QtTest
import "quicksettings"

Item {
  id: top
  width: 360
  height: 360

  property int tileClicks: 0
  property int detailsCalls: 0
  property bool sheetOpen: false
  property bool sheetTouchSpent: false
  property int sheetButtonClicks: 0

  function openSheet(fromLongPress) {
    sheetOpen = true
    sheetTouchSpent = fromLongPress === true
  }

  function releaseSheetGuard() {
    sheetTouchSpent = false
  }

  Tile {
    id: tile
    x: 20
    y: 40
    width: 320
    icon: "󰤨"
    label: "Wi-Fi"
    status: "Connected"
    active: true
    available: true
    details: true
    onClicked: top.tileClicks++
    onDetailsRequested: {
      top.detailsCalls++
      top.openSheet(tile.touchSpent)
    }
  }

  // Stand-in sub-sheet mirroring WifiPanel / BluetoothPanel's touchSpentGuard
  Item {
    id: subSheet
    anchors.fill: parent
    visible: top.sheetOpen

    Rectangle {
      id: sheetButton
      anchors.centerIn: parent
      width: 240
      height: 80
      color: "#333333"

      MouseArea {
        anchors.fill: parent
        onClicked: top.sheetButtonClicks++
      }
    }

    MouseArea {
      id: touchSpentGuard
      anchors.fill: parent
      visible: top.sheetTouchSpent
      enabled: top.sheetTouchSpent
      onReleased: top.releaseSheetGuard()
      onCanceled: top.releaseSheetGuard()
    }
  }

  TestCase {
    id: test
    name: "TileLongPressGuard"
    when: windowShown

    function init() {
      top.tileClicks = 0
      top.detailsCalls = 0
      top.sheetOpen = false
      top.sheetTouchSpent = false
      top.sheetButtonClicks = 0
      tile.touchSpent = false
      wait(30)
    }

    function tapAt(x, y) {
      var t = touchEvent(top)
      t.press(0, top, x, y).commit()
      t.release(0, top, x, y).commit()
      wait(30)
    }

    function test_short_tap_toggles_without_spending_touch() {
      var p = tile.mapToItem(top, 80, tile.height / 2)
      tapAt(p.x, p.y)
      compare(top.tileClicks, 1)
      compare(top.detailsCalls, 0)
      verify(!tile.touchSpent)
      verify(!top.sheetOpen)
    }

    function test_chevron_tap_opens_sheet_without_swallow_guard() {
      var p = tile.mapToItem(top, tile.width - 16, tile.height / 2)
      tapAt(p.x, p.y)
      compare(top.tileClicks, 0)
      compare(top.detailsCalls, 1)
      verify(top.sheetOpen)
      verify(!top.sheetTouchSpent, "chevron tap needs no long-press guard")

      // Sheet button accepts an immediate tap
      var btn = sheetButton.mapToItem(top, sheetButton.width / 2, sheetButton.height / 2)
      tapAt(btn.x, btn.y)
      compare(top.sheetButtonClicks, 1)
    }

    function test_long_press_arms_guard_and_swallows_stray_touch() {
      var p = tile.mapToItem(top, 80, tile.height / 2)
      var t = touchEvent(top)
      t.press(0, top, p.x, p.y).commit()
      wait(550)
      compare(top.detailsCalls, 1, "long-press opened sub-sheet")
      compare(top.tileClicks, 0, "long-press did not toggle tile")
      verify(tile.touchSpent, "tile marked touchSpent during hold")
      verify(top.sheetOpen)
      verify(top.sheetTouchSpent, "sub-sheet guard armed while finger is still down")
      t.release(0, top, p.x, p.y).commit()
      wait(30)
      compare(top.tileClicks, 0, "release after long-press did not toggle tile")
      verify(!tile.touchSpent, "tile touchSpent cleared after lift-off")

      // A stray touch landing on the newly opened sheet while guard is armed is swallowed
      var btn = sheetButton.mapToItem(top, sheetButton.width / 2, sheetButton.height / 2)
      tapAt(btn.x, btn.y)
      compare(top.sheetButtonClicks, 0, "stray touch swallowed by touchSpentGuard")
      verify(!top.sheetTouchSpent, "guard clears on stray touch release")

      // The next deliberate tap reaches the sheet button
      tapAt(btn.x, btn.y)
      compare(top.sheetButtonClicks, 1, "deliberate tap after lift-off clicks button")
    }
  }
}
