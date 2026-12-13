// SPDX-License-Identifier: MIT
import QtQuick

// Stand-in for Quickshell's WlSessionLock. Setting refuseRemaining > 0 makes
// upcoming `locked = true` requests fail synchronously without emitting
// lockStateChanged, matching a compositor refusing ext-session-lock mid-modeset.
Item {
  id: lock
  objectName: "stubSessionLock"
  default property Component surface
  property bool locked: false
  property bool secure: false
  property int refuseRemaining: 0
  property int lockAttempts: 0
  property bool autoSecure: true
  property bool _refusing: false

  signal lockStateChanged()
  signal secureStateChanged()

  onLockedChanged: {
    if (_refusing) return
    if (locked) {
      lockAttempts += 1
      if (refuseRemaining > 0) {
        refuseRemaining -= 1
        _refusing = true
        locked = false
        _refusing = false
        return
      }
      lockStateChanged()
      if (autoSecure && !secure) secure = true
    } else {
      if (secure) secure = false
      lockStateChanged()
    }
  }

  onSecureChanged: secureStateChanged()
}
