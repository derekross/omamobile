// SPDX-License-Identifier: MIT
// Node tests for plugins/omamobile.bar/WakeLink.js and the suspend-resume
// SystemClock wiring across omamobile-shell (#1205). Run by test/all.
"use strict"
const assert = require("assert")
const fs = require("fs")
const path = require("path")
const vm = require("vm")

const root = path.join(__dirname, "..")
const file = path.join(root, "plugins/omamobile.bar/WakeLink.js")
const source = fs.readFileSync(file, "utf8")
assert.ok(/^\.pragma library$/m.test(source), "WakeLink.js is a .pragma library")

function load() {
  const box = {}
  vm.createContext(box)
  vm.runInContext(source.replace(/^\.pragma library$/m, ""), box, { filename: file })
  return box
}

function read(rel) {
  return fs.readFileSync(path.join(root, rel), "utf8")
}

const tests = []
const test = (name, fn) => tests.push([name, fn])

test("parseWakeLine matches only PrepareForSleep(false)", () => {
  const W = load()
  assert.strictEqual(
    W.parseWakeLine("/org/freedesktop/login1: org.freedesktop.login1.Manager.PrepareForSleep (false,)"),
    true)
  assert.strictEqual(
    W.parseWakeLine("/org/freedesktop/login1: org.freedesktop.login1.Manager.PrepareForSleep (false)"),
    true)
  assert.strictEqual(
    W.parseWakeLine("/org/freedesktop/login1: org.freedesktop.login1.Manager.PrepareForSleep (true,)"),
    false)
  assert.strictEqual(
    W.parseWakeLine("/org/freedesktop/login1: org.freedesktop.login1.Manager.SessionNew ('4', objectpath '/org/freedesktop/login1/session/_34')"),
    false)
  assert.strictEqual(W.parseWakeLine(""), false)
  assert.strictEqual(W.parseWakeLine(null), false)
})

test("watch, notifyWake and unwatch track resume serials", () => {
  const W = load()
  const a = {}, b = {}
  const seenA = [], seenB = []
  W.watch(a, (s) => seenA.push(s))
  W.watch(b, (s) => seenB.push(s))
  assert.deepStrictEqual(seenA, [0])
  assert.deepStrictEqual(seenB, [0])

  assert.strictEqual(W.notifyWake(), 1)
  assert.deepStrictEqual(seenA, [0, 1])
  assert.deepStrictEqual(seenB, [0, 1])

  W.unwatch(a)
  assert.strictEqual(W.notifyWake(), 2)
  assert.deepStrictEqual(seenA, [0, 1])
  assert.deepStrictEqual(seenB, [0, 1, 2])
})

test("shell SystemClock instances resync on wake and stop when hidden", () => {
  const bar = read("plugins/omamobile.bar/Bar.qml")
  assert.ok(bar.includes('import "WakeLink.js" as WakeLink'), "Bar imports WakeLink")
  assert.ok(bar.includes("enabled: !root.clockResyncing"), "Bar clock toggles on resync")
  assert.ok(bar.includes("WakeLink.parseWakeLine(line)"), "Bar parses PrepareForSleep(false)")
  assert.ok(bar.includes("WakeLink.notifyWake()"), "Bar broadcasts wake to other plugins")

  const qs = read("plugins/omamobile.quicksettings/QuickSettings.qml")
  assert.ok(qs.includes('WakeLinkClient.qml'), "QuickSettings loads WakeLinkClient")
  assert.ok(qs.includes("enabled: root.opened && !root.clockResyncing"),
    "QuickSettings clock is off when closed and resyncs on wake")

  const home = read("plugins/omamobile.home/Home.qml")
  assert.ok(home.includes('WakeLinkClient.qml'), "Home loads WakeLinkClient")
  assert.ok(home.includes("function pageShown(index) { return !wakeResyncing && HomeModel.pageShown(index, currentPage, pagesMoving, homeShown) }"),
    "Home toggles pageShown on wake to refresh widget clocks")

  const countdown = read("widgets/examples/countdown/Widget.qml")
  assert.ok(countdown.includes("enabled: !widget.host || widget.host.shown"),
    "countdown example widget stops while hidden and refreshes on wake")
})

let failed = 0
for (const [name, fn] of tests) {
  try {
    fn()
    console.log("ok - " + name)
  } catch (err) {
    failed++
    console.error("not ok - " + name + ": " + err.message)
  }
}
process.exit(failed ? 1 : 0)
