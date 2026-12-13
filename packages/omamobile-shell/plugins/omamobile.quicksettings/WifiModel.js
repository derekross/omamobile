// SPDX-License-Identifier: MIT
// Pure helpers for the Wi-Fi picker (WifiPanel.qml). Nothing here touches a
// QObject's methods: rows are plain snapshots, so the QML side can rebuild
// its list without holding live WifiNetwork wrappers (NetworkManager churn
// can destroy those under a delegate; Omarchy's network panel found the same).
// Node runs these in test/wifi-model.js through the module.exports below.

var ICONS = ["󰤯", "󰤟", "󰤢", "󰤥", "󰤨"]
var ALERT_ICON = "󰤩"
var HYSTERESIS = 5
var CAPTIVE_PORTAL_URL = "http://ping.omacom.io/nm-check.txt"

// The Wi-Fi device by type: a connected one wins, then a managed primary
// interface (skipping auxiliary virtual radios such as aware_nmi0 or p2p-*).
function isAuxiliaryDevice(device) {
  var name = String((device && device.name) || "")
  return /^(?:aware_|p2p-)/.test(name)
}

function findDevice(devices, wifiType) {
  var list = devices || []
  var managedPrimary = null
  var managedFallback = null
  var fallback = null
  for (var i = 0; i < list.length; i++) {
    var device = list[i]
    if (!device || device.type !== wifiType) continue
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

// WifiNetwork.signalStrength is 0..1; rows carry a whole percentage.
function signalPercent(strength) {
  var value = Number(strength)
  if (!isFinite(value) || value <= 0) return 0
  return Math.max(0, Math.min(100, Math.round(value * 100)))
}

// 0..4 bars, the same buckets as the status bar and Omarchy's panel.
function signalBucket(percent) {
  var value = Number(percent) || 0
  return Math.max(0, Math.min(4, Math.ceil(value / 20) - 1))
}

// +-5 percentage-point deadband around the 20/40/60/80 bucket thresholds so
// small RSSI jitter doesn't flip icons or rebuild list rows. Omitting
// prevBucket (or passing -1 / null) falls back to the raw bucket.
function signalBucketWithHysteresis(percent, prevBucket) {
  var value = Number(percent)
  if (!isFinite(value) || value < 0) value = 0
  if (value > 100) value = 100
  var raw = signalBucket(value)
  if (typeof prevBucket !== "number" || !isFinite(prevBucket) || prevBucket < 0 || prevBucket > 4)
    return raw
  var prev = Math.floor(prevBucket)
  if (raw === prev) return prev
  if (raw > prev) {
    var up = prev
    while (up < 4 && value > (up + 1) * 20 + HYSTERESIS) up++
    return up
  }
  var down = prev
  while (down > 0 && value < down * 20 - HYSTERESIS) down--
  return down
}

function wifiIcon(percent, prevBucket, connectivity) {
  if (connectivity === "portal" || connectivity === "limited") return ALERT_ICON
  return ICONS[signalBucketWithHysteresis(percent, prevBucket)]
}

function wifiIconForBucket(bucket, connectivity) {
  if (connectivity === "portal" || connectivity === "limited") return ALERT_ICON
  var idx = typeof bucket === "number" && isFinite(bucket) ? Math.max(0, Math.min(4, Math.floor(bucket))) : 0
  return ICONS[idx]
}

// Fallback link quality from /proc/net/wireless when NetworkManager reports
// 0% between scans on an active link. Standard cfg80211 link quality uses a
// 0..70 scale; when link is 0, fall back to dBm level (-100..-40 -> 0..100).
// Returns 0..100, or -1 if no usable reading is present.
function parseProcNetWireless(text, ifname) {
  var target = String(ifname || "").trim()
  var lines = String(text || "").split(/\r?\n/)
  for (var i = 0; i < lines.length; i++) {
    var line = lines[i]
    var colon = line.indexOf(":")
    if (colon < 0) continue
    var iface = line.slice(0, colon).trim()
    if (!iface || (target && iface !== target)) continue
    var cols = line.slice(colon + 1).trim().split(/\s+/)
    if (cols.length < 3) continue
    var link = parseFloat(cols[1])
    if (isFinite(link) && link > 0)
      return Math.max(0, Math.min(100, Math.round((link / 70) * 100)))
    var level = parseFloat(cols[2])
    if (isFinite(level) && level < 0 && level > -200)
      return Math.max(0, Math.min(100, Math.round(((level + 100) / 60) * 100)))
    if (target) return -1
  }
  return -1
}

function effectiveSignal(nmPercent, procPercent) {
  var nm = Number(nmPercent)
  if (isFinite(nm) && nm > 0) return Math.min(100, Math.round(nm))
  var proc = Number(procPercent)
  if (isFinite(proc) && proc > 0) return Math.min(100, Math.round(proc))
  return 0
}

// Normalize NetworkManager connectivity from either Quickshell's
// NetworkConnectivity enum (with a `states` map) or `nmcli networking
// connectivity` text ("portal" | "limited" | "full" | "none" | "unknown").
function parseConnectivity(raw, states) {
  if (typeof raw === "string") {
    var s = raw.trim().toLowerCase()
    if (s === "portal" || s === "limited" || s === "full" || s === "none") return s
    return "unknown"
  }
  var map = states || {}
  if (raw === map.Portal) return "portal"
  if (raw === map.Limited) return "limited"
  if (raw === map.Full) return "full"
  if (raw === map.None) return "none"
  return "unknown"
}

// Surface "portal" / "limited" only after the 3 s settle timer finishes so
// DHCP and the initial probe on a fresh association never flash a warning.
function connectivityState(connected, raw, states, checksEnabled, settled) {
  if (!connected) return "none"
  if (checksEnabled === false) return "unknown"
  var state = parseConnectivity(raw, states)
  if (state === "portal" || state === "limited") return settled === true ? state : "unknown"
  return state
}

// Extract [connectivity] uri=... from `NetworkManager --print-config`,
// accepting only HTTP(S) URLs and falling back to CAPTIVE_PORTAL_URL.
function parseConnectivityUri(text) {
  var lines = String(text || "").split(/\r?\n/)
  var inSection = false
  for (var i = 0; i < lines.length; i++) {
    var line = lines[i].trim()
    if (!line || line.charAt(0) === "#" || line.charAt(0) === ";") continue
    if (line.charAt(0) === "[" && line.charAt(line.length - 1) === "]") {
      inSection = line.slice(1, -1).trim().toLowerCase() === "connectivity"
      continue
    }
    if (!inSection) continue
    var match = /^uri\s*=\s*(\S+)$/i.exec(line)
    if (match && /^https?:\/\/\S+$/i.test(match[1])) return match[1]
  }
  return CAPTIVE_PORTAL_URL
}

// Open the captive portal check URL through omamobile-launch so the browser
// gets its own workspace (or focuses the running one).
function captivePortalArgv(url) {
  var value = String(url || "").trim()
  var target = /^https?:\/\/\S+$/i.test(value) ? value : CAPTIVE_PORTAL_URL
  return ["omamobile-launch", "url", target]
}

// Open and OWE (Enhanced Open) need no password. Unknown security counts as
// secured, the conservative side.
function requiresCredentials(security, openSecurity, oweSecurity) {
  return security !== openSecurity && security !== oweSecurity
}

// One list row from a WifiNetwork-shaped object; primitives only.
function wifiRow(network, openSecurity, oweSecurity) {
  if (!network || !network.name) return null
  return {
    ssid: String(network.name),
    signal: signalPercent(network.signalStrength),
    secured: requiresCredentials(network.security, openSecurity, oweSecurity),
    connected: !!network.connected,
    known: !!network.known,
    changing: !!network.stateChanging
  }
}

// Strongest first; equal signal falls back to the name so rows don't
// shuffle between scans.
function sortBySignal(rows) {
  var list = Array.isArray(rows) ? rows.slice() : []
  list.sort(function(a, b) {
    if (b.signal !== a.signal) return b.signal - a.signal
    return a.ssid.toLowerCase() < b.ssid.toLowerCase() ? -1 : a.ssid.toLowerCase() > b.ssid.toLowerCase() ? 1 : 0
  })
  return list
}

// Networks -> { connected: row|null, available: [rows] }. Hidden SSIDs are
// dropped; one SSID seen twice keeps the connected (else strongest) copy.
function buildRows(networks, openSecurity, oweSecurity) {
  var bySsid = {}
  var list = networks || []
  for (var i = 0; i < list.length; i++) {
    var row = wifiRow(list[i], openSecurity, oweSecurity)
    if (!row) continue
    var seen = bySsid[row.ssid]
    if (!seen || row.connected || (!seen.connected && row.signal > seen.signal)) bySsid[row.ssid] = row
  }
  var connected = null
  var available = []
  for (var ssid in bySsid) {
    if (bySsid[ssid].connected && !connected) connected = bySsid[ssid]
    else available.push(bySsid[ssid])
  }
  return { connected: connected, available: sortBySignal(available) }
}

// Split one `nmcli -t` line on unescaped colons; nmcli escapes ':' and '\'.
function splitTerse(line) {
  var fields = []
  var current = ""
  var text = String(line || "")
  for (var i = 0; i < text.length; i++) {
    var ch = text[i]
    if (ch === "\\" && i + 1 < text.length) { current += text[++i]; continue }
    if (ch === ":") { fields.push(current); current = ""; continue }
    current += ch
  }
  fields.push(current)
  return fields
}

// `nmcli -t -f NAME,UUID,TYPE connection show` -> saved Wi-Fi profiles.
function parseSavedConnections(text) {
  var saved = []
  var lines = String(text || "").split("\n")
  for (var i = 0; i < lines.length; i++) {
    if (!lines[i]) continue
    var fields = splitTerse(lines[i])
    if (fields.length < 3 || fields[2] !== "802-11-wireless" || !fields[0]) continue
    saved.push({ name: fields[0], uuid: fields[1] })
  }
  return saved
}

// Saved profiles with no network in range, by name. NetworkManager names a
// profile after its SSID unless someone renamed it, so the name is the match.
function savedOutOfRange(saved, rows) {
  var visible = {}
  var list = rows || []
  for (var i = 0; i < list.length; i++) if (list[i]) visible[list[i].ssid] = true
  var result = []
  var seen = {}
  var profiles = saved || []
  for (var j = 0; j < profiles.length; j++) {
    var name = profiles[j].name
    if (visible[name] || seen[name]) continue
    seen[name] = true
    result.push(profiles[j])
  }
  result.sort(function(a, b) { return a.name.toLowerCase() < b.name.toLowerCase() ? -1 : 1 })
  return result
}

// What a tap on a row does: "details" (connected: the action sheet),
// "connect" (open or saved) or "password" (secured and unsaved).
function tapAction(row) {
  if (!row) return ""
  if (row.connected) return "details"
  if (!row.secured || row.known) return "connect"
  return "password"
}

// Long-press actions for a row, in sheet order.
function longPressActions(row) {
  var actions = []
  if (!row) return actions
  if (row.connected) actions.push("disconnect")
  if (row.known || row.connected) actions.push("forget")
  return actions
}

function rowStatus(row, busyKind, failure, connectivity) {
  if (!row) return ""
  if (failure) return failure
  if (busyKind === "connect") return "Connecting…"
  if (busyKind === "disconnect") return "Disconnecting…"
  if (busyKind === "forget") return "Forgetting…"
  if (row.connected) {
    if (connectivity === "portal") return "Sign in required"
    if (connectivity === "limited") return "Connected · No internet"
    return "Connected"
  }
  if (row.known) return "Saved"
  return row.secured ? "Secured" : "Open"
}

// ConnectionFailReason -> message. `reasons` maps the enum's names to its
// values so this stays plain JS.
function failureMessage(reason, needsCredentials, reasons) {
  var r = reasons || {}
  if (needsCredentials && (reason === r.NoSecrets || reason === r.WifiAuthTimeout)) return "Wrong password"
  if (reason === r.WifiNetworkLost) return "Network out of range"
  if (reason === r.WifiClientDisconnected) return "Disconnected"
  if (reason === r.WifiClientFailed) return "Connection failed"
  return "Couldn't connect"
}

// A wrong password reopens the password sheet so it can be typed again.
function shouldReprompt(reason, needsCredentials, reasons) {
  var r = reasons || {}
  return !!needsCredentials && (reason === r.NoSecrets || reason === r.WifiAuthTimeout)
}

// The nmcli fallback for a Quickshell without WifiNetwork.connectWithPsk.
// The password is never an argument: `--ask` makes nmcli read it from stdin.
function nmcliConnectArgv(ssid, ifname) {
  var argv = ["nmcli", "--ask", "device", "wifi", "connect", String(ssid)]
  if (ifname) argv.push("ifname", String(ifname))
  return argv
}

function nmcliFailureMessage(stderr) {
  var text = String(stderr || "")
  if (/secrets were required|802-1x|psk|password|authentication/i.test(text)) return "Wrong password"
  if (/no network with ssid/i.test(text)) return "Network out of range"
  return "Couldn't connect"
}

// The picker's one flat list: section headers, network rows and saved
// profiles out of range. Every entry has every field, so delegates never
// read undefined.
function entry(kind, fields) {
  var e = { kind: kind, text: "", ssid: "", signal: 0, bucket: 0, secured: false, connected: false, known: false, changing: false, uuid: "" }
  for (var key in fields) e[key] = fields[key]
  return e
}

function listEntries(rows, saved, wifiOn, prevBuckets) {
  var entries = []
  if (!wifiOn) return entries
  var value = rows || { connected: null, available: [] }
  var buckets = prevBuckets && typeof prevBuckets === "object" ? prevBuckets : null
  function withBucket(r) {
    var prev = buckets && Object.prototype.hasOwnProperty.call(buckets, r.ssid) ? buckets[r.ssid] : undefined
    var out = {}
    for (var k in r) out[k] = r[k]
    out.bucket = signalBucketWithHysteresis(r.signal, prev)
    return out
  }
  if (value.connected) {
    entries.push(entry("header", { text: "Connected" }))
    entries.push(entry("network", withBucket(value.connected)))
  }
  entries.push(entry("header", { text: "Available networks" }))
  var available = value.available || []
  for (var i = 0; i < available.length; i++) entries.push(entry("network", withBucket(available[i])))
  if (available.length === 0) entries.push(entry("empty", { text: "Searching for networks…" }))
  var profiles = saved || []
  if (profiles.length > 0) {
    entries.push(entry("header", { text: "Saved, not in range" }))
    for (var j = 0; j < profiles.length; j++)
      entries.push(entry("saved", { ssid: profiles[j].name, uuid: profiles[j].uuid, known: true }))
  }
  return entries
}

function collectBuckets(entries) {
  var map = {}
  var list = entries || []
  for (var i = 0; i < list.length; i++) {
    if (list[i] && list[i].kind === "network" && list[i].ssid)
      map[list[i].ssid] = list[i].bucket
  }
  return map
}

// Rows reassign the list model only when something visible changed, so a
// row being pressed isn't rebuilt under the finger.
function sameRows(a, b) {
  return JSON.stringify(a || null) === JSON.stringify(b || null)
}

// Compare entries by rendered fields only, ignoring raw sub-bucket signal
// jitter that did not cross the hysteresis deadband.
function sameVisibleRows(a, b) {
  var left = a || []
  var right = b || []
  if (left.length !== right.length) return false
  for (var i = 0; i < left.length; i++) {
    var x = left[i], y = right[i]
    if (!x || !y) return x === y
    if (x.kind !== y.kind || x.text !== y.text || x.ssid !== y.ssid ||
        x.bucket !== y.bucket || x.secured !== y.secured ||
        x.connected !== y.connected || x.known !== y.known ||
        x.changing !== y.changing || x.uuid !== y.uuid)
      return false
  }
  return true
}

if (typeof module !== "undefined") {
  module.exports = {
    ALERT_ICON: ALERT_ICON,
    CAPTIVE_PORTAL_URL: CAPTIVE_PORTAL_URL,
    findDevice: findDevice,
    signalPercent: signalPercent,
    signalBucket: signalBucket,
    signalBucketWithHysteresis: signalBucketWithHysteresis,
    wifiIcon: wifiIcon,
    wifiIconForBucket: wifiIconForBucket,
    parseProcNetWireless: parseProcNetWireless,
    effectiveSignal: effectiveSignal,
    parseConnectivity: parseConnectivity,
    connectivityState: connectivityState,
    parseConnectivityUri: parseConnectivityUri,
    captivePortalArgv: captivePortalArgv,
    requiresCredentials: requiresCredentials,
    wifiRow: wifiRow,
    sortBySignal: sortBySignal,
    buildRows: buildRows,
    splitTerse: splitTerse,
    parseSavedConnections: parseSavedConnections,
    savedOutOfRange: savedOutOfRange,
    tapAction: tapAction,
    longPressActions: longPressActions,
    rowStatus: rowStatus,
    failureMessage: failureMessage,
    shouldReprompt: shouldReprompt,
    nmcliConnectArgv: nmcliConnectArgv,
    nmcliFailureMessage: nmcliFailureMessage,
    listEntries: listEntries,
    collectBuckets: collectBuckets,
    sameRows: sameRows,
    sameVisibleRows: sameVisibleRows
  }
}
