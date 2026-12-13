// SPDX-License-Identifier: MIT
// Behavioral tests for patch 0040 under qmltestrunner:
//   - Touch hold pauses toast expiry without resetting remaining time
//   - Axis-locked swipe-up and sideways dismissal (swipe-down untouched)
//   - Reply mode disables and cancels swipes
//   - Style.reduceMotion defaults to true under QT_QUICK_BACKEND=software
//     unless explicitly overridden in shell.toml
import QtQuick
import QtTest
import Quickshell
import qs.Commons as Commons
import "plugins/notifications"

Item {
  id: harness
  width: 480
  height: 400

  property int dismissedCount: 0
  property int expiredCount: 0
  property int activatedCount: 0
  property var toast: null

  Component {
    id: toastComponent
    Toast {
      x: 40
      y: 140
      cardWidth: 380
      row: ({
        key: "n1",
        app: "Chat",
        source: "Chat",
        summary: "Hello there",
        body: "Tap to open or hold to read",
        bodyRich: "Tap to open or hold to read",
        urgency: 1,
        ts: Math.floor(Date.now() / 1000),
        duration: 1200
      })
      place: ({ y: 0, scale: 1, opacity: 1, z: 1, front: true, hidden: false, leaving: false })
      drawnHeight: targetHeight
      onDismissed: harness.dismissedCount += 1
      onExpired: harness.expiredCount += 1
      onActivated: harness.activatedCount += 1
    }
  }

  TestCase {
    id: tc
    name: "ToastTouchAndSoftwareMotion"
    when: windowShown

    function init() {
      harness.dismissedCount = 0
      harness.expiredCount = 0
      harness.activatedCount = 0
      Quickshell.responder = null
      Quickshell.vars = ({})
      Commons.Color.loadShell("")
      Commons.Color.loadUserShell("")
      Commons.Style.hyprAnimationsDisabled = false
      Commons.Style.animationsProc.running = false
      if (harness.toast) {
        harness.toast.destroy()
        harness.toast = null
      }
      harness.toast = toastComponent.createObject(harness)
      verify(harness.toast !== null)
      waitForRendering(harness.toast)
    }

    function cleanup() {
      if (harness.toast) {
        harness.toast.destroy()
        harness.toast = null
      }
      Quickshell.responder = null
      Quickshell.vars = ({})
      Commons.Color.loadShell("")
      Commons.Color.loadUserShell("")
      Commons.Style.hyprAnimationsDisabled = false
      Commons.Style.animationsProc.running = false
    }

    function test_touch_hold_pauses_expiry() {
      var c = harness.toast
      compare(c.fingerHeld, false)
      compare(c.ticking, true)

      var cx = Math.round(c.width / 2)
      var cy = Math.round(c.height / 2)
      var touch = touchEvent(c)
      touch.press(0, c, cx, cy)
      touch.commit()

      compare(c.fingerHeld, true, "fingerHeld becomes true on touch press")
      compare(c.ticking, false, "ticking pauses while fingerHeld")
      var heldRemaining = c.remaining
      wait(700)
      compare(c.remaining, heldRemaining, "remaining does not decrease while held")
      compare(harness.expiredCount, 0)

      touch.release(0, c, cx, cy)
      touch.commit()
      compare(c.fingerHeld, false, "fingerHeld clears on release")
      compare(c.ticking, true, "ticking resumes after release")
      tryCompare(harness, "expiredCount", 1, 2200)
    }

    function test_hovered_pauses_expiry_and_mouse_does_not_set_fingerHeld() {
      var c = harness.toast
      compare(c.ticking, true)
      c.hovered = true
      compare(c.ticking, false, "hovered pauses ticking")
      c.hovered = false
      compare(c.ticking, true)

      mousePress(c, Math.round(c.width / 2), Math.round(c.height / 2))
      compare(c.fingerHeld, false, "mouse press does not activate touch-only fingerHeld")
      mouseRelease(c, Math.round(c.width / 2), Math.round(c.height / 2))
    }

    function test_touch_tap_still_activates() {
      var c = harness.toast
      var cx = Math.round(c.width / 2)
      var cy = Math.round(c.height / 2)
      var touch = touchEvent(c)
      touch.press(0, c, cx, cy)
      touch.commit()
      touch.release(0, c, cx, cy)
      touch.commit()
      compare(harness.activatedCount, 1, "tap activates toast")
      compare(harness.dismissedCount, 0)
    }

    function test_swipe_up_dismisses_and_locks_axis() {
      var c = harness.toast
      var cx = Math.round(c.width / 2)
      var cy = Math.round(c.height / 2)
      var touch = touchEvent(c)
      touch.press(0, c, cx, cy)
      touch.commit()
      wait(16)
      // Move upward first to lock vertical axis, then drift horizontally.
      for (var step = 1; step <= 6; step++) {
        touch.move(0, c, cx + (step > 2 ? (step - 2) * 14 : 1), cy - step * 10)
        touch.commit()
        wait(16)
      }
      compare(c.swipeAxis, "y", "axis locked to vertical upward")
      verify(c.swipeOffsetY <= -50, "toast translated upward")
      compare(c.swipeOffset, 0, "horizontal offset stays 0 during vertical lock")
      compare(c.ticking, false, "ticking paused while dragging")
      touch.release(0, c, cx + 56, cy - 60)
      touch.commit()
      wait(16)
      compare(harness.dismissedCount, 1, "swipe up past threshold dismisses")
      compare(c.swipeOffset, 0)
      compare(c.swipeOffsetY, 0)
      compare(c.swipeAxis, "")
    }

    function test_swipe_up_short_snaps_back() {
      var c = harness.toast
      var cx = Math.round(c.width / 2)
      var cy = Math.round(c.height / 2)
      var touch = touchEvent(c)
      touch.press(0, c, cx, cy)
      touch.commit()
      wait(16)
      touch.move(0, c, cx, cy - 10)
      touch.commit()
      wait(16)
      touch.move(0, c, cx, cy - 20)
      touch.commit()
      wait(16)
      compare(c.swipeAxis, "y")
      compare(c.swipeOffsetY, -20)
      touch.release(0, c, cx, cy - 20)
      touch.commit()
      wait(16)
      compare(harness.dismissedCount, 0, "short swipe up does not dismiss")
      compare(c.swipeOffsetY, 0)
      compare(c.swipeAxis, "")
    }

    function test_swipe_down_untouched() {
      var c = harness.toast
      var cx = Math.round(c.width / 2)
      var cy = Math.round(c.height / 2)
      var touch = touchEvent(c)
      touch.press(0, c, cx, cy)
      touch.commit()
      wait(16)
      for (var step = 1; step <= 6; step++) {
        touch.move(0, c, cx + 2, cy + step * 10)
        touch.commit()
        wait(16)
      }
      compare(c.swipeAxis, "down", "downward drag locked to ignored down axis")
      compare(c.swipeOffset, 0, "no X movement on swipe down")
      compare(c.swipeOffsetY, 0, "no Y movement on swipe down")
      // Even reversing upward during the same downward gesture stays ignored.
      touch.move(0, c, cx + 2, cy - 60)
      touch.commit()
      wait(16)
      compare(c.swipeOffsetY, 0)
      touch.release(0, c, cx + 2, cy - 60)
      touch.commit()
      wait(16)
      compare(harness.dismissedCount, 0, "swipe down does not dismiss")
      compare(c.swipeOffset, 0)
      compare(c.swipeOffsetY, 0)
      compare(c.swipeAxis, "")
    }

    function test_swipe_horizontal_dismisses_and_locks_axis() {
      var c = harness.toast
      var cx = Math.round(c.width / 2)
      var cy = Math.round(c.height / 2)
      var touch = touchEvent(c)
      touch.press(0, c, cx, cy)
      touch.commit()
      wait(16)
      // Move sideways first to lock X axis, then drift upward diagonally.
      for (var step = 1; step <= 11; step++) {
        touch.move(0, c, cx + step * 10, cy - (step > 2 ? (step - 2) * 8 : 1))
        touch.commit()
        wait(16)
      }
      compare(c.swipeAxis, "x", "axis locked to horizontal")
      verify(c.swipeOffset >= 100, "toast translated horizontally")
      compare(c.swipeOffsetY, 0, "vertical offset stays 0 during horizontal lock")
      touch.release(0, c, cx + 110, cy - 72)
      touch.commit()
      wait(16)
      compare(harness.dismissedCount, 1, "horizontal swipe past threshold dismisses")
    }

    function test_swipe_disabled_and_cancelled_when_reply_open() {
      var c = harness.toast
      c.replyPlaceholder = "Reply"
      c.replyOpen = true
      var cx = Math.round(c.width / 2)
      var cy = Math.round(c.height / 2)
      var touch = touchEvent(c)
      touch.press(0, c, cx, cy)
      touch.commit()
      wait(16)
      for (var step = 1; step <= 6; step++) {
        touch.move(0, c, cx, cy - step * 10)
        touch.commit()
        wait(16)
      }
      compare(c.swipeOffsetY, 0, "swipe disabled while replyOpen")
      touch.release(0, c, cx, cy - 60)
      touch.commit()
      wait(16)
      compare(harness.dismissedCount, 0, "no dismiss while replyOpen")

      // Opening reply mid-drag cancels cleanly without dismissing.
      c.replyOpen = false
      touch = touchEvent(c)
      touch.press(0, c, cx, cy)
      touch.commit()
      wait(16)
      for (var s = 1; s <= 6; s++) {
        touch.move(0, c, cx, cy - s * 10)
        touch.commit()
        wait(16)
      }
      verify(c.swipeOffsetY <= -50)
      c.replyOpen = true
      compare(c.swipeOffsetY, 0, "mid-drag replyOpen resets swipeOffsetY")
      compare(c.swipeAxis, "", "mid-drag replyOpen resets swipeAxis")
      touch.release(0, c, cx, cy - 60)
      touch.commit()
      wait(16)
      compare(harness.dismissedCount, 0, "mid-drag cancellation does not dismiss")
    }

    function test_software_renderer_reduce_motion() {
      // GPU / default: reduceMotion stays false when Hyprland animations are on.
      Quickshell.vars = ({})
      compare(Commons.Style.softwareRenderer, false)
      compare(Commons.Style.reduceMotion, false)
      compare(Commons.Style.duration(150), 150)

      // Software renderer: reduceMotion defaults to true.
      Quickshell.vars = ({ QT_QUICK_BACKEND: "software" })
      compare(Commons.Style.softwareRenderer, true)
      compare(Commons.Style.reduceMotion, true)
      compare(Commons.Style.duration(150), 0)

      // Hyprland reporting animations:enabled=true keeps software reduceMotion on.
      Quickshell.responder = function(argv) {
        if (argv.indexOf("animations:enabled") >= 0) return '{"bool": true}'
        return null
      }
      Commons.Style.animationsProc.running = false
      Commons.Style.refresh()
      wait(50)
      compare(Commons.Style.reduceMotion, true, "hyprctl animations:enabled=true keeps software reduceMotion on")
      compare(Commons.Style.duration(150), 0)

      // Explicit user shell.toml override disables reduceMotion even on software.
      Commons.Color.loadUserShell("[motion]\nreduce-motion = false\n")
      compare(Commons.Style.reduceMotion, false, "user shell.toml override disables reduceMotion")
      compare(Commons.Style.duration(150), 150)

      // Clearing user override returns to the software default (true).
      Commons.Color.loadUserShell("")
      compare(Commons.Style.reduceMotion, true)
      compare(Commons.Style.duration(150), 0)

      // Back to GPU device: Hyprland animations:enabled=false still enables reduceMotion.
      Quickshell.vars = ({ QT_QUICK_BACKEND: "rhi" })
      compare(Commons.Style.softwareRenderer, false)
      compare(Commons.Style.reduceMotion, false)
      Quickshell.responder = function(argv) {
        if (argv.indexOf("animations:enabled") >= 0) return '{"bool": false}'
        return null
      }
      Commons.Style.animationsProc.running = false
      Commons.Style.refresh()
      tryCompare(Commons.Style, "reduceMotion", true, 500, "GPU device respects hyprctl animations:enabled=false")
      compare(Commons.Style.duration(150), 0)
    }
  }
}
