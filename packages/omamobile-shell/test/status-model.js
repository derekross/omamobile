// SPDX-License-Identifier: MIT
// Node tests for plugins/omamobile.bar/StatusModel.js: the mobile network
// and the call chip. Run by test/all.
"use strict"
const assert = require("assert")
const path = require("path")
const M = require(path.join(__dirname, "../plugins/omamobile.bar/StatusModel.js"))
const cp = (c) => String.fromCodePoint(c)

assert.strictEqual(M.cellGlyph(null), "", "no watcher, no icon")
assert.strictEqual(M.cellGlyph(M.parseCell('{"modem":false,"state":"none"}')), "", "no modem, no icon")
const c = (o) => Object.assign({ modem: true, state: "registered", strength: -1, tech: "LTE", roaming: false }, o)
assert.strictEqual(M.cellGlyph(c({ state: "no-sim" })), cp(0xF0783))
assert.strictEqual(M.cellText(c({ state: "no-sim" })), "No SIM")
assert.strictEqual(M.cellText(c({ state: "locked" })), "SIM locked")
assert.strictEqual(M.cellGlyph(c({ state: "off" })), cp(0xF001D), "radio off is the airplane")
assert.strictEqual(M.cellGlyph(c({ state: "searching" })), cp(0xF08BF))
assert.strictEqual(M.cellText(c({ state: "searching" })), "")
assert.strictEqual(M.cellGlyph(c({})), cp(0xF08BF), "registered with no reading: empty bars, not off")
assert.strictEqual(M.cellGlyph(c({ strength: 90 })), cp(0xF08BE))
assert.strictEqual(M.cellText(c({})), "LTE")
assert.strictEqual(M.cellText(c({ roaming: true })), "LTE R")
assert.strictEqual(M.cellText(c({ tech: "", roaming: true })), "R")
assert.strictEqual(M.parseCell("nope"), null)
assert.strictEqual(M.cellGlyph(c({ state: "connected", strength: 90, data: false })), cp(0xF0783), "mobile data off: crossed out, as the tile")
assert.strictEqual(M.cellGlyph(c({ state: "connected", strength: 90, data: true })), cp(0xF08BE))
assert.strictEqual(M.cellGlyph(M.parseCell('{"modem":true,"state":"connected","strength":90,"tech":"LTE"}')), cp(0xF08BE), "a watcher without data: the bars")
assert.strictEqual(M.parseCell('{"modem":true,"state":"connected","data":false}').data, false)
assert.strictEqual(M.cellText(c({ state: "connected", data: false })), "LTE", "the network type stays beside it")
console.log("ok - status model: the mobile network's icon and words")

const now = 1760000000000
const line = (calls) => JSON.stringify({ agent: true, calls: calls })
assert.strictEqual(M.callChip(line([]), now), "")
assert.strictEqual(M.callChip(line([{ id: "a", state: "ringing-in" }]), now), "", "a ringing call has the card, not the chip")
assert.strictEqual(M.callChip(line([{ id: "a", state: "active", answeredMs: now - 83000 }]), now), "1:23")
assert.strictEqual(M.callChip(line([{ id: "a", state: "dialing" }]), now), "Calling")
assert.strictEqual(M.callChip(line([{ id: "a", state: "held" }]), now), "On hold")
assert.strictEqual(M.callChip(JSON.stringify({ agent: false, calls: [{ id: "a", state: "active", answeredMs: 1 }] }), now), "")
assert.strictEqual(M.callChip("bad", now), null, "a bad line keeps the chip as it was")
assert.strictEqual(M.elapsed(3725000), "1:02:05")
console.log("ok - status model: the call chip")

assert.strictEqual(M.stampOf("1760000000123-4.json"), 1760000000123)
assert.strictEqual(M.stampOf("notes.json"), 0)
assert.strictEqual(M.parseStamp(" 1760000000000\n"), 1760000000000)
assert.strictEqual(M.parseStamp("junk"), 0)
assert.strictEqual(M.parseStamp(undefined), 0)
const files = ["1000-1.json", "2000-2.json", "3000-3.json", "3000-3.json.tmp"]
assert.strictEqual(M.unreadCount(files, 0), 3, "nothing seen yet: every history file")
assert.strictEqual(M.unreadCount(files, "2000"), 1, "only what arrived after the newest one the shade showed")
assert.strictEqual(M.unreadCount(files, 3000), 0)
assert.strictEqual(M.unreadCount([], 0), 0)
// A swipe in the shade forgets one history file: the count follows the
// directory, one fewer if that one was unread, the same if it was seen.
assert.strictEqual(M.unreadCount(files.filter((f) => f !== "3000-3.json"), "2000"), 0, "the unread one forgotten")
assert.strictEqual(M.unreadCount(files.filter((f) => f !== "1000-1.json"), "2000"), 1, "a seen one forgotten")
console.log("ok - status model: unread notifications")

// Omarchy 4.5: history.json, a JSON array of rows with `ts` in seconds (as
// 4.5.0-3's Store.closedEntry writes them); the shade's mark is the newest
// ts it showed, in milliseconds.
const hist45 = JSON.stringify([{ key: "n3", ts: 3, closed_ts: 9, closed_reason: "dismissed" },
                               { key: "n2", ts: 2.0004, closed_ts: 8, closed_reason: "expired" },
                               { key: "n1", ts: 1, closed_ts: 7, closed_reason: "dismissed" }]) + "\n"
assert.strictEqual(M.unreadStored(hist45, 0), 3, "nothing seen yet: every history row")
assert.strictEqual(M.unreadStored(hist45, "2000"), 1, "only what arrived after the newest one the shade showed")
assert.strictEqual(M.unreadStored(hist45, 3000), 0)
assert.strictEqual(M.unreadStored(JSON.stringify([{ ts: 1.9996 }]), 2000), 0, "rounded as the shade rounds")
assert.strictEqual(M.unreadStored("", 0), 0, "the empty file the service creates")
assert.strictEqual(M.unreadStored("[]\n", 0), 0)
assert.strictEqual(M.unreadStored("{\"ts\": 5}", 0), 0, "not an array")
assert.strictEqual(M.unreadStored(JSON.stringify({ length: 1, 0: { ts: 5 } }), 0), 0, "not an array, even one that looks like it")
assert.strictEqual(M.unreadStored("[{\"ts\": 5", 0), 0, "torn")
assert.strictEqual(M.unreadStored(JSON.stringify([null, 4, { ts: "x" }, { ts: -1 }, {}, { ts: 5 }]), 0), 1)
assert.strictEqual(M.unreadStored(undefined, 0), 0)
console.log("ok - status model: unread notifications on Omarchy 4.5")
// shell.json bar.batteryStyle and bar.statusIcons.
assert.strictEqual(M.batteryStyle(undefined), "icon-percent", "no config: icon and number, as before")
assert.strictEqual(M.batteryStyle({}), "icon-percent")
assert.strictEqual(M.batteryStyle({ showBatteryPercent: false }), "icon", "the older switch still counts")
assert.strictEqual(M.batteryStyle({ showBatteryPercent: true }), "icon-percent")
for (const s of ["icon", "percent", "icon-percent", "horizontal", "horizontal-percent"])
  assert.strictEqual(M.batteryStyle({ batteryStyle: s, showBatteryPercent: false }), s, "the style wins over the older switch")
assert.strictEqual(M.batteryStyle({ batteryStyle: "round" }), "icon-percent", "an unknown style is the default")
assert.strictEqual(M.batteryStyle({ batteryStyle: 3, showBatteryPercent: false }), "icon")
assert.strictEqual(M.iconShown(undefined, "bluetooth"), true)
assert.strictEqual(M.iconShown({ statusIcons: { bluetooth: false } }, "bluetooth"), false)
assert.strictEqual(M.iconShown({ statusIcons: { bluetooth: false } }, "wifi"), true)
assert.strictEqual(M.iconShown({ statusIcons: { wifi: "no" } }, "wifi"), true, "only false hides")
assert.strictEqual(M.iconShown({ statusIcons: null }, "cell"), true)
// Every charging glyph differs from the plain one at the same level (it
// carries the bolt), so the icon styles show it without a side bolt.
for (let p = 0; p <= 100; p += 5)
  assert.notStrictEqual(M.batteryIcon(p, true, false), M.batteryIcon(p, false, false), "charging glyph at " + p)
assert.strictEqual(M.boltGlyph(), cp(0xF140B))
assert.strictEqual(M.batteryLow(10, false), true)
assert.strictEqual(M.batteryLow(10, true), false, "charging is never the low colour")
assert.strictEqual(M.batteryLow(11, false), false)
assert.strictEqual(M.batteryLow(-1, false), false, "no reading is not low")
assert.deepStrictEqual(M.parseCutout('{"left": 56}'), { left: 56 })
assert.deepStrictEqual(M.parseCutout('{"left": 40, "right": 30}'), { left: 40, right: 30 })
assert.deepStrictEqual(M.parseCutout('{"left": "56", "right": -4}'), {}, "only positive numbers")
assert.deepStrictEqual(M.parseCutout("not json"), {})
assert.deepStrictEqual(M.parseCutout(""), {}, "no device file")
console.log("ok - status model: battery styles, icon switches, the bolt, cutout insets")

const WIFI = 1, WIRED = 2
const awareUnmanaged = { type: WIFI, connected: false, nmManaged: false, name: "aware_nmi0" }
const p2pManaged = { type: WIFI, connected: false, nmManaged: true, name: "p2p-dev-wlan0" }
const wlan0 = { type: WIFI, connected: false, nmManaged: true, name: "wlan0" }
const wiredConn = { type: WIRED, connected: true, name: "eth0" }
assert.strictEqual(M.findDevice([wiredConn, awareUnmanaged, p2pManaged, wlan0], WIFI), wlan0)
assert.strictEqual(M.findDevice([awareUnmanaged], WIFI), awareUnmanaged)
console.log("ok - status model: managed primary Wi-Fi selection")

// Extended bar-cutout.json fields (depth, cornerRadius), 100% backwards-compatible.
assert.deepStrictEqual(M.parseCutout('{"left": 56, "depth": 38, "cornerRadius": 40}'),
  { left: 56, depth: 38, cornerRadius: 40 })
assert.deepStrictEqual(M.parseCutout('{"depth": 36.5, "cornerRadius": 0, "left": -2}'),
  { depth: 36.5 }, "zero and negative optional fields are ignored")
assert.deepStrictEqual(M.parseCutout('{"depth": "38", "cornerRadius": null}'),
  {}, "non-numeric optional fields are ignored")
console.log("ok - status model: bar-cutout.json depth and cornerRadius parsing")

// Rotated camera cutout safe area across Hyprland transforms 0, 1, 2, 3.
const cutout = { left: 56, depth: 38, cornerRadius: 40 }
assert.strictEqual(M.rotatedCutoutSafeArea(cutout, 0, 412, 915, 44), null, "upright: covered by top bar")
assert.deepStrictEqual(M.rotatedCutoutSafeArea(cutout, 1, 915, 412, 44), { edge: "right", depth: 38 }, "90 deg (left-up): physical top is right edge")
assert.deepStrictEqual(M.rotatedCutoutSafeArea(cutout, 2, 412, 915, 44), { edge: "bottom", depth: 38 }, "180 deg (upside-down): physical top is bottom edge")
assert.deepStrictEqual(M.rotatedCutoutSafeArea(cutout, 3, 915, 412, 44), { edge: "left", depth: 38 }, "270 deg (right-up): physical top is left edge")
assert.deepStrictEqual(M.rotatedCutoutSafeArea({ depth: 37.2 }, 3, 915, 412, 44), { edge: "left", depth: 38 }, "fractional depth rounds up")
assert.deepStrictEqual(M.rotatedCutoutSafeArea({ depth: 36 }, 1), { edge: "right", depth: 36 }, "optional screen dimensions")
assert.strictEqual(M.rotatedCutoutSafeArea({ left: 56 }, 1, 915, 412, 44), null, "no depth configured")
assert.strictEqual(M.rotatedCutoutSafeArea(null, 1, 915, 412, 44), null, "null cutout")
assert.strictEqual(M.rotatedCutoutSafeArea(cutout, 4, 412, 915, 44), null, "flipped transform ignored")
assert.strictEqual(M.rotatedCutoutSafeArea(cutout, -1, 412, 915, 44), null, "negative transform ignored")
assert.strictEqual(M.rotatedCutoutSafeArea(cutout, NaN, 412, 915, 44), null, "NaN transform ignored")
assert.strictEqual(M.rotatedCutoutSafeArea(cutout, 1, 0, 412, 44), null, "zero screen width ignored")
assert.strictEqual(M.rotatedCutoutSafeArea(cutout, 2, 412, 0, 44), null, "zero screen height ignored")
assert.deepStrictEqual(M.rotatedCutoutSafeArea({ depth: 500 }, 1, 900, 400, 44), { edge: "right", depth: 300 }, "depth capped to one third of width")
assert.deepStrictEqual(M.rotatedCutoutSafeArea({ depth: 500 }, 2, 400, 900, 44), { edge: "bottom", depth: 300 }, "bottom depth capped to one third of height")
assert.deepStrictEqual(M.rotatedCutoutSafeArea({ depth: 50 }, 2, 400, 60, 44), { edge: "bottom", depth: 16 }, "bottom depth leaves room for bar")
console.log("ok - status model: rotated camera cutout safe area")

// Geometric rounded-corner horizontal inset.
assert.strictEqual(M.cornerHorizontalInset(0, 44), 0, "no rounding")
assert.strictEqual(M.cornerHorizontalInset(-12, 44), 0, "negative radius")
assert.strictEqual(M.cornerHorizontalInset(NaN, 44), 0, "NaN radius")
assert.strictEqual(M.cornerHorizontalInset(undefined, 44), 0, "undefined radius")
assert.strictEqual(M.cornerHorizontalInset(20, 44), 0, "radius <= barHeight/2 clears centerline")
assert.strictEqual(M.cornerHorizontalInset(22, 44), 0, "radius == barHeight/2 clears centerline")
assert.strictEqual(M.cornerHorizontalInset(40, 44), 5, "r=40, bar=44 -> ceil(40 - sqrt(1600 - 324)) = 5")
assert.strictEqual(M.cornerHorizontalInset(60, 44), 14, "r=60, bar=44 -> ceil(60 - sqrt(3600 - 1444)) = 14")
assert.strictEqual(M.cornerHorizontalInset(50, 0), 50, "zero barHeight falls back to full radius")
console.log("ok - status model: geometric corner horizontal inset")

// Priority status icon shedding: dnd -> bluetooth -> cellular -> wifi -> batteryPercent (keeping battery glyph).
const widths = { dnd: 20, bluetooth: 20, cellular: 44, wifi: 22, battery: 22, batteryPercent: 34, spacing: 10 }
const allOn = { dnd: true, bluetooth: true, cellular: true, wifi: true, battery: true, batteryPercent: true }
// Full width = 20 + 20 + 44 + 22 + (22 + 34) + 4*10 = 202
assert.deepStrictEqual(M.visibleStatusIcons(220, widths, allOn),
  { dnd: true, bluetooth: true, cellular: true, wifi: true, batteryPercent: true, battery: true }, "ample room keeps all")
assert.deepStrictEqual(M.visibleStatusIcons(Infinity, widths, allOn),
  { dnd: true, bluetooth: true, cellular: true, wifi: true, batteryPercent: true, battery: true }, "unconstrained keeps all")
assert.deepStrictEqual(M.visibleStatusIcons(undefined, widths, allOn),
  { dnd: true, bluetooth: true, cellular: true, wifi: true, batteryPercent: true, battery: true }, "undefined width keeps all")
// Drop dnd -> 20 + 44 + 22 + 56 + 3*10 = 172
assert.deepStrictEqual(M.visibleStatusIcons(180, widths, allOn),
  { dnd: false, bluetooth: true, cellular: true, wifi: true, batteryPercent: true, battery: true }, "drops dnd first")
// Drop dnd, bluetooth -> 44 + 22 + 56 + 2*10 = 142
assert.deepStrictEqual(M.visibleStatusIcons(150, widths, allOn),
  { dnd: false, bluetooth: false, cellular: true, wifi: true, batteryPercent: true, battery: true }, "drops bluetooth second")
// Drop dnd, bluetooth, cellular -> 22 + 56 + 1*10 = 88
assert.deepStrictEqual(M.visibleStatusIcons(100, widths, allOn),
  { dnd: false, bluetooth: false, cellular: false, wifi: true, batteryPercent: true, battery: true }, "drops cellular third")
// Drop dnd, bluetooth, cellular, wifi -> 56
assert.deepStrictEqual(M.visibleStatusIcons(70, widths, allOn),
  { dnd: false, bluetooth: false, cellular: false, wifi: false, batteryPercent: true, battery: true }, "drops wifi fourth")
// Drop batteryPercent -> 22
assert.deepStrictEqual(M.visibleStatusIcons(40, widths, allOn),
  { dnd: false, bluetooth: false, cellular: false, wifi: false, batteryPercent: false, battery: true }, "drops battery percent before glyph")
// Even at 0 width, battery glyph stays visible
assert.deepStrictEqual(M.visibleStatusIcons(0, widths, allOn),
  { dnd: false, bluetooth: false, cellular: false, wifi: false, batteryPercent: false, battery: true }, "battery glyph never shed when present")
// Inactive icons stay false and are skipped
assert.deepStrictEqual(M.visibleStatusIcons(120, widths, { dnd: false, bluetooth: true, cellular: false, wifi: true, battery: true, batteryPercent: true }),
  { dnd: false, bluetooth: true, cellular: false, wifi: true, batteryPercent: true, battery: true }, "20 + 22 + 56 + 20 = 118 <= 120")
assert.deepStrictEqual(M.visibleStatusIcons(100, widths, { dnd: false, bluetooth: false, cellular: false, wifi: true, battery: false, batteryPercent: true }),
  { dnd: false, bluetooth: false, cellular: false, wifi: true, batteryPercent: false, battery: false }, "no battery means no batteryPercent")
console.log("ok - status model: priority status icon shedding")

// Monotonic rate-limited battery smoothing (pure step helper).
assert.strictEqual(M.smoothBattery(null, 74, false, 0, 0), 74, "first valid reading snaps")
assert.strictEqual(M.smoothBattery(undefined, 74, false, 0, 0), 74, "undefined prev snaps")
assert.strictEqual(M.smoothBattery(-1, 74, false, 0, 0), 74, "-1 prev snaps")
assert.strictEqual(M.smoothBattery(NaN, 74, false, 0, 0), 74, "NaN prev snaps")
assert.strictEqual(M.smoothBattery(74, null, false, 60000, 0), 74, "null raw ignored")
assert.strictEqual(M.smoothBattery(74, undefined, false, 60000, 0), 74, "undefined raw ignored")
assert.strictEqual(M.smoothBattery(74, NaN, false, 60000, 0), 74, "NaN raw ignored")
assert.strictEqual(M.smoothBattery(74, -1, false, 60000, 0), 74, "negative raw ignored")
assert.strictEqual(M.smoothBattery(null, NaN, false, 0, 0), -1, "both invalid yields -1")
assert.strictEqual(M.smoothBattery(15, 5, false, 0, 0), 5, "critical <= 5% snaps immediately")
assert.strictEqual(M.smoothBattery(15, 0, false, 0, 0), 0, "0% snaps immediately")
assert.strictEqual(M.smoothBattery(96, 100, true, 0, 0), 100, "100% snaps immediately")
assert.strictEqual(M.smoothBattery(96, 102, true, 0, 0), 100, "> 100% clamps and snaps")
assert.strictEqual(M.smoothBattery(74, 78, false, 120000, 0), 74, "discharging never moves up")
assert.strictEqual(M.smoothBattery(74, 70, true, 120000, 0), 74, "charging never moves down")
assert.strictEqual(M.smoothBattery(74, 70, false, 30000, 0), 74, "under 60s: no step yet")
assert.strictEqual(M.smoothBattery(74, 70, false, 59999, 0), 74, "59.999s: still no step")
assert.strictEqual(M.smoothBattery(74, 70, false, 60000, 0), 73, "discharging: 1% per 60s")
assert.strictEqual(M.smoothBattery(74, 70, false, 120000, 0), 72, "discharging: 2% per 120s")
assert.strictEqual(M.smoothBattery(74, 78, true, 60000, 0), 75, "charging: 1% per 60s")
assert.strictEqual(M.smoothBattery(74, 60, false, 60000, 119999), 73, "gap > 5% under 120s: normal 1%/60s")
assert.strictEqual(M.smoothBattery(74, 60, false, 60000, 120000), 69, "gap > 5% for >= 120s: 5%/60s catch-up")
assert.strictEqual(M.smoothBattery(74, 60, false, 12000, 120000), 73, "catch-up steps 1% every 12s")
assert.strictEqual(M.smoothBattery(74, 88, true, 60000, 120000), 79, "charging catch-up: +5%/60s")
assert.strictEqual(M.smoothBattery(74, 69, false, 60000, 180000), 73, "gap == 5% is not > 5%: normal rate")

// Stateful battery smoothing lifecycle: jitter suppression, plug/unplug snap, catch-up, critical snap.
let st = M.createBatteryState()
st = M.updateBatteryState(st, NaN, false, 0)
assert.strictEqual(st.shown, -1, "initial NaN keeps -1")
st = M.updateBatteryState(st, 78, false, 1000)
assert.strictEqual(st.shown, 78, "first valid reading snaps")
// Burst load jitter: 78 -> 75 -> 77 -> 79 within 30s stays steady at 78
st = M.updateBatteryState(st, 75, false, 11000)
assert.strictEqual(st.shown, 78, "burst sag ignored")
st = M.updateBatteryState(st, 77, false, 21000)
assert.strictEqual(st.shown, 78, "partial recovery stays steady")
st = M.updateBatteryState(st, 79, false, 31000)
assert.strictEqual(st.shown, 78, "voltage rebound does not bounce up")
// Transient NaN / null leaves state intact
const beforeBad = Object.assign({}, st)
st = M.updateBatteryState(st, null, false, 41000)
assert.deepStrictEqual(st, beforeBad, "null reading leaves state untouched")
st = M.updateBatteryState(st, NaN, false, 42000)
assert.deepStrictEqual(st, beforeBad, "NaN reading leaves state untouched")
// Steady discharge with frequent 20s polls does not starve the 60s step timer
st = M.updateBatteryState(st, 77, false, 51000)
assert.strictEqual(st.shown, 78, "20s elapsed: no step")
st = M.updateBatteryState(st, 77, false, 71000)
assert.strictEqual(st.shown, 78, "40s elapsed: no step")
st = M.updateBatteryState(st, 77, false, 91000)
assert.strictEqual(st.shown, 77, "60s elapsed since steady: steps 78 -> 77")
// Plug in -> snaps immediately even if raw jumped
st = M.updateBatteryState(st, 81, true, 95000)
assert.strictEqual(st.shown, 81, "plugging in snaps immediately")
// Unplug -> snaps immediately
st = M.updateBatteryState(st, 79, false, 100000)
assert.strictEqual(st.shown, 79, "unplugging snaps immediately")
// Persistent large gap (> 5% for >= 120s) accelerates to 5%/60s catch-up
st = M.updateBatteryState(st, 60, false, 110000)
assert.strictEqual(st.shown, 79, "10s after unplug: no step yet")
st = M.updateBatteryState(st, 60, false, 160000)
assert.strictEqual(st.shown, 78, "60s elapsed, 50s diverged: normal 1% step")
st = M.updateBatteryState(st, 60, false, 220000)
assert.strictEqual(st.shown, 77, "120s elapsed, 110s diverged: normal 1% step")
st = M.updateBatteryState(st, 60, false, 232000)
assert.strictEqual(st.shown, 76, "122s diverged (>= 120s), 12s since last step: catch-up 1%/12s")
st = M.updateBatteryState(st, 60, false, 292000)
assert.strictEqual(st.shown, 71, "60s in catch-up: drops 5%")
// Critical drop snaps immediately regardless of rate limit
st = M.updateBatteryState(st, 4, false, 295000)
assert.strictEqual(st.shown, 4, "critical low <= 5% snaps immediately")
console.log("ok - status model: monotonic rate-limited battery smoothing")
