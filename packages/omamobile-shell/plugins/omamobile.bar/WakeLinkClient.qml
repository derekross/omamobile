// SPDX-License-Identifier: MIT
import QtQuick
import "WakeLink.js" as WakeLink

// Other shell plugins load this file from omamobile.bar so every plugin in
// the shell's QML engine shares the single WakeLink.js library. `wakeSerial`
// increments on every logind PrepareForSleep(false) resume.
Item {
  id: client
  property int wakeSerial: 0
  Component.onCompleted: WakeLink.watch(client, function(s) { client.wakeSerial = s })
  Component.onDestruction: WakeLink.unwatch(client)
}
