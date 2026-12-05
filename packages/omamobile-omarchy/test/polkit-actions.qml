// SPDX-License-Identifier: MIT
// Patch 0042's OK and Cancel (PolkitActions) under qmltestrunner; test/
// polkit-actions runs this against the patched Omarchy shell. A tap on OK
// accepts as Return does, a tap on Cancel cancels as Escape does; OK takes
// no tap while it is off (also while the PIN field is empty), Cancel none
// while the prompt closes, and only Cancel shows without OK.
import QtQuick
import QtTest
import "plugins/polkit"

Item {
  id: harness
  width: 480
  height: 400

  property int accepts: 0
  property int cancels: 0

  PolkitActions {
    id: actions
    width: 360
    height: implicitHeight
    onAccepted: harness.accepts++
    onCancelled: harness.cancels++
  }

  TestCase {
    name: "PolkitActions"
    when: windowShown

    function find(name) { return findChild(actions, name) }

    function init() {
      harness.accepts = 0
      harness.cancels = 0
      // past the double-click interval, so a tap is a tap, not a double click
      wait(Qt.styleHints.mouseDoubleClickInterval + 50)
      actions.okShown = true
      actions.okEnabled = true
      actions.cancelEnabled = true
      // the Row lays the buttons out again on its next polish
      tryVerify(function() { return find("polkitOkButton").x > find("polkitCancelButton").x })
    }

    function test_buttons_are_large_and_split_the_row() {
      var ok = find("polkitOkButton"), cancel = find("polkitCancelButton")
      verify(ok && cancel, "both buttons")
      verify(ok.height >= 44 && cancel.height >= 44, "thumb-sized: " + ok.height)
      verify(ok.x > cancel.x, "OK on the right")
      compare(ok.width, cancel.width)
    }

    function test_ok_accepts() {
      mouseClick(find("polkitOkButton"))
      compare(harness.accepts, 1)
      compare(harness.cancels, 0)
    }

    function test_cancel_cancels() {
      mouseClick(find("polkitCancelButton"))
      compare(harness.cancels, 1)
      compare(harness.accepts, 0)
    }

    function test_ok_off_takes_no_tap() {
      actions.okEnabled = false
      wait(0)
      mouseClick(find("polkitOkButton"))
      compare(harness.accepts, 0)
      wait(Qt.styleHints.mouseDoubleClickInterval + 50)
      mouseClick(find("polkitCancelButton"))
      compare(harness.cancels, 1)
    }

    // while the prompt closes (300 ms) a second tap must not cancel the next
    // request
    function test_cancel_off_takes_no_tap() {
      actions.cancelEnabled = false
      wait(0)
      mouseClick(find("polkitCancelButton"))
      compare(harness.cancels, 0)
      actions.cancelEnabled = true
      wait(Qt.styleHints.mouseDoubleClickInterval + 50)
      mouseClick(find("polkitCancelButton"))
      compare(harness.cancels, 1)
    }

    function test_cancel_alone_fills_the_row() {
      actions.okShown = false
      wait(0)
      verify(!find("polkitOkButton").visible, "no OK")
      var cancel = find("polkitCancelButton")
      compare(cancel.width, actions.width)
      mouseClick(cancel)
      compare(harness.cancels, 1)
    }
  }
}
