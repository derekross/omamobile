// SPDX-License-Identifier: MIT
import QtQuick

// Instantiates a heavy sub-panel on first request and unloads it after a short
// reuse grace period once closed, unless an async operation keeps it alive.
// Calling load() instantiates synchronously and returns the live item.
Loader {
  id: loader

  property bool requested: false
  property bool keepAlive: false
  property int graceMs: 1500

  active: false

  function load() {
    unloadTimer.stop()
    requested = true
    if (!active) active = true
    return item
  }

  function release() {
    requested = false
    scheduleUnload()
  }

  function scheduleUnload() {
    if (requested || keepAlive) {
      unloadTimer.stop()
      return
    }
    if (active) unloadTimer.restart()
  }

  onRequestedChanged: {
    if (requested) {
      unloadTimer.stop()
      if (!active) active = true
    } else {
      scheduleUnload()
    }
  }

  onKeepAliveChanged: scheduleUnload()

  Timer {
    id: unloadTimer
    interval: loader.graceMs
    onTriggered: if (!loader.requested && !loader.keepAlive) loader.active = false
  }
}
