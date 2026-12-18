// SPDX-License-Identifier: MIT
import QtQuick
import QtQuick.Layouts
import "."
ColumnLayout {
    id: page
    spacing: 14
    property string left: ""
    property string right: ""
    property var choices: ["none", "back", "forward"]
    property string status: qsTr("Reading the gesture settings...")
    property bool busy: true
    property int reqId: -1
    readonly property var labels: ({ none: qsTr("Off"), back: qsTr("Back"), forward: qsTr("Forward") })

    function apply(r) {
        busy = false
        if (r.error) { status = r.error; return }
        if (r.left === undefined || r.right === undefined) { status = qsTr("The gestures backend gave no values."); return }
        left = r.left; right = r.right
        if (r.actions && r.actions.length) choices = r.actions
        status = qsTr("A short swipe inward from a screen edge runs its action. Set an edge to Off to ignore it.")
    }
    Connections { target: actions; function onFinished(tool, r, id) { if (tool === "gestures" && id === page.reqId) page.apply(r) } }
    Component.onCompleted: reqId = actions.run("gestures", ["get"])

    SettingsLabel { text: qsTr("Left edge"); font.weight: Font.DemiBold; color: backend.foreground; Layout.fillWidth: true }
    Flow {
        Layout.fillWidth: true; spacing: 8
        Repeater {
            model: page.choices
            delegate: SettingsButton {
                required property string modelData
                text: page.labels[modelData] || modelData
                highlighted: page.left === modelData; enabled: !page.busy
                onClicked: { page.busy = true; page.reqId = actions.run("gestures", ["set", "left", modelData]) }
            }
        }
    }
    SettingsLabel { text: qsTr("Right edge"); font.weight: Font.DemiBold; color: backend.foreground; Layout.fillWidth: true; Layout.topMargin: 8 }
    Flow {
        Layout.fillWidth: true; spacing: 8
        Repeater {
            model: page.choices
            delegate: SettingsButton {
                required property string modelData
                text: page.labels[modelData] || modelData
                highlighted: page.right === modelData; enabled: !page.busy
                onClicked: { page.busy = true; page.reqId = actions.run("gestures", ["set", "right", modelData]) }
            }
        }
    }
    SettingsLabel { text: page.status; color: backend.muted; font.pixelSize: SettingsStyle.fontPx(13); wrapMode: Text.Wrap; Layout.fillWidth: true }
    Item { Layout.fillHeight: true }
}
