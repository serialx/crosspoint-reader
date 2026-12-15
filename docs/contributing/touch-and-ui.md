# Touch and UI Development

CrossPoint runs on touch devices (Seeed Sticky, M5Paper, M5Stack PaperMono, LilyGo T5, Xteink X4 Pro) alongside the button-only Xteink X3/X4. Every screen must work with both input styles.

New screens use the [Rust UI runtime](rust-ui.md). Rust owns state, layout and input policy; the Rust application owns navigation. Legacy `RustActivityAdapter` facades retain resource bindings and publication for their screens. Home, the keyboard, Wi-Fi selection, the EPUB session and its Menu, Chapters, Percent, QR, Bookmarks, Clippings, clipping selection, dictionary lookup/Definition and Footnote children have direct Rust owners; the session also owns Toolbar. Use the existing family host when it fits the screen. Rust-owned screens paint through the direct Rust scene entry; native-origin screens enter the same renderer through `xp_ui_render`. FreeInkUI still supplies shared resource painters and supports remaining C++ surfaces.

## Picking the right host

| Your screen is... | Use | In-tree reference |
|---|---|---|
| A settings list | `SettingsUiActivity` | [`LanguageSelectActivity`](../../src/activities/settings/LanguageSelectActivity.cpp) |
| A file or library list | `RustActivityAdapter` with the shared Rust list and Home resources | [`FileBrowserActivity`](../../src/activities/home/FileBrowserActivity.cpp), [`LibraryListActivity`](../../src/activities/library/LibraryListActivity.cpp) |
| Wi-Fi selection | Rust `StableOwner` adopted from an `Activity` shell | [`wifi_owner`](../../rust/crates/xp-ui/src/network/wifi_owner/mod.rs), [`WifiSelectionActivity`](../../src/activities/network/WifiSelectionActivity.cpp) |
| A download or update screen | `UpdateUiActivity` | [`OtaUpdateActivity`](../../src/activities/settings/OtaUpdateActivity.cpp) |
| A modal picker inside an existing C++ facade | `OptionPopup` | [`SettingsActivity`](../../src/activities/settings/SettingsActivity.cpp) |
| A separate Yes/No activity | `ConfirmationActivity` | [`FontDownloadActivity`](../../src/activities/settings/FontDownloadActivity.cpp) |

Layout and input must use the same published geometry. The Rust runtime guide describes the model lock, resource lifetime, scene rejection and publication contracts.

## Remaining C++ hosting stack

The following describes the remaining C++ hosts. For new screens, use the Rust hosts above. The reader Percent dialog is owned by [`children/percent.rs`](../../rust/crates/xp-ffi/src/app/epub/children/percent.rs); its narrow interval view shares the Rust utility widget formulas and publishes its own input geometry. See the [reader child ownership map](rust-ui.md#reader-child-ownership).

`UiAppHost` ([src/components/UiAppHost.h](../../src/components/UiAppHost.h)) owns what every FUI screen shares: the font-bound render target, the `FreeInkApp`, and the `uiReady` handshake that lets the loop task route touch snapshots against the interaction table the render task rebuilds. Never re-implement that handshake; it is a cross-task protocol and lives in exactly one place.

The C++ list base classes (`UiListActivity`, `UiTabListActivity`) have been deleted; lists and tabbed lists use `RustActivityAdapter` with the shared Rust list scenes. See [the Rust UI guide](rust-ui.md).

### Rules that apply to every FUI screen

- Register actions with `app.on(...)` in `onEnter` (after `resetUi()` for direct `UiAppHost` users). Handlers receive a `void* user` you cast back to the activity.
- Handlers that leave the current screen call `app.clearTapFlash()` first.
- Theme tokens are shared and bound by `resetUi()`; never call `app.setTheme` yourself. Metrics flow from the active UITheme through [`UIThemeTokens.h`](../../src/components/UIThemeTokens.h), including the per-board bezel insets that keep scrollbars visible.
- `TextStyle.maxLines` defaults to 1 and truncates with an ellipsis. Set `maxLines` explicitly on any dialog headline or message that can wrap.
- Keep steady-state repaint allocation-free. A local `std::vector` in `buildScreen()` allocates and frees on every repaint even with `reserve()`. For bounded lists, reuse activity-owned row storage, reserved or fixed-size when data loads. Keep the backing storage alive for rendering; do not retain FUI `props` across renders.

### Component inventory

All under `freeink-sdk/libs/ui/FreeInkUI/include/components/`:

| Category | Components |
|---|---|
| Controls | `button`, `checkbox`, `slider`, `progress-bar`, `header` |
| Lists | `list` (virtualized), `table`, `dropdown`, `radio-group`, `setting-row`, `toggle-row`, `stepper-row` |
| Keyboard | `keyboard` (Latin, Cyrillic and Hebrew layouts), `key-grid` |
| Overlays | `popup`, `option-dialog`, `context-menu`, `message-panel`, `toast` |
| Bars | `status-bar`, `tab-bar`, `reader-chrome`, `battery-indicator`, `gesture-bar`, `tap-zones` |
| Media | `book-card`, `cover-grid`, `cover-carousel`, `metric-card` |
| Text | `text-field`, `text-area` |

### Keyboard ownership and launch compatibility

`KeyboardEntryActivity` derives from `Activity` and supplies constructor
compatibility and physical services to one Rust `StableOwner`. Rust owns editing,
input, scene storage, publication and the moved text/cancel result. The native
facade retains its static text semaphore and SDK/font drawing bindings. Its raw
`fui::Frame` has no interactions and only paints one SDK key; it does not own the
keyboard scene or input geometry.

The eleven native constructor sites in these seven files still launch through
`Activity::startActivityForResult`. `ActivityManager::pushActivity` adopts the
facade into the Rust keyboard owner without pushing an extra child.

| Caller | Constructor sites | Use |
|---|---|---|
| [FileBrowserActivity](../../src/activities/home/FileBrowserActivity.cpp) | 376 | Rename |
| [LibraryListActivity](../../src/activities/library/LibraryListActivity.cpp) | 350 | Search |
| [KOReaderSettingsActivity](../../src/activities/settings/KOReaderSettingsActivity.cpp) | 114 | Settings fields |
| [CatalogActivity](../../src/activities/CatalogActivity.cpp) | 73 | Online catalog search |
| [OpdsBookBrowserActivity](../../src/activities/browser/OpdsBookBrowserActivity.cpp) | 618 | LCP passphrase |
| [OpdsSettingsActivity](../../src/activities/settings/OpdsSettingsActivity.cpp) | 102, 116, 129, 142, 160 | Server settings fields |
| [OpdsServerListActivity](../../src/activities/settings/OpdsServerListActivity.cpp) | 130 | Download folder |

Bookmarks is the first production Rust parent of the keyboard. Its outlined
rename action passes a borrowed descriptor through `Legacy.create(Keyboard)`,
then uses the existing Rust keyboard creation and push path. The native create
call copies title and initial text before returning; it retains no descriptor
pointer. The outlined result receiver moves the keyboard text block directly
into final bookmark name storage after destruction, publication and unlock.
See the [Rust UI guide](rust-ui.md) and
[keyboard witnesses](../../test/keyboard_oracle/README.md).

---

## Global gestures: do not reimplement these

Three gestures are handled once, for every screen. Activities must not add their own edge-swipe handling:

| Gesture | Trigger | Where it is handled |
|---|---|---|
| Back | Right-swipe starting in the left 25% of the screen | Folded into `Button::Back`, so the existing `wasPressed(Button::Back)` in your activity already fires |
| Home | Up-swipe starting in the bottom 14% | Rust app dispatch through `ActivityManager::loop()`; returns to Home (activities can override via `handleHomeGesture()`) |
| Menu | Down-swipe starting in the top 14% | Activities that have a menu check `wasMenuGesture()` themselves (the reader does this) |

Because the back gesture arrives as `Button::Back`, most button-era activities gain back-swipe support with zero changes.

---

## Legacy bridge helpers (do not use in new code)

`MappedInputManager` still exposes raw touch accessors. The shared input adapters consume them internally (via `touchSnapshotFrom` in [`UiAppHelpers.h`](../../src/components/UiAppHelpers.h)); activities should not.

| Helper | Status |
|---|---|
| `wasScreenTapped` / `wasScreenTouchDown` / `isScreenTouchHeld` | Consumed by the FUI snapshot builder. Direct use only where an existing surface owns the input frame |
| `rowTouch` | Legacy row band math; no current activity caller |
| `wasSwipe()` | Raw swipe direction, for behavior beyond the global gestures (reader page turns) |
| `hasTouch()` | Still fine anywhere: gate touch-only chrome (on-screen Cancel/OK pairs) on it |

The `wasListItemTapped` / `wasListItemTouchedDown` helpers from the button-era bridge have been removed; the current list families route input in Rust against published geometry. If you are porting a branch that still calls them, use the relevant Rust UI family host.

As with all input: never call the SDK `InputManager` or read GPIO directly. The HAL rule from the main guide applies to touch too.

---

## Building and testing on other devices

Select a checked-in environment from `platformio.ini` before creating a local
profile. CrossPoint's CI and release workflows currently cover:

| Device | Development environment | MCU |
| --- | --- | --- |
| Xteink X3 / X4 | `default` | ESP32-C3 |
| Seeed reTerminal Sticky | `sticky` | ESP32-S3 |
| Xteink X4 Pro | `x4pro` | ESP32-S3 |
| Xteink X4 Classic | `x4c` | ESP32-S3 |
| M5Stack Paper Mono | `papermono` | ESP32-S3 |
| Metalio E-Ink 4 | `metalio_eink4` | ESP32-S3 |
| Onyx BOOX Picco | `picco` | ESP32-S3 |
| Waveshare ESP32-S3-ePaper-3.97 | `ws397` | ESP32-S3 |

Build with `pio run -e <environment>`. X3 and X4 share a binary with runtime
board selection; different MCU families require separate binaries. Check the
current workflow matrices before claiming build coverage or published assets.

The [FreeInk SDK profiles](../../freeink-sdk/libs/hardware/BoardConfig/include/BoardConfig.h)
cover additional hardware. An SDK profile does not by itself establish
CrossPoint release support or hardware verification. The M5Paper v1.1 and
LilyGo T5 S3 examples below are local profiles outside the current CI matrix.

Put those profiles in **`platformio.local.ini`**, a gitignored file merged over
`platformio.ini` (see `extra_configs`). Personal ports and debug flags belong
there too. If overriding `build_flags`, preserve the selected environment's
device and capability flags as well as `${base.build_flags}`; a local value
replaces its whole flag list. Follow [getting started](./getting-started.md)
for the pinned pioarduino setup.

Both envs below extend the repo's `[base]`, so they build against the `freeink-sdk` submodule with all the normal deps and scripts.

### M5Paper v1.1 (classic ESP32, IT8951 panel)

```ini
[env:m5paper_v11]
extends = base
board = esp32dev
board_build.mcu = esp32
board_build.flash_mode = qio
; CP2104 UART bridge: 921600 drops out on macOS after the stub baud switch
upload_speed = 460800
build_unflags =
  ${base.build_unflags}
  ; classic ESP32 has UART serial, not USB CDC; Logging.h keys off these
  -DARDUINO_USB_MODE=1
  -DARDUINO_USB_CDC_ON_BOOT=1
build_flags =
  ${base.build_flags}
  -DFREEINK_DEVICE_M5PAPER=1
  ; the 63KB 540x960 framebuffer lives in PSRAM (FREEINK_FB_PSRAM auto-on)
  -DBOARD_HAS_PSRAM
  -DCROSSPOINT_VERSION=\"${crosspoint.version}-m5paper\"
  -DENABLE_SERIAL_LOG
  -DLOG_LEVEL=2
  ; touch-first device: hide front-button hint labels
  -DCROSSPOINT_SHOW_BUTTON_HINTS=0
  ; archive-scan-order workaround: without these a full relink drops Wire's i2c symbols
  -Wl,-u,i2cInit
  -Wl,-u,i2cSlaveInit
```

### LilyGo T5 S3 (ESP32-S3, controller-less panel via LovyanGFX)

```ini
[env:lilygo_t5s3]
extends = base
board = esp32-s3-devkitc1-n16r8
board_build.mcu = esp32s3
build_flags =
  ${base.build_flags}
  -DFREEINK_DEVICE_LILYGO=1
  ; board injects the parallel-bus pins + PMIC power hooks (BoardT5S3)
  -DFREEINK_LGFX_EPD_CONFIG=lilygoT5S3LgfxConfig
  -DCROSSPOINT_VERSION=\"${crosspoint.version}-lilygo\"
  -DENABLE_SERIAL_LOG
  -DLOG_LEVEL=2
  -DCROSSPOINT_SHOW_BUTTON_HINTS=0
lib_deps =
  ${base.lib_deps}
  ; LgfxEpdConfig for the T5 S3 (pins, PCA9535/TPS65185 power sequence)
  BoardT5S3=symlink://freeink-sdk/libs/hardware/BoardT5S3
  ; LovyanGFX Panel_EPD drives the controller-less ED047TC1 panel
  m5stack/M5GFX @ 0.2.20
```

Then `pio run -e m5paper_v11 -t upload` (or `-e lilygo_t5s3`). Gotchas worth knowing:

- **Flash mode matters.** The M5Paper is `qio`; the X4-family standalone envs need `dio`. A wrong flash-mode header boots into a `partition 0 invalid magic number 0xffff` loop even though esptool verified the write.
- **Device flags select board profiles.** The local examples use one `FREEINK_DEVICE_*` flag; the C3 X3/X4 profile deliberately enables both. See `freeink-sdk/platformio.sample.ini` for SDK reference environments and `BoardConfig` for capability defaults.
- **Serial logs:** `[base]` does not enable logging; without `-DENABLE_SERIAL_LOG` a non-default env prints nothing.
- No touch hardware on your desk? The X4 build still exercises the same code paths through buttons; touch-specific behavior (tap zones, gestures) needs a real device.
