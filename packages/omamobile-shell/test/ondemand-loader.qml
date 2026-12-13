// SPDX-License-Identifier: MIT
// Lifecycle tests for plugins/omamobile.quicksettings/OnDemandLoader.qml.
import QtQuick
import QtTest
import "quicksettings"

Item {
  id: root
  width: 200
  height: 200

  property int created: 0
  property int destroyed: 0
  property bool busyFlag: false

  Component {
    id: panelComponent
    Item {
      property bool opened: false
      function open() { opened = true }
      function close() { opened = false }
      Component.onCompleted: root.created++
      Component.onDestruction: root.destroyed++
    }
  }

  OnDemandLoader {
    id: defaultLoader
    sourceComponent: panelComponent
  }

  OnDemandLoader {
    id: loader
    graceMs: 120
    keepAlive: root.busyFlag
    sourceComponent: panelComponent
  }

  TestCase {
    id: test
    name: "OnDemandLoader"
    when: windowShown

    function init() {
      root.busyFlag = false
      loader.release()
      loader.active = false
      defaultLoader.release()
      defaultLoader.active = false
      wait(20)
      root.created = 0
      root.destroyed = 0
    }

    function test_defaults_lazy_with_1500ms_grace() {
      compare(defaultLoader.active, false)
      compare(defaultLoader.item, null)
      compare(defaultLoader.graceMs, 1500)
      compare(root.created, 0)
    }

    function test_lazy_load_reuses_within_grace_and_unloads_after() {
      compare(loader.active, false)
      compare(loader.item, null)
      compare(root.created, 0)

      // First request instantiates synchronously and returns the live item.
      var first = loader.load()
      verify(first !== null)
      compare(loader.active, true)
      compare(loader.item, first)
      compare(root.created, 1)
      compare(root.destroyed, 0)
      first.open()
      compare(first.opened, true)

      // Release starts grace timer; reopening before grace reuses the instance.
      first.close()
      loader.release()
      wait(40)
      compare(loader.active, true)
      var second = loader.load()
      compare(second, first)
      compare(root.created, 1)
      compare(root.destroyed, 0)

      // Release and let grace expire: unloads cleanly.
      loader.release()
      tryCompare(loader, "active", false, 600)
      compare(loader.item, null)
      tryCompare(root, "destroyed", 1, 300)

      // Next load constructs a fresh instance.
      var third = loader.load()
      verify(third !== null)
      compare(root.created, 2)
    }

    function test_keepAlive_blocks_unload_until_released() {
      root.busyFlag = true
      var panel = loader.load()
      verify(panel !== null)
      compare(root.created, 1)

      // Released while busy: stays loaded well past graceMs.
      loader.release()
      wait(250)
      compare(loader.active, true)
      compare(loader.item, panel)
      compare(root.destroyed, 0)

      // Once async work finishes (keepAlive -> false), unloads after grace.
      root.busyFlag = false
      tryCompare(loader, "active", false, 600)
      compare(loader.item, null)
      tryCompare(root, "destroyed", 1, 300)
    }

    function test_declarative_requested_property() {
      compare(loader.active, false)
      loader.requested = true
      compare(loader.active, true)
      verify(loader.item !== null)
      compare(root.created, 1)

      loader.requested = false
      tryCompare(loader, "active", false, 600)
      tryCompare(root, "destroyed", 1, 300)
    }
  }
}
