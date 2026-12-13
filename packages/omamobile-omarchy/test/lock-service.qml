// SPDX-License-Identifier: MIT
// Patch 0040's lock Service behavior under qmltestrunner:
//  - transient compositor refusal of sessionLock.locked = true (without
//    lockStateChanged) retries with bounded backoff and stops immediately on
//    lock confirmation, unlock/cancel, or retry exhaustion;
//  - active Quickshell.watchFiles pauses while locked (without enabling it
//    when disabled by env or already off), restores on unlock, and runs a
//    clean deferred Quickshell.reload(false) only once unlocked when shell
//    files changed on disk during the lock.
import QtQuick
import QtTest
import Quickshell
import "plugins/lock" as Lock
import "TestEnv.js" as TestEnv

Item {
  id: harness
  width: 480
  height: 1040

  readonly property string home: TestEnv.HOME
  property var service: null
  property var sessionLock: null
  property var events: []
  property var watchCheckAnswer: ""
  property int watchCheckRuns: 0
  property bool holdWatchCheck: false

  Component {
    id: serviceComponent
    Lock.Service {
      omarchyPath: "/stub/omarchy"
    }
  }

  function findData(rootObj, pred) {
    if (!rootObj) return null
    var list = rootObj.data || []
    for (var i = 0; i < list.length; i++) {
      if (pred(list[i])) return list[i]
    }
    return null
  }

  function findAllData(rootObj, pred) {
    var out = []
    if (!rootObj) return out
    var list = rootObj.data || []
    for (var i = 0; i < list.length; i++) {
      if (pred(list[i])) out.push(list[i])
    }
    return out
  }

  function watchCheckProc() {
    return findData(service, function(o) {
      return o && Array.isArray(o.command) && o.command.length >= 3 && String(o.command[2]).indexOf("echo changed") >= 0
    })
  }

  function retryTimer() {
    var timers = findAllData(service, function(o) {
      return o && o.hasOwnProperty("interval") && o.hasOwnProperty("repeat") && o.hasOwnProperty("running") && o.repeat === false
    })
    for (var i = 0; i < timers.length; i++) {
      var iv = timers[i].interval
      if (iv === 50 || iv === 150 || iv === 400) return timers[i]
    }
    return null
  }

  function makeService(opts) {
    opts = opts || {}
    if (service) {
      service.destroy()
      service = null
      sessionLock = null
    }
    events = []
    watchCheckRuns = 0
    holdWatchCheck = false
    watchCheckAnswer = opts.watchCheckAnswer !== undefined ? opts.watchCheckAnswer : ""

    var vars = { HOME: home, USER: "tester", OMARCHY_PATH: "/stub/omarchy" }
    if (opts.disableEnv !== undefined) vars["QS_DISABLE_FILE_WATCHER"] = opts.disableEnv
    Quickshell.vars = vars
    Quickshell.files = { "/etc/pam.d/omarchy-lock-password": "auth required pam_unix.so\n" }
    Quickshell.screens = opts.screens !== undefined ? opts.screens : [{ name: "DSI-1", width: 480, height: 1040 }]
    Quickshell.shellDir = "/stub/shell"
    Quickshell.watchFiles = opts.watchFiles !== undefined ? opts.watchFiles : true
    Quickshell.reloads = 0
    Quickshell.started = []
    Quickshell.executed = []
    Quickshell.responder = function(argv) {
      var cmd = Array.isArray(argv) ? argv.join(" ") : ""
      if (cmd.indexOf("echo changed") >= 0) {
        harness.watchCheckRuns += 1
        return harness.holdWatchCheck ? null : harness.watchCheckAnswer
      }
      if (cmd.indexOf("omarchy-hyprland-session-lock-stranded") >= 0) return ""
      if (cmd.indexOf("fprintd-list") >= 0) return "no\n"
      return ""
    }

    service = serviceComponent.createObject(harness)
    sessionLock = findData(service, function(o) { return o && o.objectName === "stubSessionLock" })
    service.lastEventChanged.connect(function() {
      harness.events = harness.events.concat([service.lastEvent])
    })
    return service
  }

  TestCase {
    id: test
    name: "LockService"
    when: windowShown

    function cleanup() {
      if (harness.service) {
        harness.service.destroy()
        harness.service = null
        harness.sessionLock = null
      }
    }

    function test_01_retries_transient_refusal_then_stops_on_lock() {
      var svc = harness.makeService({ watchFiles: true })
      verify(harness.sessionLock !== null, "found stub WlSessionLock")
      tryCompare(svc, "passwordPamConfigured", true, 1000)

      // Refuse the first 3 attempts silently (no lockStateChanged).
      harness.sessionLock.refuseRemaining = 3
      verify(svc.beginLock(), "beginLock accepted")

      // Wait for stabilize timer (500ms) + retries (50ms + 150ms + 400ms).
      tryCompare(harness.sessionLock, "locked", true, 3000)
      tryCompare(harness.sessionLock, "secure", true, 1000)
      compare(harness.sessionLock.lockAttempts, 4, "1 initial + 3 retries succeeded on 4th attempt")
      compare(svc.sessionLockRetryAttempts, 0, "retry count reset on confirmation")
      compare(svc.pendingSessionLock, false, "no longer pending once locked")

      var joined = harness.events.join("\n")
      verify(joined.indexOf("lock-retry: attempt=1 delay=50") >= 0, "recorded 50ms first retry")
      verify(joined.indexOf("lock-retry: attempt=2 delay=150") >= 0, "recorded 150ms second retry")
      verify(joined.indexOf("lock-retry: attempt=3 delay=400") >= 0, "recorded 400ms third retry")

      var rt = harness.retryTimer()
      verify(rt === null || !rt.running, "retry timer stopped on confirmation")

      // Confirm no extra attempts happen after lock is confirmed.
      wait(500)
      compare(harness.sessionLock.lockAttempts, 4, "no further lock attempts after confirmation")
    }

    function test_02_unlock_stops_pending_retry_immediately() {
      var svc = harness.makeService({ watchFiles: true })
      tryCompare(svc, "passwordPamConfigured", true, 1000)

      harness.sessionLock.refuseRemaining = 20
      verify(svc.beginLock())
      tryVerify(function() { return svc.sessionLockRetryAttempts >= 1 }, 2000)
      var attemptsBefore = harness.sessionLock.lockAttempts

      svc.finishUnlock()
      compare(svc.lockRequested, false)
      compare(svc.pendingSessionLock, false)
      compare(svc.sessionLockRetryAttempts, 0)
      var rt = harness.retryTimer()
      verify(rt === null || !rt.running, "retry timer stopped immediately on unlock")

      wait(500)
      compare(harness.sessionLock.lockAttempts, attemptsBefore, "no lock attempts after unlock")
    }

    function test_03_retry_exhaustion_is_bounded_and_rearms_on_new_screen() {
      var svc = harness.makeService({ watchFiles: true })
      tryCompare(svc, "passwordPamConfigured", true, 1000)

      harness.sessionLock.refuseRemaining = 99
      verify(svc.beginLock())

      tryVerify(function() {
        return svc.lastEvent === "lock-retry-exhausted: attempts=10"
      }, 6000)
      compare(harness.sessionLock.lockAttempts, 11, "1 initial + 10 bounded retries")
      compare(svc.pendingSessionLock, false, "pending cleared when retries exhausted")
      var rt = harness.retryTimer()
      verify(rt === null || !rt.running, "retry timer stopped after exhaustion")

      wait(500)
      compare(harness.sessionLock.lockAttempts, 11, "no busy-loop after exhaustion")

      // A new screen arriving after modeset recovery re-arms lock attempts.
      harness.sessionLock.refuseRemaining = 0
      Quickshell.screens = [
        { name: "DSI-1", width: 480, height: 1040 },
        { name: "DP-1", width: 1920, height: 1080 }
      ]
      tryCompare(harness.sessionLock, "locked", true, 1000)
      compare(svc.sessionLockRetryAttempts, 0)
    }

    function test_04_watch_files_pauses_while_locked_no_change_no_reload() {
      var svc = harness.makeService({ watchFiles: true, watchCheckAnswer: "" })
      tryCompare(svc, "passwordPamConfigured", true, 1000)
      compare(Quickshell.watchFiles, true)

      verify(svc.beginLock())
      compare(Quickshell.watchFiles, false, "watchFiles paused immediately on beginLock")
      compare(svc.watchFilesPaused, true)
      verify(svc.watchFilesPausedAtMs > 0, "lock timestamp recorded")

      // Attempting to re-enable watchFiles mid-lock is forced back off.
      Quickshell.watchFiles = true
      compare(Quickshell.watchFiles, false, "watchFiles kept paused while locked")

      tryCompare(harness.sessionLock, "secure", true, 1500)
      compare(Quickshell.reloads, 0, "no reload while locked")

      svc.finishUnlock()
      compare(Quickshell.watchFiles, true, "watchFiles restored after unlock")
      compare(svc.watchFilesPaused, false)
      tryCompare(harness, "watchCheckRuns", 1, 1000)
      wait(100)
      compare(Quickshell.reloads, 0, "no reload when shell files did not change")
    }

    function test_05_watch_files_defers_reload_until_unlock_when_files_changed() {
      var svc = harness.makeService({ watchFiles: true, watchCheckAnswer: "changed\n" })
      tryCompare(svc, "passwordPamConfigured", true, 1000)

      verify(svc.beginLock())
      tryCompare(harness.sessionLock, "secure", true, 1500)
      compare(Quickshell.watchFiles, false)
      compare(Quickshell.reloads, 0, "no mid-lock reload")

      svc.finishUnlock()
      compare(Quickshell.watchFiles, true)
      tryCompare(Quickshell, "reloads", 1, 1000)
      compare(svc.deferredReloadPending, false)
    }

    function test_06_relock_during_post_unlock_check_defers_reload_again() {
      var svc = harness.makeService({ watchFiles: true, watchCheckAnswer: "changed\n" })
      tryCompare(svc, "passwordPamConfigured", true, 1000)

      verify(svc.beginLock())
      tryCompare(harness.sessionLock, "secure", true, 1500)

      // Hold the post-unlock check open while we re-lock before it finishes.
      harness.holdWatchCheck = true
      svc.finishUnlock()
      tryCompare(harness, "watchCheckRuns", 1, 1000)
      var proc = harness.watchCheckProc()
      verify(proc !== null && proc.running, "watchFilesCheckProc is in flight")

      verify(svc.beginLock(), "re-lock while check in flight")
      compare(Quickshell.watchFiles, false)

      // Complete the in-flight check with "changed" while locked.
      proc.stdout.text = "changed\n"
      proc.stdout.streamFinished()
      proc.running = false
      proc.exited(0, 0)

      compare(Quickshell.reloads, 0, "never reloads after re-locking")
      compare(svc.deferredReloadPending, true, "marked deferred reload pending")

      // Unlocking again now performs the deferred reload cleanly.
      harness.holdWatchCheck = false
      svc.finishUnlock()
      compare(Quickshell.watchFiles, true)
      compare(Quickshell.reloads, 1, "deferred reload runs once unlocked")
      compare(svc.deferredReloadPending, false)
    }

    function test_07_respects_disabled_file_watcher_env_and_flag() {
      // Case A: QS_DISABLE_FILE_WATCHER=1 (normal omarchy-launch-shell env).
      var svc = harness.makeService({ disableEnv: "1", watchFiles: false, watchCheckAnswer: "changed\n" })
      tryCompare(svc, "passwordPamConfigured", true, 1000)

      verify(svc.beginLock())
      tryCompare(harness.sessionLock, "secure", true, 1500)
      compare(svc.watchFilesPaused, false)
      compare(Quickshell.watchFiles, false)

      svc.finishUnlock()
      compare(Quickshell.watchFiles, false, "stays off when QS_DISABLE_FILE_WATCHER=1")
      wait(100)
      compare(harness.watchCheckRuns, 0, "does not scan when watcher was disabled")
      compare(Quickshell.reloads, 0, "never reloads when watcher was disabled")

      // Case B: No env var, but watchFiles was already false.
      svc = harness.makeService({ watchFiles: false, watchCheckAnswer: "changed\n" })
      tryCompare(svc, "passwordPamConfigured", true, 1000)

      verify(svc.beginLock())
      tryCompare(harness.sessionLock, "secure", true, 1500)
      compare(svc.watchFilesPaused, false)
      compare(Quickshell.watchFiles, false)

      svc.finishUnlock()
      compare(Quickshell.watchFiles, false, "stays off when watchFiles started false")
      wait(100)
      compare(harness.watchCheckRuns, 0)
      compare(Quickshell.reloads, 0)
    }
  }
}
