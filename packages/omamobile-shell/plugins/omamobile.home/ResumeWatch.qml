// SPDX-License-Identifier: MIT
// Tells when the system has been asleep (omamobile#1205).
//
// SystemClock waits for its next minute or hour on a timer that runs on the
// monotonic clock, which stops in suspend, so after a wake it keeps the time
// it had until what was left of that wait has run: up to a minute, or an hour.
// The Timer here is the same kind, due every `interval` ms awake. When the
// wall clock has moved on by much more than that between two ticks, the system
// was asleep (or the shell stalled; reading the time again does no harm).
//
// `refreshing` is true for one pass of the event loop then. A SystemClock whose
// `enabled` has `&& !watch.refreshing` in it is switched off and on again, and
// reads the time when it is switched on.
import QtQuick

QtObject {
  id: watch

  property int interval: 10000
  // How much later than due a tick must be to count as a sleep
  property int slack: 3000
  property bool refreshing: false
  property double last: Date.now()

  property Timer ticker: Timer {
    interval: watch.interval
    repeat: true
    running: true
    onTriggered: {
      const now = Date.now()
      const late = now - watch.last - watch.interval
      watch.last = now
      if (late > watch.slack) {
        watch.refreshing = true
        Qt.callLater(function () { watch.refreshing = false })
      }
    }
  }
}
