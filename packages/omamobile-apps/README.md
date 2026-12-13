# omamobile-apps

A meta package: the apps a phone needs that desktop Omarchy doesn't ship.
`omamobile-shell` depends on it, so every Omamobile install gets them.

| App | Package | Status |
| --- | --- | --- |
| Maps and location | `gnome-maps`, `geoclue` | default: the GPS reaches GeoClue through `omamobile-gnss` |
| NFC tags | `neard` | default: tapping a tag with a web link opens it (`omamobile-nfc-open` in `omamobile-shell`) |
| Camera | `omacam` | default: "Camera", Omamobile's own camera app, on libcamera directly: all four cameras, one zoom control across the lenses, full-resolution photos ([CAMERA-APP-PLAN](../../docs/CAMERA-APP-PLAN.md), `packages/omacam`) |
| Images | `loupe` | default: "Image Viewer", GNOME Loupe, opens images (`/etc/xdg/mimeapps.list`, read before Omarchy's list, with imv as the fallback): it fits each image to the screen and takes touch, pinch and double-tap to zoom and a swipe to the next image in the folder. Omarchy's imv reads no touchscreen input; it stays installed, and `omamobile-setup-user` hides its duplicate "Image Viewer" entry once, while Loupe is installed. If Loupe is removed later, imv opens images again but its entry stays hidden: delete the `NoDisplay=true` line from `~/.local/share/applications/imv.desktop` to show it in the drawer again (setup-user won't hide it a second time) |
| Cameras for other apps | `pipewire-libcamera` | default: browsers and video calls reach the cameras through the camera portal and PipeWire (CAMERA-PLAN CAM5.4) |
| Second camera app | `snapshot` | optional: GNOME Snapshot, for video until omacam records it. Its launcher is named "Snapshot" (a pacman hook writes an override in `/usr/local/share/applications`), so the app grid shows one "Camera" |
| Phone and Contacts | `omaphone` (pulls in `omatel-agent`) | default since 0.2.1: "Phone" (dialpad, call log, favorites, the in-call screen) and "Contacts" ([TELEPHONY-APPS-PLAN](../../docs/TELEPHONY-APPS-PLAN.md) T6, `packages/omaphone`). Without a modem it keeps contacts and the call log; a call is refused with "No modem is available" |
| Messages | `omamessages` (pulls in `omatel-agent`) | default since 0.2.1: SMS conversations (T7, `packages/omamessages`). Without a modem it keeps conversations and drafts; a sent message is marked "Not sent", with retry |
| The modem | `omamobile-mmd` (with `omamobile-modem-sit`) | optional, and only for the Pixel 7 Pro: calls, SMS and data come with the modem in a later release (MODEM-PLAN M4). When it ships it goes in the device's image (`ROOTFS_PACKAGES`), never in this package's `depends` |
| Other phone apps | `gnome-calls`, `chatty` | optional: clients of the same ModemManager API |

An app moves from `optdepends` to `depends` when the hardware behind it
works on the reference device, or when it is useful without that hardware
and shows clearly what is missing (Phone and Messages).

## Firefox phone defaults

Desktop Firefox enforces a ~450 px toolbar minimum width (clipping horizontally
on 360–414 px phone displays), keeps spare content processes and preloaded new
tabs in RAM, prefetches DNS/links, and writes `sessionstore` every 15 s.

This package installs two non-conflicting AutoConfig drop-ins under
`/usr/lib/firefox/` (without touching Arch's `channel-prefs.js`, `vendor.js`,
or `distribution/policies.json`):

- `/usr/lib/firefox/defaults/pref/omamobile-autoconfig.js` — points Firefox
  AutoConfig at `omamobile.cfg` with `general.config.obscure_value = 0` and
  `general.config.sandbox_enabled = false` (required for `nsIStyleSheetService`).
- `/usr/lib/firefox/omamobile.cfg` — registers a chrome-scoped `USER_SHEET`
  setting `min-width: 0 !important;` on `#navigator-toolbox`, `#nav-bar`,
  `#TabsToolbar`, `#urlbar-container`, and `#urlbar`, and sets mobile defaults
  with `defaultPref()` (never `lockPref`, so any preference can be overridden
  in `about:config`):
  - low-memory tab unloading (`browser.tabs.unloadOnLowMemory = true`,
    `browser.tabs.min_inactive_duration_before_unload = 60000`)
  - no spare content process or new-tab preload
    (`dom.ipc.processPrelaunch.enabled = false`,
    `browser.newtab.preload = false`)
  - no speculative DNS/link prefetch or predictor wakeups
    (`network.dns.disablePrefetch = true`, `network.predictor.enabled = false`,
    `network.prefetch-next = false`)
  - 60 s sessionstore write interval (`browser.sessionstore.interval = 60000`)
  - Wayland GTK kinetic touch scrolling
    (`apz.gtk.kinetic_scroll.enabled = true`)
