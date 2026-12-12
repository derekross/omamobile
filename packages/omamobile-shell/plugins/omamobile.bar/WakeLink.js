// SPDX-License-Identifier: MIT
.pragma library

// Resume notifications shared across omamobile-shell plugins. Quickshell's
// SystemClock arms a CLOCK_MONOTONIC timer for the time left until the next
// minute or hour boundary, so after a suspend it holds the pre-suspend time
// until that remainder runs out. Bar.qml watches logind's PrepareForSleep
// signal once for the whole shell and calls notifyWake() on resume; plugins
// that load WakeLinkClient.qml toggle their SystemClock off and back on so
// it reads the wall clock immediately.

var serial = 0
var watchers = []

function parseWakeLine(line) {
  return /PrepareForSleep\s*\(\s*false\s*,?\s*\)/.test(String(line || ""))
}

function notifyWake() {
  serial += 1
  for (var i = 0; i < watchers.length; i++) {
    try { watchers[i].fn(serial) } catch (e) { }
  }
  return serial
}

function watch(owner, fn) {
  watchers.push({ owner: owner, fn: fn })
  try { fn(serial) } catch (e) { }
}

function unwatch(owner) {
  var keep = []
  for (var i = 0; i < watchers.length; i++)
    if (watchers[i].owner !== owner) keep.push(watchers[i])
  watchers = keep
}
