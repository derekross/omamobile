// SPDX-License-Identifier: MIT
import QtQuick
import "ShadeLink.js" as ShadeLink

// A handle on quick settings / the notification shade (ShadeLink.js says why
// it exists). omamobile.bar and omamobile.home load this file from here,
// beside ShadeLink.js, so every plugin shares the one script; `shade` is the
// quick-settings root while it is loaded, else null.
Item {
  id: client
  property var shade: null
  Component.onCompleted: ShadeLink.watch(client, function(s) { client.shade = s })
  Component.onDestruction: ShadeLink.unwatch(client)
}
