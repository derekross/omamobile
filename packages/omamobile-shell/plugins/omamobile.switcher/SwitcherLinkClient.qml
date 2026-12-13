// SPDX-License-Identifier: MIT
import QtQuick
import "SwitcherLink.js" as SwitcherLink

// The launcher's handle on recent apps (SwitcherLink.js says why it exists).
// omamobile.launcher loads this file from here, beside SwitcherLink.js, so
// both plugins share the one script; `switcher` is the switcher's root while
// it is loaded, else null.
Item {
  id: client
  property var switcher: null
  Component.onCompleted: SwitcherLink.watch(client, function(s) { client.switcher = s })
  Component.onDestruction: SwitcherLink.unwatch(client)
}
