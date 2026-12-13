// SPDX-License-Identifier: MIT
// The quick-settings shade's rows under a finger (test/shade-touch runs
// this): NotificationRow.qml in a list built as the shade builds it (a
// Flickable over a Column of a Repeater backed by a keyed ListModel), with a
// stand-in for the sheet that records what the rows ask of it and groups,
// forgets, runs actions and sends inline replies as QuickSettings.qml does.
import QtQuick
import QtTest
import "quicksettings/NotificationsModel.js" as NotificationsModel
import "quicksettings"

Item {
  id: top
  width: 412
  height: 892

  ListModel { id: shadeModel }

  QtObject {
    id: sheet
    property color foreground: "#c0caf5"
    property double nowMs: Date.now()
    property var notifications: []
    property var expandedGroups: ({})
    property string replyKey: ""
    property bool replyFocused: false
    property var opened: []
    property var forgotten: []
    property var forgottenGroups: []
    property var invokedActions: []
    property var replies: []

    function syncModel() {
      var grouped = NotificationsModel.groupNotifications(notifications, expandedGroups)
      NotificationsModel.syncListModel(shadeModel, grouped)
    }

    function openNotification(entry) { opened = opened.concat([String(entry.key)]) }

    function forgetNotification(entry) {
      var key = String(entry.key)
      var file = String(entry.file)
      forgotten = forgotten.concat([file])
      Qt.callLater(function() {
        sheet.notifications = NotificationsModel.without(sheet.notifications, key)
        sheet.syncModel()
      })
      return true
    }

    function toggleNotificationGroup(groupKey) {
      var next = Object.assign({}, expandedGroups)
      if (next[groupKey]) delete next[groupKey]
      else next[groupKey] = true
      expandedGroups = next
      syncModel()
    }

    function forgetNotificationGroup(groupKey, ids, files) {
      forgottenGroups = forgottenGroups.concat([{ groupKey: groupKey, ids: ids.slice(), files: files.slice() }])
      var next = Object.assign({}, expandedGroups)
      delete next[groupKey]
      expandedGroups = next
      Qt.callLater(function() {
        sheet.notifications = NotificationsModel.withoutKeys(sheet.notifications, ids)
        sheet.syncModel()
      })
      return true
    }

    function invokeNotificationAction(entry, action) {
      invokedActions = invokedActions.concat([{ key: String(entry.key), id: action.id, kind: action.kind }])
      return true
    }

    function openReply(key) { replyKey = String(key || "") }
    function closeReply(key) { if (!key || replyKey === String(key)) { replyKey = ""; replyFocused = false } }
    function setReplyFocus(key, focused) { replyFocused = !!focused }

    function sendNotificationReply(entry, text) {
      replies = replies.concat([{ key: String(entry.key), text: text }])
      replyKey = ""
      replyFocused = false
      return true
    }
  }

  Flickable {
    id: list
    x: 16
    y: 100
    width: 380
    height: 360
    contentWidth: width
    contentHeight: rows.implicitHeight
    boundsBehavior: Flickable.StopAtBounds
    clip: true

    Column {
      id: rows
      width: list.width
      spacing: 4

      Repeater {
        id: repeater
        model: shadeModel
        delegate: NotificationRow {
          host: sheet
          entry: model
          width: rows.width
          swipeEnabled: !list.moving
        }
      }
    }
  }

  TestCase {
    id: test
    name: "ShadeTouch"
    when: windowShown

    function resetSheet(entries) {
      sheet.expandedGroups = ({})
      sheet.replyKey = ""
      sheet.replyFocused = false
      sheet.opened = []
      sheet.forgotten = []
      sheet.forgottenGroups = []
      sheet.invokedActions = []
      sheet.replies = []
      sheet.notifications = entries
      sheet.syncModel()
      list.contentY = 0
    }

    function fill(n) {
      var lines = []
      for (var i = 0; i < n; i++)
        lines.push(JSON.stringify({ id: i + 1, originalId: i + 1, app: "app" + i, summary: "Note " + i,
                                    body: "Body of note " + i + " that runs on to a second line of text",
                                    execArgv: JSON.stringify(["omarchy-launch-" + i]), urgency: 1,
                                    timestamp: 1760000000000 + i * 1000 }))
      resetSheet(NotificationsModel.parse(lines.join("\n")))
      tryCompare(repeater, "count", n)
      waitForRendering(list)
    }

    function rowAt(i) { return repeater.itemAt(i) }

    function findChild(item, name) {
      if (!item) return null
      if (item.objectName === name && item.visible) return item
      for (var i = 0; i < item.children.length; i++) {
        var hit = findChild(item.children[i], name)
        if (hit) return hit
      }
      return null
    }

    function tapItem(item) {
      var t = touchEvent(top)
      var p = item.mapToItem(top, item.width / 2, item.height / 2)
      t.press(0, top, p.x, p.y).commit()
      t.release(0, top, p.x, p.y).commit()
    }

    // A finger from (x, y) on the row, moved by (dx, dy) in steps.
    function drag(item, x, y, dx, dy, steps, stepMs) {
      var t = touchEvent(top)
      var p = item.mapToItem(top, x, y)
      t.press(0, top, p.x, p.y).commit()
      for (var s = 1; s <= steps; s++) {
        wait(stepMs)
        t.move(0, top, p.x + dx * s / steps, p.y + dy * s / steps).commit()
      }
      wait(stepMs)
      t.release(0, top, p.x + dx, p.y + dy).commit()
    }

    function test_a_tap_runs_the_rows_action() {
      fill(3)
      var row = rowAt(1)
      tapItem(row)
      tryVerify(function() { return sheet.opened.length === 1 })
      compare(sheet.opened[0], row.entry.key)
      compare(sheet.forgotten.length, 0)
      compare(row.swipeOffset, 0)
    }

    function test_a_swipe_takes_one_notification_away() {
      fill(3)
      var row = rowAt(0)
      var key = String(row.entry.key), file = String(row.entry.file)
      drag(row, 40, row.height / 2, 260, 0, 12, 16)
      tryVerify(function() { return sheet.forgotten.length === 1 }, 2000)
      compare(sheet.forgotten[0], file)
      tryCompare(repeater, "count", 2)
      compare(sheet.opened.length, 0, "the swipe didn't also tap")
      for (var i = 0; i < repeater.count; i++) verify(String(rowAt(i).entry.key) !== key)
    }

    function test_a_swipe_left_also_takes_it_away() {
      fill(2)
      var row = rowAt(1)
      var file = String(row.entry.file)
      drag(row, row.width - 40, row.height / 2, -260, 0, 12, 16)
      tryVerify(function() { return sheet.forgotten.length === 1 }, 2000)
      compare(sheet.forgotten[0], file)
    }

    function test_the_gap_closes_as_it_goes() {
      fill(3)
      var row = rowAt(0)
      var below = rowAt(1)
      var start = below.y
      drag(row, 40, row.height / 2, 260, 0, 12, 16)
      tryVerify(function() { return row.fold < 1 }, 1000, "the row folds")
      tryVerify(function() { return sheet.forgotten.length === 1 }, 2000)
      tryCompare(repeater, "count", 2)
      tryVerify(function() { return rowAt(0).y < start }, 1000, "the next row moves up")
    }

    function test_a_short_swipe_springs_back() {
      fill(3)
      var row = rowAt(0)
      drag(row, 40, row.height / 2, 80, 0, 16, 40)
      tryCompare(row, "swipeOffset", 0, 1000)
      wait(300)
      compare(sheet.forgotten.length, 0)
      compare(sheet.opened.length, 0, "nor is it a tap")
      compare(repeater.count, 3)
      verify(!row.dismissing)
    }

    function test_a_vertical_drag_scrolls_the_list() {
      fill(8)
      verify(list.contentHeight > list.height, "more rows than fit")
      var row = rowAt(1)
      drag(row, row.width / 2, row.height / 2, 0, -180, 12, 16)
      tryVerify(function() { return list.contentY > 40 }, 1000, "the list scrolled")
      wait(400)
      compare(sheet.forgotten.length, 0)
      compare(sheet.opened.length, 0)
      for (var i = 0; i < repeater.count; i++) compare(rowAt(i).swipeOffset, 0)
    }

    function test_keyed_listmodel_preserves_delegates_on_arrival() {
      fill(2)
      var firstDelegate = rowAt(0)
      var secondDelegate = rowAt(1)
      var arrival = {
        key: "arrived-1", file: "arrived-1", app: "Clock", summary: "Alarm", body: "Wake up",
        glyph: "", execArgv: "", execActions: "", actions: [], live: true,
        inlineReply: false, replyPlaceholder: "", urgency: 1, timestamp: 1760000999000
      }
      sheet.notifications = [arrival].concat(sheet.notifications)
      sheet.syncModel()
      tryCompare(repeater, "count", 3)
      compare(rowAt(1), firstDelegate, "surviving delegate was not torn down on arrival")
      compare(rowAt(2), secondDelegate, "second surviving delegate was not torn down")
    }

    function test_grouped_stack_expand_collapse_and_clear() {
      var grouped = [
        { key: "s3", file: "s3", app: "Signal", summary: "Ana", body: "msg 3", glyph: "", execArgv: "", execActions: "", actions: [], live: false, inlineReply: false, replyPlaceholder: "", urgency: 1, timestamp: 3000 },
        { key: "s2", file: "s2", app: "Signal", summary: "Ana", body: "msg 2", glyph: "", execArgv: "", execActions: "", actions: [], live: false, inlineReply: false, replyPlaceholder: "", urgency: 1, timestamp: 2000 },
        { key: "s1", file: "s1", app: "Signal", summary: "Ana", body: "msg 1", glyph: "", execArgv: "", execActions: "", actions: [], live: false, inlineReply: false, replyPlaceholder: "", urgency: 1, timestamp: 1000 },
        { key: "m1", file: "m1", app: "Mail", summary: "Receipt", body: "done", glyph: "", execArgv: "", execActions: "", actions: [], live: false, inlineReply: false, replyPlaceholder: "", urgency: 1, timestamp: 1500 }
      ]
      resetSheet(grouped)
      tryCompare(repeater, "count", 2)
      waitForRendering(list)

      var leadDelegate = rowAt(0)
      var expandBtn = findChild(leadDelegate, "groupExpand")
      verify(expandBtn !== null, "collapsed group shows +2 more")
      tapItem(expandBtn)
      tryCompare(repeater, "count", 5)
      compare(sheet.opened.length, 0, "tapping +2 more did not open the notification")
      compare(rowAt(1), leadDelegate, "expanding preserved the lead delegate")

      var header = rowAt(0)
      var collapseBtn = findChild(header, "groupCollapse")
      verify(collapseBtn !== null)
      tapItem(collapseBtn)
      tryCompare(repeater, "count", 2)

      var clearBtn = findChild(rowAt(0), "groupClear")
      verify(clearBtn !== null)
      tapItem(clearBtn)
      tryVerify(function() { return sheet.forgottenGroups.length === 1 })
      compare(sheet.forgottenGroups[0].ids.join(","), "s3,s2,s1")
      tryCompare(repeater, "count", 1)
    }

    function test_live_action_button_and_inline_reply() {
      var liveItem = {
        key: "nmsg1", file: "nmsg1", app: "Messages", summary: "Ada", body: "Are we on for 6?",
        glyph: "", execArgv: "", execActions: "",
        actions: [{ id: "mark-read", label: "Mark read", kind: "sender", argv: null }],
        live: true, inlineReply: true, replyPlaceholder: "Reply to Ada",
        urgency: 1, timestamp: 1760000500000
      }
      resetSheet([liveItem])
      tryCompare(repeater, "count", 1)
      waitForRendering(list)

      var row = rowAt(0)
      var actionBtn = findChild(row, "notificationAction")
      verify(actionBtn !== null, "sender action button is shown")
      tapItem(actionBtn)
      tryVerify(function() { return sheet.invokedActions.length === 1 })
      compare(sheet.invokedActions[0].id, "mark-read")
      compare(sheet.opened.length, 0)

      var replyBtn = findChild(row, "notificationReply")
      verify(replyBtn !== null, "Reply button is shown for live inline-reply row")
      tapItem(replyBtn)
      tryCompare(sheet, "replyKey", "nmsg1")
      var field = findChild(row, "replyField")
      verify(field !== null, "inline reply TextField opens")
      tryCompare(sheet, "replyFocused", true, 500)
      field.text = "On my way"
      waitForRendering(list)

      var sendBtn = findChild(row, "replySend")
      verify(sendBtn !== null)
      tapItem(sendBtn)
      tryVerify(function() { return sheet.replies.length === 1 })
      compare(sheet.replies[0].text, "On my way")
      compare(sheet.replyFocused, false, "focus flag clears after sending")
    }
  }
}
