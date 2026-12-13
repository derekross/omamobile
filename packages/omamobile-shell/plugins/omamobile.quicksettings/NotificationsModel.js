// SPDX-License-Identifier: MIT
// The notification shade under the quick-settings sheet: Omarchy's
// notification history, read from the files its notification service keeps.
// Pure functions, so QuickSettings.qml can render plain objects and Node can
// test them in test/notifications-model.js through module.exports.
//
// Omarchy's service (shell/plugins/notifications/Service.qml) writes one
// single-line JSON file per notification: in ~/.local/state/omarchy/
// notifications/ while its toast is on screen, then moved into history/
// when it expires, is dismissed or is acted on, trimmed to the newest ten.
// "This directory IS the history", as the service says; its IPC can replay
// it as toasts (showHistory) but has no call that returns it. Each file is
// named <timestamp>-<id>.json, the timestamp in milliseconds since the epoch.
// One notification is taken away by that name through the service's forget
// call (omamobile-omarchy patch 0019), never by deleting the file here.
//
// Omarchy 4.5 keeps the same notifications in two files instead (its
// shell/plugins/notifications/Store.js): live.json, the toasts on screen,
// and history.json, the closed ones, newest first. Each is one line, a JSON
// array of rows named by a `key` ("n" and base-36 digits), with `ts`, when
// the notification arrived, in seconds. Its forget call (patch 0019 for
// 4.5) takes that key. parse() reads either layout: a line holding an array
// is 4.5's, a line holding an object is one 4.0 file.

var LIMIT = 10

var MODEL_ROLES = [
  "rowKey",
  "rowKind",
  "key",
  "file",
  "app",
  "desktopEntry",
  "summary",
  "body",
  "glyph",
  "execArgv",
  "execActions",
  "actionsJson",
  "live",
  "inlineReply",
  "replyPlaceholder",
  "urgency",
  "timestamp",
  "groupKey",
  "groupLabel",
  "groupCount",
  "extraCount",
  "extraLabel",
  "groupExpanded",
  "inExpandedGroup",
  "groupIdsJson",
  "groupFilesJson"
]

function str(value) {
  return value === undefined || value === null ? "" : String(value)
}

// The body as one line of plain text. Omarchy keeps the sender's markup
// (b, i, u, a and entities) and styles it when it draws a toast; the shade
// shows text only.
function plainBody(body) {
  return str(body)
    .replace(/<br\s*\/?>/gi, " ")
    .replace(/<[^>]*>/g, "")
    .replace(/&lt;/g, "<").replace(/&gt;/g, ">").replace(/&quot;/g, "\"")
    .replace(/&#39;|&apos;/g, "'").replace(/&nbsp;/g, " ").replace(/&amp;/g, "&")
    .replace(/\s+/g, " ")
    .trim()
}

// Omarchy's own toasts carry their click action as a JSON argv (the
// omarchy-exec-argv hint), which the files keep. The same structural check
// as Omarchy's parseExecArgv: a non-empty array of strings whose program is
// not empty and doesn't start with a dash. Null for anything else.
function execArgv(value) {
  var list = null
  if (Array.isArray(value)) {
    list = value
  } else {
    var text = str(value)
    if (!text) return null
    try { list = JSON.parse(text) } catch (error) { return null }
  }
  if (!Array.isArray(list) || list.length === 0) return null
  for (var i = 0; i < list.length; i++)
    if (typeof list[i] !== "string") return null
  if (list[0] === "" || list[0].charAt(0) === "-") return null
  return list.slice()
}

// The omarchy-actions hint (omarchy-notification-send --action): up to three
// buttons, each with a non-empty label and a valid argv.
function parseExecActions(value) {
  var list = null
  if (Array.isArray(value)) {
    list = value
  } else {
    var text = str(value)
    if (!text) return []
    try { list = JSON.parse(text) } catch (error) { return [] }
  }
  if (!Array.isArray(list) || list.length === 0) return []
  var out = []
  for (var i = 0; i < list.length && out.length < 3; i++) {
    var item = list[i]
    if (!item || typeof item !== "object" || typeof item.label !== "string") continue
    var label = item.label.trim()
    var argv = execArgv(item.argv)
    if (!label || !argv) continue
    out.push({ id: "exec-" + i, label: label, kind: "exec", argv: argv })
  }
  return out
}

// Live sender actions from the notification wire format, skipping "default"
// (already run by tapping the row), "inline-reply" (handled as inline reply),
// and generic "Settings".
function parseSenderActions(value) {
  var list = null
  if (Array.isArray(value)) {
    list = value
  } else {
    var text = str(value)
    if (!text) return []
    try { list = JSON.parse(text) } catch (error) { return [] }
  }
  if (!Array.isArray(list) || list.length === 0) return []
  var out = []
  for (var i = 0; i < list.length && out.length < 6; i++) {
    var item = list[i]
    if (!item || typeof item !== "object") continue
    var id = str(item.id !== undefined ? item.id : item.identifier).trim()
    var label = str(item.label !== undefined ? item.label : (item.text !== undefined ? item.text : id)).trim()
    if (!id || !label || id === "default" || id === "inline-reply") continue
    if (/^settings$/i.test(id) || /^settings$/i.test(label)) continue
    out.push({ id: id, label: label, kind: "sender", argv: null })
  }
  return out
}

function inlineReplyInfo(value, isLive) {
  if (!isLive || !value || typeof value !== "object")
    return { supported: false, placeholder: "" }
  var placeholder = str(value.replyPlaceholder || value.inlineReplyPlaceholder).trim()
  var supported = value.inlineReply === true || value.hasInlineReply === true || placeholder !== ""
  if (!supported && Array.isArray(value.actions)) {
    for (var i = 0; i < value.actions.length; i++) {
      var a = value.actions[i]
      if (!a || typeof a !== "object") continue
      var id = str(a.id !== undefined ? a.id : a.identifier).trim()
      if (id === "inline-reply") {
        supported = true
        if (!placeholder) placeholder = str(a.label !== undefined ? a.label : a.text).trim()
        break
      }
    }
  }
  if (!supported) return { supported: false, placeholder: "" }
  return { supported: true, placeholder: placeholder || "Reply" }
}

// Combined button actions for a row: Omarchy --action buttons plus any live
// sender actions (never on closed history entries).
function rowActions(e) {
  if (!e) return []
  var out = parseExecActions(e.execActions)
  if (e.live) {
    var sender = parseSenderActions(e.actions)
    for (var i = 0; i < sender.length; i++) out.push(sender[i])
  }
  return out
}

function entry(value) {
  var v = value || {}
  var timestamp = Number(v.timestamp || 0)
  if (!isFinite(timestamp) || timestamp < 0) timestamp = 0
  var id = v.originalId || v.id || 0
  var isLive = v.live === true
  var reply = inlineReplyInfo(v, isLive)
  return {
    key: String(timestamp) + "-" + String(id),
    // The service's own name for the file (popupFileName: <timestamp>-
    // <originalId>.json), which its forget call takes.
    file: String(timestamp) + "-" + String(Number(v.originalId) || 0) + ".json",
    app: str(v.app),
    desktopEntry: str(v.desktopEntry || v.appIcon),
    summary: str(v.summary).trim(),
    body: plainBody(v.body),
    glyph: str(v.glyph),
    execArgv: str(v.execArgv),
    execActions: str(v.execActions),
    actions: isLive ? parseSenderActions(v.actions) : [],
    live: isLive,
    inlineReply: reply.supported,
    replyPlaceholder: reply.placeholder,
    urgency: typeof v.urgency === "number" ? v.urgency : 1,
    timestamp: timestamp
  }
}

// One row of Omarchy 4.5's live.json or history.json, in the shape entry()
// gives a 4.0 file: the key is the row's own, and so is the name forget
// takes (`file`); `ts` turns into milliseconds. Null for anything that
// isn't a row with a key 4.5 itself would accept (Store.js KEY).
function storeEntry(value) {
  if (!value || typeof value !== "object" || Array.isArray(value)) return null
  var key = str(value.key)
  if (!/^[A-Za-z0-9_-]{1,120}$/.test(key)) return null
  var ts = Number(value.ts)
  var timestamp = isFinite(ts) && ts > 0 ? Math.round(ts * 1000) : 0
  var isLive = value.live === false ? false
    : (value.live === true || (value.closed_ts === undefined && value.closed_reason === undefined))
  var reply = inlineReplyInfo(value, isLive)
  return {
    key: key,
    file: key,
    app: str(value.app),
    desktopEntry: str(value.desktopEntry || value.appIcon),
    summary: str(value.summary).trim(),
    body: plainBody(value.body),
    glyph: str(value.glyph),
    execArgv: str(value.execArgv),
    execActions: str(value.execActions),
    actions: isLive ? parseSenderActions(value.actions) : [],
    live: isLive,
    inlineReply: reply.supported,
    replyPlaceholder: reply.placeholder,
    urgency: typeof value.urgency === "number" ? value.urgency : 1,
    timestamp: timestamp
  }
}

// The concatenation of every history and on-screen file (`awk 1` over both
// directories on 4.0, live.json and history.json on 4.5), newest first,
// each notification once (a toast moving into history can be read in both
// places), at most `limit`. Torn lines from a crash mid-write are skipped,
// as Omarchy skips them.
function parse(raw, limit) {
  var max = typeof limit === "number" ? Math.max(0, limit) : LIMIT
  var lines = str(raw).split("\n")
  var seen = {}
  var out = []
  for (var i = 0; i < lines.length; i++) {
    var line = lines[i].trim()
    if (!line) continue
    var value = null
    try { value = JSON.parse(line) } catch (error) { continue }
    var rows
    if (Array.isArray(value)) rows = value.map(storeEntry)
    else if (value && typeof value === "object") rows = [entry(value)]
    else continue
    for (var j = 0; j < rows.length; j++) {
      var e = rows[j]
      if (!e || (!e.summary && !e.body)) continue
      if (seen[e.key]) continue
      seen[e.key] = true
      out.push(e)
    }
  }
  out.sort(function(a, b) { return b.timestamp - a.timestamp })
  return out.slice(0, max)
}

// What the shade shows: parse(), less the notifications swiped away.
// `hidden` maps an entry's key to when it was swiped (ms). The service
// deletes its file a moment later, so until a read no longer finds the
// file, the row stays out; a mark older than graceMs (a forget that never
// happened, say on an Omarchy without the forget call) lapses, and the row
// comes back rather than staying hidden for a notification that is still
// there. Returns the rows, the marks still needed and the forget name of
// every notification read, shown or not (Clear all on 4.5 forgets them).
function shown(raw, hidden, now, graceMs, limit) {
  var marks = hidden || {}
  var grace = typeof graceMs === "number" ? graceMs : 15000
  var max = typeof limit === "number" ? Math.max(0, limit) : LIMIT
  var all = parse(raw, Infinity)
  var present = {}
  for (var i = 0; i < all.length; i++) present[all[i].key] = true
  var kept = {}
  for (var key in marks) {
    if (!marks.hasOwnProperty(key) || !present[key]) continue
    if (Number(now) - Number(marks[key]) <= grace) kept[key] = marks[key]
  }
  var out = all.filter(function(e) { return !kept.hasOwnProperty(e.key) })
  return { entries: out.slice(0, max), hidden: kept, files: all.map(function(e) { return e.file }) }
}

function without(entries, key) {
  return (entries || []).filter(function(e) { return e && e.key !== key })
}

function withoutKeys(entries, keys) {
  var drop = {}
  var list = Array.isArray(keys) ? keys : []
  for (var i = 0; i < list.length; i++) drop[str(list[i])] = true
  return (entries || []).filter(function(e) { return e && !drop[str(e.key)] })
}

// ---------------------------------------------------------------- app grouping

function normalizeGroupPart(value) {
  return str(value).trim().toLowerCase().replace(/\.desktop$/i, "").replace(/\s+/g, " ")
}

// Normalized group identifier for an entry: appName/app first, then
// desktopEntry, then summary, then per-item fallback.
function appGroupKey(item) {
  if (!item || typeof item !== "object") return "other"
  var app = normalizeGroupPart(item.appName !== undefined ? item.appName : item.app)
  if (app) return "app:" + app
  var desktop = normalizeGroupPart(item.desktopEntry)
  if (desktop) return "desktop:" + desktop
  var summary = normalizeGroupPart(item.summary)
  if (summary) return "summary:" + summary
  return "item:" + (str(item.key) || "other")
}

function appGroupLabel(item) {
  if (!item || typeof item !== "object") return ""
  var app = str(item.appName !== undefined ? item.appName : item.app).trim()
  if (app) return app
  var desktop = str(item.desktopEntry).trim().replace(/\.desktop$/i, "")
  if (desktop) return desktop
  return str(item.summary).trim() || "Notifications"
}

function isGroupExpanded(expandedGroups, groupKey) {
  if (!expandedGroups || !groupKey) return false
  if (Array.isArray(expandedGroups)) return expandedGroups.indexOf(groupKey) >= 0
  if (typeof expandedGroups.has === "function") return expandedGroups.has(groupKey)
  return expandedGroups[groupKey] === true
}

function copyRowWithGroup(item, extra) {
  var out = {}
  for (var k in item) {
    if (Object.prototype.hasOwnProperty.call(item, k)) out[k] = item[k]
  }
  for (var e in extra) {
    if (Object.prototype.hasOwnProperty.call(extra, e)) out[e] = extra[e]
  }
  return out
}

// Groups notifications by normalized app key, keeping groups ordered newest-first
// by their most recent notification.
// - Single-item groups emit one plain "item" row.
// - Collapsed multi-item groups emit the newest notification with groupCount,
//   extraCount, extraLabel ("+N more"), and groupIds/groupFiles.
// - Expanded multi-item groups emit a "group-header" row (for collapse &
//   per-group clear) followed by every notification in that group.
function groupNotifications(items, expandedGroups) {
  var list = Array.isArray(items) ? items : []
  var groupsByKey = {}
  var groups = []

  for (var i = 0; i < list.length; i++) {
    var item = list[i]
    if (!item || typeof item !== "object") continue
    var gKey = appGroupKey(item)
    var bucket = groupsByKey[gKey]
    if (!bucket) {
      bucket = {
        groupKey: gKey,
        groupLabel: appGroupLabel(item),
        firstOrder: i,
        newestTs: Number(item.timestamp || 0),
        items: []
      }
      groupsByKey[gKey] = bucket
      groups.push(bucket)
    }
    var ts = Number(item.timestamp || 0)
    if (ts > bucket.newestTs) bucket.newestTs = ts
    bucket.items.push({ item: item, order: i, ts: ts })
  }

  for (var g = 0; g < groups.length; g++) {
    groups[g].items.sort(function(a, b) {
      if (b.ts !== a.ts) return b.ts - a.ts
      return a.order - b.order
    })
  }

  groups.sort(function(a, b) {
    if (b.newestTs !== a.newestTs) return b.newestTs - a.newestTs
    return a.firstOrder - b.firstOrder
  })

  var out = []
  for (var k = 0; k < groups.length; k++) {
    var grp = groups[k]
    var members = grp.items.map(function(w) { return w.item })
    var ids = members.map(function(m) { return str(m.key) })
    var files = members.map(function(m) { return str(m.file || m.key) })
    var count = members.length

    if (count === 1) {
      var single = members[0]
      out.push(copyRowWithGroup(single, {
        rowKey: str(single.key),
        rowKind: "item",
        groupKey: grp.groupKey,
        groupLabel: grp.groupLabel,
        groupCount: 1,
        extraCount: 0,
        extraLabel: "",
        groupExpanded: false,
        inExpandedGroup: false,
        groupIds: ids,
        groupFiles: files
      }))
      continue
    }

    var expanded = isGroupExpanded(expandedGroups, grp.groupKey)
    if (!expanded) {
      var lead = members[0]
      var extraCount = count - 1
      out.push(copyRowWithGroup(lead, {
        rowKey: str(lead.key),
        rowKind: "group-summary",
        groupKey: grp.groupKey,
        groupLabel: grp.groupLabel,
        groupCount: count,
        extraCount: extraCount,
        extraLabel: "+" + extraCount + " more",
        groupExpanded: false,
        inExpandedGroup: false,
        groupIds: ids,
        groupFiles: files
      }))
      continue
    }

    var newestMember = members[0]
    out.push({
      rowKey: "group-header:" + grp.groupKey,
      rowKind: "group-header",
      key: "group-header:" + grp.groupKey,
      file: "",
      app: grp.groupLabel,
      desktopEntry: str(newestMember.desktopEntry),
      summary: grp.groupLabel,
      body: "",
      glyph: str(newestMember.glyph),
      execArgv: "",
      execActions: "",
      actions: [],
      live: false,
      inlineReply: false,
      replyPlaceholder: "",
      urgency: 1,
      timestamp: grp.newestTs,
      groupKey: grp.groupKey,
      groupLabel: grp.groupLabel,
      groupCount: count,
      extraCount: 0,
      extraLabel: "",
      groupExpanded: true,
      inExpandedGroup: false,
      groupIds: ids,
      groupFiles: files
    })

    for (var m = 0; m < members.length; m++) {
      var member = members[m]
      out.push(copyRowWithGroup(member, {
        rowKey: str(member.key),
        rowKind: "item",
        groupKey: grp.groupKey,
        groupLabel: grp.groupLabel,
        groupCount: count,
        extraCount: 0,
        extraLabel: "",
        groupExpanded: true,
        inExpandedGroup: true,
        groupIds: ids,
        groupFiles: files
      }))
    }
  }
  return out
}

// ---------------------------------------------------------------- keyed ListModel diff

// Normalises any notification / grouped row to fixed primitive ListModel roles
// so QML ListModel never drops keys or changes role types.
function toModelRow(item) {
  var r = item || {}
  var actions = rowActions(r)
  var ids = Array.isArray(r.groupIds) ? r.groupIds : (r.key ? [str(r.key)] : [])
  var files = Array.isArray(r.groupFiles) ? r.groupFiles : (r.file ? [str(r.file)] : [])
  var timestamp = Number(r.timestamp || 0)
  if (!isFinite(timestamp) || timestamp < 0) timestamp = 0
  return {
    rowKey: str(r.rowKey || r.key),
    rowKind: str(r.rowKind || "item"),
    key: str(r.key),
    file: str(r.file),
    app: str(r.app !== undefined ? r.app : r.appName),
    desktopEntry: str(r.desktopEntry),
    summary: str(r.summary),
    body: str(r.body),
    glyph: str(r.glyph),
    execArgv: str(r.execArgv),
    execActions: str(r.execActions),
    actionsJson: JSON.stringify(actions),
    live: r.live === true,
    inlineReply: r.live === true && r.inlineReply === true,
    replyPlaceholder: r.live === true && r.inlineReply === true ? str(r.replyPlaceholder || "Reply") : "",
    urgency: typeof r.urgency === "number" ? r.urgency : 1,
    timestamp: timestamp,
    groupKey: str(r.groupKey || appGroupKey(r)),
    groupLabel: str(r.groupLabel || appGroupLabel(r)),
    groupCount: typeof r.groupCount === "number" && r.groupCount > 0 ? r.groupCount : 1,
    extraCount: typeof r.extraCount === "number" && r.extraCount > 0 ? r.extraCount : 0,
    extraLabel: str(r.extraLabel),
    groupExpanded: r.groupExpanded === true,
    inExpandedGroup: r.inExpandedGroup === true,
    groupIdsJson: JSON.stringify(ids),
    groupFilesJson: JSON.stringify(files)
  }
}

// Minimal incremental operations (remove, insert, move, update) to transform
// `oldKeys` into `newKeys` without removing keys that survive.
function diffKeyedList(oldKeys, newKeys) {
  var oldList = Array.isArray(oldKeys) ? oldKeys.map(str) : []
  var rawNew = Array.isArray(newKeys) ? newKeys.map(str) : []
  var nextKeys = []
  var nextSet = {}
  for (var i = 0; i < rawNew.length; i++) {
    var k = rawNew[i]
    if (!k || nextSet[k]) continue
    nextSet[k] = true
    nextKeys.push(k)
  }

  var ops = []
  var current = oldList.slice()
  var seenOld = {}
  var keep = []
  for (var a = 0; a < current.length; a++) {
    var ok = current[a]
    if (nextSet[ok] && !seenOld[ok]) {
      seenOld[ok] = true
      keep.push(true)
    } else {
      keep.push(false)
    }
  }
  for (var r = current.length - 1; r >= 0; r--) {
    if (!keep[r]) {
      ops.push({ op: "remove", index: r, key: current[r] })
      current.splice(r, 1)
    }
  }

  for (var t = 0; t < nextKeys.length; t++) {
    var want = nextKeys[t]
    var at = current.indexOf(want, t)
    if (at < 0) {
      ops.push({ op: "insert", index: t, key: want })
      current.splice(t, 0, want)
    } else if (at > t) {
      ops.push({ op: "move", from: at, to: t, key: want })
      var moved = current.splice(at, 1)[0]
      current.splice(t, 0, moved)
      ops.push({ op: "update", index: t, key: want })
    } else {
      ops.push({ op: "update", index: t, key: want })
    }
  }
  return ops
}

// Incrementally updates a QML ListModel (or compatible test stub with
// count/get/insert/remove/move/setProperty) in place, preserving surviving
// delegates across arrivals, removals, reorders and expand/collapse.
function syncListModel(model, items, keyFn) {
  if (!model) return []
  var list = Array.isArray(items) ? items : []
  var getKey = typeof keyFn === "function"
    ? keyFn
    : function(item) { return str(item && (item.rowKey || item.key)) }
  var byKey = {}
  var newKeys = []
  for (var i = 0; i < list.length; i++) {
    var row = toModelRow(list[i])
    var k = str(getKey(list[i])) || row.rowKey
    if (!k || byKey[k]) continue
    row.rowKey = k
    byKey[k] = row
    newKeys.push(k)
  }

  var oldKeys = []
  for (var j = 0; j < model.count; j++) {
    var existing = model.get(j)
    oldKeys.push(str(existing && (existing.rowKey !== undefined ? existing.rowKey : existing.key)))
  }

  var ops = diffKeyedList(oldKeys, newKeys)
  for (var p = 0; p < ops.length; p++) {
    var step = ops[p]
    if (step.op === "remove") {
      model.remove(step.index, 1)
    } else if (step.op === "insert") {
      model.insert(step.index, byKey[step.key])
    } else if (step.op === "move") {
      model.move(step.from, step.to, 1)
    } else if (step.op === "update") {
      var target = byKey[step.key]
      var cur = model.get(step.index)
      if (!cur || !target) continue
      for (var m = 0; m < MODEL_ROLES.length; m++) {
        var role = MODEL_ROLES[m]
        if (cur[role] !== target[role]) model.setProperty(step.index, role, target[role])
      }
    }
  }
  return ops
}

// How a sideways swipe on a row ends: -1 or 1 to fly off that side and
// take the notification away, 0 to spring back. Past 35% of the row's
// width, or a flick the same way at flingSpeed px/s or faster once it has
// moved a tenth of the width (as Omarchy's toasts, patch 0017).
function swipeOutcome(offset, velocity, width, flingSpeed) {
  var w = Number(width), x = Number(offset), v = Number(velocity) || 0
  if (!(w > 0) || !isFinite(x) || x === 0) return 0
  var distance = Math.abs(x)
  var flung = v * x > 0 && Math.abs(v) >= Number(flingSpeed) && distance >= w * 0.1
  if (distance >= w * 0.35 || flung) return x < 0 ? -1 : 1
  return 0
}

function newest(entries) {
  var most = 0
  var list = entries || []
  for (var i = 0; i < list.length; i++)
    if (list[i] && list[i].timestamp > most) most = list[i].timestamp
  return most
}

// What a tap on a row runs: the toast's own action when Omarchy gave it one,
// otherwise Omarchy's focus helper for the sending app (what a click on a
// toast without a live action does). Null when there is nothing to do.
function tapArgv(e) {
  if (!e) return null
  var argv = execArgv(e.execArgv)
  if (argv) return argv
  if (e.app) return ["omarchy-hyprland-focus-app", e.app]
  return null
}

// How long ago, in a few characters: "now", "5 min", "3 h", "2 d".
function ago(timestamp, now) {
  var ms = Number(now) - Number(timestamp)
  if (!isFinite(ms) || Number(timestamp) <= 0) return ""
  var minutes = Math.floor(Math.max(0, ms) / 60000)
  if (minutes < 1) return "now"
  if (minutes < 60) return minutes + " min"
  var hours = Math.floor(minutes / 60)
  if (hours < 24) return hours + " h"
  return Math.floor(hours / 24) + " d"
}

function title(count) {
  return count > 0 ? "Notifications · " + count : "Notifications"
}

if (typeof module !== "undefined") {
  module.exports = {
    LIMIT: LIMIT,
    MODEL_ROLES: MODEL_ROLES,
    plainBody: plainBody,
    execArgv: execArgv,
    parseExecActions: parseExecActions,
    parseSenderActions: parseSenderActions,
    rowActions: rowActions,
    entry: entry,
    storeEntry: storeEntry,
    parse: parse,
    shown: shown,
    without: without,
    withoutKeys: withoutKeys,
    appGroupKey: appGroupKey,
    appGroupLabel: appGroupLabel,
    groupNotifications: groupNotifications,
    toModelRow: toModelRow,
    diffKeyedList: diffKeyedList,
    syncListModel: syncListModel,
    swipeOutcome: swipeOutcome,
    newest: newest,
    tapArgv: tapArgv,
    ago: ago,
    title: title
  }
}
