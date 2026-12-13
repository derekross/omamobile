// SPDX-License-Identifier: MIT
.pragma library

// Quick settings and the notification shade (omamobile.quicksettings), in
// reach of the status bar (omamobile.bar) and the home screen's downward
// swipe (omamobile.home). Both plugins share the shell's QML engine, so
// QuickSettings.qml publishes its root here and callers reach it through
// ShadeLinkClient.qml, beside this file (as DrawerLink.js does for the
// drawer). The shade's calls are beginPull(expanded), updatePull(progress)
// and endPull(px/s).
//
// Nothing depends on it: without it the status bar still opens quick settings
// through the host.

var shade = null
var watchers = []

function notify() {
  for (var i = 0; i < watchers.length; i++) {
    try { watchers[i].fn(shade) } catch (e) { }
  }
}

function publish(item) {
  shade = item
  notify()
}

function withdraw(item) {
  if (shade !== item) return
  shade = null
  notify()
}

// fn(shade) now, and again whenever the shade comes or goes, until owner
// unwatches.
function watch(owner, fn) {
  watchers.push({ owner: owner, fn: fn })
  try { fn(shade) } catch (e) { }
}

function unwatch(owner) {
  var keep = []
  for (var i = 0; i < watchers.length; i++)
    if (watchers[i].owner !== owner) keep.push(watchers[i])
  watchers = keep
}
