// SPDX-License-Identifier: MIT
// Pure helpers for the phone status bar. The glyph sets match Omarchy's own
// network (panels/network/Model.js) and power (panels/power/Model.js) panels,
// so the phone reads the same as the desktop bar.

function isAuxiliaryDevice(device) {
  var name = String((device && device.name) || "")
  return /^(?:aware_|p2p-)/.test(name)
}

function findDevice(devices, type) {
  var list = devices || []
  var managedPrimary = null
  var managedFallback = null
  var fallback = null
  for (var i = 0; i < list.length; i++) {
    var device = list[i]
    if (!device || device.type !== type) continue
    if (device.connected) return device
    var managed = device.nmManaged !== false
    if (managed && !isAuxiliaryDevice(device)) {
      if (!managedPrimary) managedPrimary = device
    } else if (managed) {
      if (!managedFallback) managedFallback = device
    } else if (!fallback) {
      fallback = device
    }
  }
  return managedPrimary || managedFallback || fallback
}

function connectedNetwork(networks) {
  var list = networks || []
  for (var i = 0; i < list.length; i++)
    if (list[i] && list[i].connected) return list[i]
  return null
}

function wifiIcon(strength) {
  var icons = ["󰤯", "󰤟", "󰤢", "󰤥", "󰤨"]
  var index = Math.max(0, Math.min(4, Math.ceil(strength / 20) - 1))
  return icons[index]
}

// kind: "wifi" | "ethernet" | "off" | "disconnected"
function networkIcon(kind, strength) {
  if (kind === "wifi") return wifiIcon(strength)
  if (kind === "ethernet") return "󰈀"
  if (kind === "off") return "󰤭"
  return "󰤮"
}

function cellularIcon(strength) {
  if (strength < 0) return "󰞃"
  var icons = ["󰢿", "󰢼", "󰢽", "󰢾"]
  return icons[Math.max(0, Math.min(3, Math.floor(strength / 25.01)))]
}

// The mobile network, from bin/omamobile-cell-watch's line: "" hides it.
// Strength -1 (registered, no reading yet) is the empty bars, not "off".
function cellGlyph(cell) {
  if (!cell || !cell.modem || cell.state === "none") return ""
  switch (cell.state) {
  case "off": return String.fromCodePoint(0xF001D)
  case "no-sim": case "locked": case "failed": return String.fromCodePoint(0xF0783)
  case "searching": return String.fromCodePoint(0xF08BF)
  }
  // Mobile data off: the crossed-out bars, as quick settings' Mobile data
  // tile shows it (calls and texts still work; the card says so).
  if (cell.data === false) return String.fromCodePoint(0xF0783)
  if (cell.strength < 0) return String.fromCodePoint(0xF08BF)
  return cellularIcon(cell.strength)
}

// The words beside it: the SIM's trouble, or the network type (and "R"
// when roaming) once registered.
function cellText(cell) {
  if (!cell || !cell.modem) return ""
  if (cell.state === "no-sim") return "No SIM"
  if (cell.state === "locked") return "SIM locked"
  if (cell.state === "registered" || cell.state === "connected")
    return (cell.tech || "") + (cell.roaming ? (cell.tech ? " R" : "R") : "")
  return ""
}

function parseCell(line) {
  var v
  try { v = JSON.parse(String(line || "")) } catch (e) { return null }
  if (!v || typeof v !== "object") return null
  return { modem: v.modem === true, state: String(v.state || "none"), strength: Number(v.strength),
           tech: String(v.tech || ""), roaming: v.roaming === true,
           data: v.data === true ? true : (v.data === false ? false : null) }
}

// The call chip: the elapsed time of the call in progress, "" for none.
// Calls as bin/omamobile-call-watch reports them.
function callChip(line, nowMs) {
  var v
  try { v = JSON.parse(String(line || "")) } catch (e) { return null }
  if (!v || !v.agent || !Array.isArray(v.calls)) return ""
  var order = ["active", "held", "dialing", "ringing-out"]
  for (var o = 0; o < order.length; o++)
    for (var i = 0; i < v.calls.length; i++) {
      var c = v.calls[i]
      if (!c || c.state !== order[o]) continue
      if (c.state === "active" && Number(c.answeredMs) > 0) return elapsed(nowMs - Number(c.answeredMs))
      return c.state === "held" ? "On hold" : "Calling"
    }
  return ""
}

function elapsed(ms) {
  var t = Math.max(0, Math.floor((Number(ms) || 0) / 1000))
  var h = Math.floor(t / 3600), m = Math.floor((t % 3600) / 60), s = t % 60
  var ss = (s < 10 ? "0" : "") + s
  return h > 0 ? h + ":" + (m < 10 ? "0" : "") + m + ":" + ss : m + ":" + ss
}

// Unread notifications: Omarchy's history files are named
// <timestamp>-<id>.json (milliseconds since the epoch), and quick settings
// records the newest one its shade has shown. 0 for a name without one.
function stampOf(name) {
  var match = /^(\d+)-/.exec(String(name || ""))
  return match ? Number(match[1]) : 0
}

function parseStamp(text) {
  var value = Number(String(text === undefined || text === null ? "" : text).trim())
  return isFinite(value) && value > 0 ? value : 0
}

function unreadCount(names, seen) {
  var list = names || []
  var since = parseStamp(seen)
  var count = 0
  for (var i = 0; i < list.length; i++)
    if (/\.json$/.test(String(list[i])) && stampOf(list[i]) > since) count++
  return count
}

// Omarchy 4.5 keeps its history in one file, history.json: a JSON array of
// rows, each with `ts`, when it arrived, in seconds. The shade's mark is in
// milliseconds, rounded as its NotificationsModel.storeEntry rounds them.
function unreadStored(text, seen) {
  var rows = null
  try { rows = JSON.parse(String(text === undefined || text === null ? "" : text)) } catch (error) { return 0 }
  if (!Array.isArray(rows)) return 0
  var since = parseStamp(seen)
  var count = 0
  for (var i = 0; i < rows.length; i++) {
    var ts = rows[i] && typeof rows[i] === "object" ? Number(rows[i].ts) : 0
    if (isFinite(ts) && ts > 0 && Math.round(ts * 1000) > since) count++
  }
  return count
}

function batteryIcon(percent, charging, full) {
  if (percent < 0) return ""
  if (full) return "󰁹"
  var chargingIcons = ["󰢜", "󰂆", "󰂇", "󰂈", "󰢝", "󰂉", "󰢞", "󰂊", "󰂋", "󰂅"]
  var defaultIcons = ["󰁺", "󰁻", "󰁼", "󰁽", "󰁾", "󰁿", "󰂀", "󰂁", "󰂂", "󰁹"]
  var index = Math.max(0, Math.min(9, Math.floor(percent / 10)))
  return charging ? chargingIcons[index] : defaultIcons[index]
}

// The bar's own keys in shell.json's bar object (batteryStyle, statusIcons).
var BATTERY_STYLES = ["icon", "percent", "icon-percent", "horizontal", "horizontal-percent"]
var STATUS_ICONS = ["bluetooth", "wifi", "cell", "dnd", "unread"]

// bar.batteryStyle, one of BATTERY_STYLES. Without one (or an unknown one)
// the older bar.showBatteryPercent decides, as it did before: false is the
// icon alone, anything else the icon and the number.
function batteryStyle(config) {
  var c = config && typeof config === "object" ? config : {}
  var s = c.batteryStyle
  if (typeof s === "string" && BATTERY_STYLES.indexOf(s) >= 0) return s
  return c.showBatteryPercent === false ? "icon" : "icon-percent"
}

// bar.statusIcons.<name>: only an explicit false hides an icon.
function iconShown(config, name) {
  var c = config && typeof config === "object" ? config : {}
  var icons = c.statusIcons && typeof c.statusIcons === "object" ? c.statusIcons : {}
  return icons[name] !== false
}

// The bolt shown beside the styles whose glyph has none (BatteryIndicator:
// the icon styles use the charging glyphs, which carry one).
function boltGlyph() { return String.fromCodePoint(0xF140B) }

function batteryLow(percent, charging) {
  return percent >= 0 && percent <= 10 && charging !== true
}

// A device's camera-hole insets and display geometry from bar-cutout.json
// ({"left": n, "right": n, "depth": n, "cornerRadius": n}, logical px).
// Anything unreadable or not a positive finite number is left out, so the bar
// keeps its stock inset and default layout.
function parseCutout(text) {
  var v
  try { v = JSON.parse(String(text || "")) } catch (e) { return {} }
  var out = {}
  if (!v || typeof v !== "object") return out
  ;["left", "right", "depth", "cornerRadius"].forEach(function(key) {
    var n = Number(v[key])
    if (typeof v[key] === "number" && isFinite(n) && n > 0) out[key] = n
  })
  return out
}

// Rotated camera cutout safe area for Hyprland monitor transforms:
//   0 = normal (upright: physical top is logical top, covered by the bar) -> null
//   1 = 90 deg CCW (left side up: physical top is on the right edge) -> "right"
//   2 = 180 deg (upside down: physical top is on the bottom edge) -> "bottom"
//   3 = 270 deg CCW (right side up: physical top is on the left edge) -> "left"
// Returns { edge, depth } in logical px, or null when upright, flipped, invalid,
// or no cutout depth is configured.
function rotatedCutoutSafeArea(cutout, transform, screenWidth, screenHeight, barHeight) {
  if (!cutout || typeof cutout !== "object") return null
  var rawDepth = Number(cutout.depth)
  if (!isFinite(rawDepth) || rawDepth <= 0) return null
  var t = Number(transform)
  if (!isFinite(t) || t !== Math.floor(t) || t < 1 || t > 3) return null
  var edge = t === 1 ? "right" : (t === 2 ? "bottom" : "left")
  var sw = screenWidth === undefined || screenWidth === null ? null : Number(screenWidth)
  var sh = screenHeight === undefined || screenHeight === null ? null : Number(screenHeight)
  if (sw !== null && (!isFinite(sw) || sw <= 0)) return null
  if (sh !== null && (!isFinite(sh) || sh <= 0)) return null
  var bh = Number(barHeight)
  if (!isFinite(bh) || bh < 0) bh = 0
  var depth = Math.ceil(rawDepth)
  if (edge === "left" || edge === "right") {
    if (sw !== null) depth = Math.min(depth, Math.floor(sw / 3))
  } else if (sh !== null) {
    depth = Math.min(depth, Math.floor(sh / 3), Math.max(0, Math.floor(sh - bh)))
  }
  return depth > 0 ? { edge: edge, depth: depth } : null
}

// Geometric horizontal inset needed to keep bar content clear of a rounded
// display corner of radius r (logical px) at the bar's vertical center.
function cornerHorizontalInset(cornerRadius, barHeight) {
  var r = Number(cornerRadius)
  if (!isFinite(r) || r <= 0) return 0
  var h = Number(barHeight)
  if (!isFinite(h) || h <= 0) return Math.ceil(r)
  var d = Math.min(r, h / 2)
  return Math.ceil(r - Math.sqrt(Math.max(0, r * r - (r - d) * (r - d))))
}

// Priority status icon shedding when available horizontal space beside a cutout
// or rounded corner is tight. Drops in order: dnd -> bluetooth -> cellular ->
// wifi -> batteryPercent (keeping the battery glyph itself).
function visibleStatusIcons(availableWidth, iconWidths, hasIcons) {
  var has = hasIcons && typeof hasIcons === "object" ? hasIcons : {}
  var widths = iconWidths && typeof iconWidths === "object" ? iconWidths : {}
  var cellHas = has.cellular !== undefined ? has.cellular : has.cell
  var shown = {
    dnd: !!has.dnd,
    bluetooth: !!has.bluetooth,
    cellular: !!cellHas,
    wifi: !!has.wifi,
    batteryPercent: !!(has.battery && has.batteryPercent),
    battery: !!has.battery
  }
  if (availableWidth === undefined || availableWidth === null || typeof availableWidth !== "number" || !isFinite(availableWidth)) {
    return shown
  }
  var limit = Math.max(0, availableWidth)
  var gap = typeof widths.spacing === "number" && isFinite(widths.spacing) && widths.spacing > 0 ? widths.spacing : 0
  function w(key, fallbackKey) {
    var v = widths[key]
    if (v === undefined && fallbackKey) v = widths[fallbackKey]
    return typeof v === "number" && isFinite(v) && v > 0 ? v : 0
  }
  function totalWidth() {
    var sum = 0
    var count = 0
    if (shown.dnd) { sum += w("dnd"); count++ }
    if (shown.bluetooth) { sum += w("bluetooth"); count++ }
    if (shown.cellular) { sum += w("cellular", "cell"); count++ }
    if (shown.wifi) { sum += w("wifi"); count++ }
    if (shown.battery) {
      sum += w("battery", "batteryGlyph")
      if (shown.batteryPercent) sum += w("batteryPercent")
      count++
    }
    if (count > 1) sum += gap * (count - 1)
    return sum
  }
  var order = ["dnd", "bluetooth", "cellular", "wifi", "batteryPercent"]
  for (var i = 0; i < order.length; i++) {
    if (totalWidth() <= limit) break
    if (shown[order[i]]) shown[order[i]] = false
  }
  return shown
}

// Monotonic rate-limited battery smoothing to absorb transient fuel-gauge
// jitter under burst load without hiding critical low battery or plug/unplug
// transitions.
//   - Snaps immediately on first valid reading, rawPct >= 100, or rawPct <= 5.
//   - Ignores transient null/undefined/NaN/negative raw reads.
//   - Moves strictly in the direction of charging (up when charging, down when
//     discharging) at most 1% / 60s, or 5% / 60s catch-up once |raw - prev| > 5
//     persists for >= 120s.
function smoothBattery(prevPct, rawPct, charging, elapsedMs, catchupMs) {
  var prevValid = typeof prevPct === "number" && isFinite(prevPct) && prevPct >= 0
  var prev = prevValid ? Math.min(100, Math.max(0, Math.round(prevPct))) : -1
  if (typeof rawPct !== "number" || !isFinite(rawPct) || rawPct < 0) {
    return prevValid ? prev : -1
  }
  var raw = Math.min(100, Math.max(0, Math.round(rawPct)))
  if (!prevValid || raw >= 100 || raw <= 5) return raw
  var isCharging = charging === true
  if (isCharging && raw <= prev) return prev
  if (!isCharging && raw >= prev) return prev
  var dt = typeof elapsedMs === "number" && isFinite(elapsedMs) && elapsedMs > 0 ? elapsedMs : 0
  var cu = typeof catchupMs === "number" && isFinite(catchupMs) && catchupMs > 0 ? catchupMs : 0
  var diff = Math.abs(raw - prev)
  var ratePerMin = diff > 5 && cu >= 120000 ? 5 : 1
  var maxStep = Math.floor((dt * ratePerMin) / 60000)
  var step = Math.min(diff, maxStep)
  return isCharging ? prev + step : prev - step
}

function createBatteryState() {
  return { shown: -1, charging: null, lastStepMs: 0, divergeSinceMs: -1 }
}

function updateBatteryState(state, rawPct, charging, nowMs) {
  var s = state && typeof state === "object" ? state : createBatteryState()
  var prev = typeof s.shown === "number" && isFinite(s.shown) && s.shown >= 0
    ? Math.min(100, Math.max(0, Math.round(s.shown))) : -1
  var prevCharging = typeof s.charging === "boolean" ? s.charging : null
  var lastStepMs = typeof s.lastStepMs === "number" && isFinite(s.lastStepMs) ? s.lastStepMs : 0
  var divergeSinceMs = typeof s.divergeSinceMs === "number" && isFinite(s.divergeSinceMs) ? s.divergeSinceMs : -1

  if (typeof rawPct !== "number" || !isFinite(rawPct) || rawPct < 0) {
    return { shown: prev, charging: prevCharging, lastStepMs: lastStepMs, divergeSinceMs: divergeSinceMs }
  }

  var raw = Math.min(100, Math.max(0, Math.round(rawPct)))
  var chg = charging === true
  var now = typeof nowMs === "number" && isFinite(nowMs) ? nowMs : 0

  if (prev < 0 || (prevCharging !== null && prevCharging !== chg) || raw >= 100 || raw <= 5) {
    return { shown: raw, charging: chg, lastStepMs: now, divergeSinceMs: -1 }
  }

  if ((chg && raw <= prev) || (!chg && raw >= prev)) {
    return { shown: prev, charging: chg, lastStepMs: now, divergeSinceMs: -1 }
  }

  var diff = Math.abs(raw - prev)
  var divergeStart = diff > 5 ? (divergeSinceMs >= 0 ? divergeSinceMs : now) : -1
  var catchupMs = divergeStart >= 0 ? Math.max(0, now - divergeStart) : 0
  var elapsedMs = Math.max(0, now - lastStepMs)
  var next = smoothBattery(prev, raw, chg, elapsedMs, catchupMs)

  if (next !== prev) {
    var nextDiverge = Math.abs(raw - next) > 5 ? divergeStart : -1
    return { shown: next, charging: chg, lastStepMs: now, divergeSinceMs: nextDiverge }
  }
  return { shown: prev, charging: chg, lastStepMs: lastStepMs, divergeSinceMs: divergeStart }
}

if (typeof module !== "undefined") {
  module.exports = {
    findDevice: findDevice, connectedNetwork: connectedNetwork, wifiIcon: wifiIcon, networkIcon: networkIcon,
    cellularIcon: cellularIcon, cellGlyph: cellGlyph, cellText: cellText, parseCell: parseCell,
    callChip: callChip, elapsed: elapsed, batteryIcon: batteryIcon,
    batteryStyle: batteryStyle, iconShown: iconShown, boltGlyph: boltGlyph, batteryLow: batteryLow,
    BATTERY_STYLES: BATTERY_STYLES, STATUS_ICONS: STATUS_ICONS,
    stampOf: stampOf, parseStamp: parseStamp, unreadCount: unreadCount, unreadStored: unreadStored,
    parseCutout: parseCutout, rotatedCutoutSafeArea: rotatedCutoutSafeArea,
    cornerHorizontalInset: cornerHorizontalInset, visibleStatusIcons: visibleStatusIcons,
    smoothBattery: smoothBattery, createBatteryState: createBatteryState, updateBatteryState: updateBatteryState
  }
}
