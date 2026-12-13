// SPDX-License-Identifier: MIT
.pragma library

// Recent apps (omamobile.switcher), in reach of the home bar and dock
// swipes (omamobile.launcher). A swipe on the dock has to slide the switcher
// with the finger, a swipe up on the home pill wakes its render loop before
// the hold fires, and a sideways swipe cycles open windows without spawning a
// process. Both plugins share the shell's QML engine, so Switcher.qml
// publishes its root here and Launcher.qml reaches it through
// SwitcherLinkClient.qml, beside this file (as DrawerLink.js does for the
// drawer).
//
// Nothing depends on it: without it the dock and pill still summon recent
// apps through the host.

var switcher = null
var watchers = []

function notify() {
  for (var i = 0; i < watchers.length; i++) {
    try { watchers[i].fn(switcher) } catch (e) { }
  }
}

function publish(item) {
  switcher = item
  notify()
}

function withdraw(item) {
  if (switcher !== item) return
  switcher = null
  notify()
}

// fn(switcher) now, and again whenever the switcher comes or goes, until owner
// unwatches.
function watch(owner, fn) {
  watchers.push({ owner: owner, fn: fn })
  try { fn(switcher) } catch (e) { }
}

function unwatch(owner) {
  var keep = []
  for (var i = 0; i < watchers.length; i++)
    if (watchers[i].owner !== owner) keep.push(watchers[i])
  watchers = keep
}
