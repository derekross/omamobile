// SPDX-License-Identifier: MIT
import QtQuick
import qs.Commons
import qs.Commons as Commons
import qs.Ui
import "NotificationsModel.js" as NotificationsModel
import "Readable.js" as Readable

// A row of the notification shade (QuickSettings.qml): the sender's glyph,
// app and age, summary, and two lines of the body. A tap runs what a tap on
// the toast would have. A sideways swipe moves the row with the finger and
// fades it; let go past 35% of the width, or flick it, and it flies off that
// side, the gap closes, and the host forgets that notification (or collapsed
// app stack). Short of that it springs back. Both gestures start only past a
// drag threshold, so a tap still taps, and the swipe takes sideways movement
// only, so the list still scrolls.
//
// Multi-notification app groups collapse to their newest entry with a
// "+N more" control and per-group Clear; expanded groups lead with a compact
// collapse/clear header above their individual rows. Live notifications also
// surface sender action buttons and inline reply when the sender offers them.
Item {
  id: row

  // The quick-settings sheet: foreground, nowMs, openNotification(entry),
  // forgetNotification(entry), toggleNotificationGroup(groupKey),
  // forgetNotificationGroup(groupKey, ids, files), invokeNotificationAction(entry, action),
  // sendNotificationReply(entry, text), openReply(key), closeReply(key), setReplyFocus(key, focused).
  property var host: null
  property var entry: ({})
  // Off while the list is scrolling.
  property bool swipeEnabled: true

  readonly property string rowKind: entry && entry.rowKind ? String(entry.rowKind) : "item"
  readonly property bool isGroupHeader: rowKind === "group-header"
  readonly property string groupKey: entry && entry.groupKey ? String(entry.groupKey) : ""
  readonly property string groupLabel: entry && entry.groupLabel ? String(entry.groupLabel) : (entry && entry.app ? String(entry.app) : "")
  readonly property int groupCount: entry && entry.groupCount ? Number(entry.groupCount) : 1
  readonly property int extraCount: entry && entry.extraCount ? Number(entry.extraCount) : 0
  readonly property string extraLabel: entry && entry.extraLabel ? String(entry.extraLabel)
    : (extraCount > 0 ? "+" + extraCount + " more" : "")
  readonly property bool isCollapsedGroup: rowKind === "group-summary" && extraCount > 0
  readonly property bool inExpandedGroup: !!(entry && entry.inExpandedGroup)

  readonly property var groupIds: parseStringList(entry ? entry.groupIdsJson : undefined, entry ? entry.groupIds : null, entry && entry.key ? [String(entry.key)] : [])
  readonly property var groupFiles: parseStringList(entry ? entry.groupFilesJson : undefined, entry ? entry.groupFiles : null, entry && entry.file ? [String(entry.file)] : [])
  readonly property var actions: parseActionsList(entry)

  readonly property bool canInlineReply: !isGroupHeader && !!(entry && entry.live && entry.inlineReply)
  readonly property string replyPlaceholder: entry && entry.replyPlaceholder ? String(entry.replyPlaceholder) : "Reply"
  property bool localReplyOpen: false
  readonly property bool replyOpen: canInlineReply && (
    host && typeof host.openReply === "function"
      ? String(host.replyKey || "") !== "" && String(host.replyKey || "") === String(entry && entry.key || "")
      : localReplyOpen
  )

  readonly property bool hasFooter: !isGroupHeader && (isCollapsedGroup || actions.length > 0 || (canInlineReply && !replyOpen))
  readonly property bool actionable: !isGroupHeader && !!NotificationsModel.tapArgv(entry)
  readonly property color foreground: host ? host.foreground : Commons.Color.popups.text

  // How far the row has been swiped sideways (px), and the finger's speed
  // when it was let go (px/s).
  property real swipeOffset: 0
  property real swipeVelocity: 0
  property bool dismissing: false
  // 1 in the list; down to 0 as the gap closes after a swipe away.
  property real fold: 1
  readonly property bool swiping: swipeHandler.active || swipeAnimation.running || dismissing

  readonly property real naturalHeight: isGroupHeader
    ? Math.max(44, groupHeaderRow.implicitHeight + Style.spacing.xs * 2)
    : Math.max(44, cardColumn.implicitHeight + Style.spacing.md * 2)
  height: naturalHeight * fold
  visible: fold > 0
  clip: fold < 1

  function parseStringList(jsonText, fallbackArray, defaultList) {
    if (typeof jsonText === "string" && jsonText !== "") {
      try {
        let parsed = JSON.parse(jsonText)
        if (Array.isArray(parsed)) return parsed
      } catch (error) {}
    }
    if (Array.isArray(fallbackArray)) return fallbackArray
    return defaultList
  }

  function parseActionsList(item) {
    if (!item) return []
    if (typeof item.actionsJson === "string" && item.actionsJson !== "") {
      try {
        let parsed = JSON.parse(item.actionsJson)
        if (Array.isArray(parsed)) return parsed
      } catch (error) {}
    }
    return NotificationsModel.rowActions(item)
  }

  function notifyReplyFocus(focused) {
    if (host && typeof host.setReplyFocus === "function")
      host.setReplyFocus(String(entry && entry.key || ""), !!focused)
  }

  function openReply() {
    if (!canInlineReply) return
    if (host && typeof host.openReply === "function") host.openReply(String(entry && entry.key || ""))
    else localReplyOpen = true
    Qt.callLater(function() { if (replyField.visible) replyField.forceActiveFocus() })
  }

  function cancelReply() {
    replyField.text = ""
    replyField.focus = false
    notifyReplyFocus(false)
    if (host && typeof host.closeReply === "function") host.closeReply(String(entry && entry.key || ""))
    else localReplyOpen = false
  }

  function submitReply() {
    var text = replyField.text.trim()
    if (!text || !canInlineReply) return
    var sent = true
    if (host && typeof host.sendNotificationReply === "function")
      sent = host.sendNotificationReply(entry, text) !== false
    if (sent) {
      replyField.text = ""
      replyField.focus = false
      notifyReplyFocus(false)
      if (host && typeof host.closeReply === "function") host.closeReply(String(entry && entry.key || ""))
      else localReplyOpen = false
    }
  }

  onReplyOpenChanged: {
    if (!replyOpen) {
      replyField.text = ""
      notifyReplyFocus(false)
    }
  }

  Component.onDestruction: notifyReplyFocus(false)

  function finishSwipe() {
    var way = NotificationsModel.swipeOutcome(swipeOffset, swipeVelocity, width, Style.space(900))
    swipeAnimation.dismiss = way !== 0
    swipeAnimation.to = way * (width + Style.space(24))
    if (way !== 0) dismissing = true
    swipeAnimation.restart()
  }

  // ---------- Expanded group header: app name, count, collapse and Clear
  Item {
    id: groupHeaderRow
    visible: row.isGroupHeader
    width: row.width
    implicitHeight: Math.max(44, Math.max(collapseTitle.implicitHeight, headerClear.implicitHeight))
    height: row.naturalHeight

    Item {
      id: collapseArea
      objectName: "groupCollapse"
      anchors.left: parent.left
      anchors.right: headerClear.left
      anchors.rightMargin: Style.spacing.sm
      anchors.top: parent.top
      anchors.bottom: parent.bottom

      Rectangle {
        anchors.fill: parent
        radius: Style.cornerRadius
        color: collapseTap.pressed ? Style.pressedFillFor(row.foreground, Commons.Color.accent) : "transparent"
      }

      Text {
        id: collapseTitle
        anchors.left: parent.left
        anchors.leftMargin: Style.spacing.md
        anchors.right: parent.right
        anchors.rightMargin: Style.spacing.sm
        anchors.verticalCenter: parent.verticalCenter
        textFormat: Text.PlainText
        text: "󰅃  " + row.groupLabel + " · " + row.groupCount
        color: Commons.Color.accent
        font.family: Style.font.family
        font.pixelSize: Readable.px(Style.font.caption)
        font.bold: true
        elide: Text.ElideRight
      }

      TapHandler {
        id: collapseTap
        enabled: row.isGroupHeader
        gesturePolicy: TapHandler.ReleaseWithinBounds
        onTapped: {
          if (row.host && typeof row.host.toggleNotificationGroup === "function")
            row.host.toggleNotificationGroup(row.groupKey)
        }
      }

      HoverHandler {
        enabled: row.isGroupHeader
        cursorShape: Qt.PointingHandCursor
      }
    }

    ActionChip {
      id: headerClear
      objectName: "groupClear"
      foreground: row.foreground
      anchors.right: parent.right
      anchors.verticalCenter: parent.verticalCenter
      label: "Clear"
      onTapped: {
        if (row.host && typeof row.host.forgetNotificationGroup === "function")
          row.host.forgetNotificationGroup(row.groupKey, row.groupIds, row.groupFiles)
      }
    }
  }

  // ---------- Notification card (single, collapsed stack lead, or expanded child)
  Item {
    id: card
    visible: !row.isGroupHeader
    x: row.inExpandedGroup ? Style.spacing.md : 0
    width: row.width - x
    height: row.naturalHeight
    transform: Translate { x: row.swipeOffset }
    opacity: 1 - 0.6 * Math.min(1, Math.abs(row.swipeOffset) / Math.max(1, row.width))

    Rectangle {
      anchors.fill: parent
      radius: Style.cornerRadius
      color: rowTap.pressed ? Style.pressedFillFor(row.foreground, Commons.Color.accent)
        : row.isCollapsedGroup ? Style.normalFillFor(row.foreground, Commons.Color.accent)
        : "transparent"
    }

    // Subtle link bar beside expanded group members.
    Rectangle {
      visible: row.inExpandedGroup
      anchors.left: parent.left
      anchors.top: parent.top
      anchors.bottom: parent.bottom
      anchors.topMargin: Style.spacing.sm
      anchors.bottomMargin: Style.spacing.sm
      width: Math.max(2, Style.space(2))
      radius: width / 2
      color: Util.alpha(Commons.Color.accent, 0.45)
    }

    Column {
      id: cardColumn
      anchors.left: parent.left
      anchors.right: parent.right
      anchors.top: parent.top
      anchors.topMargin: Style.spacing.md
      spacing: Style.spacing.sm

      // Body region: tapping here opens the notification (or expands a collapsed
      // stack without a tap action); buttons below have non-overlapping hits.
      Item {
        id: bodyArea
        width: parent.width
        implicitHeight: Math.max(rowGlyph.implicitHeight, rowText.implicitHeight)
        height: implicitHeight

        Text {
          id: rowGlyph
          anchors.left: parent.left
          anchors.leftMargin: Style.spacing.md
          anchors.top: parent.top
          width: Style.font.iconLarge
          horizontalAlignment: Text.AlignHCenter
          textFormat: Text.PlainText
          text: (row.entry && row.entry.glyph) || "󰂚"
          color: row.entry && row.entry.urgency === 2 ? Commons.Color.urgent : row.foreground
          font.family: Style.font.family
          font.pixelSize: Style.font.iconLarge
        }

        Column {
          id: rowText
          anchors.left: rowGlyph.right
          anchors.leftMargin: Style.spacing.lg
          anchors.right: parent.right
          anchors.rightMargin: Style.spacing.md
          anchors.top: parent.top
          spacing: Style.spacing.xxs

          Text {
            width: parent.width
            textFormat: Text.PlainText
            text: [row.entry ? row.entry.app : "", NotificationsModel.ago(row.entry ? row.entry.timestamp : 0, row.host ? row.host.nowMs : Date.now())]
              .filter(function(part) { return !!part }).join(" · ")
            color: Qt.darker(row.foreground, 1.4)
            font.family: Style.font.family
            font.pixelSize: Readable.px(Style.font.caption)
            elide: Text.ElideRight
          }

          Text {
            visible: text !== ""
            width: parent.width
            textFormat: Text.PlainText
            text: (row.entry && row.entry.summary) || ""
            color: row.foreground
            font.family: Style.font.family
            font.pixelSize: Style.font.body
            font.bold: true
            elide: Text.ElideRight
          }

          Text {
            visible: text !== ""
            width: parent.width
            textFormat: Text.PlainText
            text: (row.entry && row.entry.body) || ""
            color: row.foreground
            font.family: Style.font.family
            font.pixelSize: Style.font.body
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
          }
        }

        // A tap, not a drag: the tap is cancelled once the finger moves past the
        // threshold, and the swipe or the list's scroll takes over.
        TapHandler {
          id: rowTap
          enabled: (row.actionable || row.isCollapsedGroup) && !row.dismissing && !row.replyOpen
          gesturePolicy: TapHandler.DragThreshold
          onTapped: {
            if (!row.host) return
            if (row.actionable) row.host.openNotification(row.entry)
            else if (row.isCollapsedGroup && typeof row.host.toggleNotificationGroup === "function")
              row.host.toggleNotificationGroup(row.groupKey)
          }
        }

        HoverHandler {
          enabled: row.actionable || row.isCollapsedGroup
          cursorShape: Qt.PointingHandCursor
        }
      }

      // Action buttons, reply trigger, and collapsed group expand/clear controls.
      Flow {
        id: footerFlow
        visible: row.hasFooter
        x: Style.spacing.md + Style.font.iconLarge + Style.spacing.lg
        width: Math.max(0, parent.width - x - Style.spacing.md)
        spacing: Style.spacing.sm

        ActionChip {
          objectName: "groupExpand"
          foreground: row.foreground
          visible: row.isCollapsedGroup
          label: row.extraLabel + " 󰅀"
          primary: true
          onTapped: {
            if (row.host && typeof row.host.toggleNotificationGroup === "function")
              row.host.toggleNotificationGroup(row.groupKey)
          }
        }

        ActionChip {
          objectName: "groupClear"
          foreground: row.foreground
          visible: row.isCollapsedGroup
          label: "Clear"
          onTapped: {
            if (row.host && typeof row.host.forgetNotificationGroup === "function")
              row.host.forgetNotificationGroup(row.groupKey, row.groupIds, row.groupFiles)
          }
        }

        Repeater {
          model: row.actions.length
          delegate: ActionChip {
            id: actionChip
            required property int index
            readonly property var actionItem: row.actions[index] || null
            objectName: "notificationAction"
            foreground: row.foreground
            visible: !!actionChip.actionItem
            label: actionChip.actionItem ? actionChip.actionItem.label : ""
            onTapped: {
              if (row.host && actionChip.actionItem && typeof row.host.invokeNotificationAction === "function")
                row.host.invokeNotificationAction(row.entry, actionChip.actionItem)
            }
          }
        }

        ActionChip {
          objectName: "notificationReply"
          foreground: row.foreground
          visible: row.canInlineReply && !row.replyOpen
          label: "Reply"
          primary: true
          onTapped: row.openReply()
        }
      }

      // Inline reply input (live notifications supporting inline-reply only).
      Column {
        id: replyBox
        visible: row.replyOpen
        x: Style.spacing.md + Style.font.iconLarge + Style.spacing.lg
        width: Math.max(0, parent.width - x - Style.spacing.md)
        spacing: Style.spacing.sm

        TextField {
          id: replyField
          objectName: "replyField"
          width: parent.width
          height: Math.max(44, Style.space(44))
          verticalAlignment: TextInput.AlignVCenter
          foreground: row.foreground
          placeholderText: row.replyPlaceholder
          font.family: Style.font.family
          font.pixelSize: Style.font.body
          maximumLength: 4096
          onActiveFocusChanged: row.notifyReplyFocus(activeFocus)
          onAccepted: row.submitReply()
          Keys.onEscapePressed: row.cancelReply()
        }

        Row {
          spacing: Style.spacing.sm

          ActionChip {
            objectName: "replySend"
            foreground: row.foreground
            label: "Send"
            primary: true
            enabled: replyField.text.trim().length > 0
            onTapped: row.submitReply()
          }

          ActionChip {
            objectName: "replyCancel"
            foreground: row.foreground
            label: "Cancel"
            onTapped: row.cancelReply()
          }
        }
      }
    }
  }

  // Sideways only: a vertical drag is left to the list, which scrolls.
  DragHandler {
    id: swipeHandler
    target: null
    yAxis.enabled: false
    dragThreshold: Style.space(12)
    enabled: row.swipeEnabled && !row.dismissing && !row.isGroupHeader && !row.replyOpen
    onActiveChanged: {
      if (active) {
        swipeAnimation.stop()
        row.swipeVelocity = 0
      } else {
        row.finishSwipe()
      }
    }
    onActiveTranslationChanged: {
      if (!active) return
      row.swipeOffset = activeTranslation.x
      row.swipeVelocity = centroid.velocity.x
    }
  }

  SequentialAnimation {
    id: swipeAnimation
    property real to: 0
    property bool dismiss: false
    NumberAnimation {
      target: row
      property: "swipeOffset"
      to: swipeAnimation.to
      duration: swipeAnimation.dismiss ? 140 : 200
      easing.type: swipeAnimation.dismiss ? Easing.InQuad : Easing.OutBack
    }
    ScriptAction {
      script: if (swipeAnimation.dismiss) foldAnimation.start()
    }
  }

  // The gap closes, then the host takes the entry out of the list and forgets
  // the notification (or the collapsed stack).
  SequentialAnimation {
    id: foldAnimation
    NumberAnimation {
      target: row
      property: "fold"
      to: 0
      duration: 160
      easing.type: Easing.OutCubic
    }
    ScriptAction {
      script: {
        if (!row.host) return
        if (row.isCollapsedGroup && typeof row.host.forgetNotificationGroup === "function")
          row.host.forgetNotificationGroup(row.groupKey, row.groupIds, row.groupFiles)
        else
          row.host.forgetNotification(row.entry)
      }
    }
  }

  component ActionChip: BorderSurface {
    id: chip
    property string label: ""
    property bool primary: false
    property bool danger: false
    property color foreground: Commons.Color.popups.text
    signal tapped()

    implicitWidth: Math.max(44, chipText.implicitWidth + Style.spacing.lg * 2)
    implicitHeight: Math.max(44, Style.space(44))
    radius: Style.cornerRadius
    opacity: enabled ? 1 : 0.45
    color: chipTap.pressed ? Style.pressedFillFor(chip.foreground, Commons.Color.accent)
      : primary ? Util.alpha(Commons.Color.accent, Style.selectedFillAlpha)
      : Style.normalFillFor(chip.foreground, Commons.Color.accent)
    borderSpec: Border.controlSpec(primary ? "selected" : "normal", chip.foreground, Commons.Color.accent)

    Text {
      id: chipText
      anchors.centerIn: parent
      textFormat: Text.PlainText
      text: chip.label
      color: chip.danger ? Commons.Color.urgent : chip.primary ? Commons.Color.accent : chip.foreground
      font.family: Style.font.family
      font.pixelSize: Readable.px(Style.font.caption)
      font.bold: chip.primary
    }

    TapHandler {
      id: chipTap
      enabled: chip.enabled
      gesturePolicy: TapHandler.ReleaseWithinBounds
      onTapped: chip.tapped()
    }

    HoverHandler {
      enabled: chip.enabled
      cursorShape: Qt.PointingHandCursor
    }
  }
}
