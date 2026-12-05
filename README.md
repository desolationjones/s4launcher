# S-4 Launcher

An unofficial boot menu, app manager and set of utilities for the Torso S-4. Not made or supported by Torso
Electronics: it changes how the S-4 starts (reversibly: Options › Restore factory boot), so use it at your own risk.

A boot menu for the Torso S-4. At power-on it lists the installed apps, starting with the stock S-4 app. The
default app loads after a timeout. It installs, updates and removes apps from USB drives. It can be bundled with
any set of apps and installed blind from a USB drive on a fresh S-4, without Wi-Fi.

The package format is described in [docs/app-format.md](docs/app-format.md).

## Controls

| | Button | MOD held |
|---|---|---|
| TRIANGLE | Up | Scan (rescan USB drives) |
| SQUARE | Down | Set default (pins the app under S-4 (factory)) |
| HEXAGON | Load (Install for apps on USB) | Remove (offers to remove libraries no other app needs) |
| CIRCLE | Options | Rearrange, held: the highlight turns hollow; move the app with SELECT or TRIANGLE / SQUARE, release CIRCLE to drop |

Turning SELECT moves through the list, and pressing it loads the highlighted app. Any input stops the countdown.
Apps on a USB drive that aren't installed appear below an **Install from USB** header. An installed app with a newer
version on USB gets a green dot. Loading that app first asks whether to update. Without an answer it loads the
installed version after 5 s.

USB keyboard: arrows, Enter and Esc work. F1–F4 are the shape buttons, and Shift+F1–F4 act as MOD + shape.

**Options:** default timeout (3 / 5 / 10 s / never), fast boot (load the default app without the menu; hold CIRCLE
at power-on to get the menu), app server address (stored, not used yet), installed libraries (unused ones can be
removed), boot services added by apps, updating the Launcher from a newer copy on USB, the log, and Restore
factory boot.

Holding CTRL at power-on still skips everything (factory behaviour).

## Bundled apps

| App | |
|---|---|
| S-4 (factory) | The stock app (`S4-service`), built in and can't be removed |
| Wireless Setup | Scans for networks and joins one using the on-screen keyboard or a USB keyboard. It can also add hidden networks and forget saved ones (MOD + HEX). Networks are stored in `/persistent/wpa_supplicant.conf` through `apps/wifi-setup/wifi.sh` |
| Audio Routing | Chooses which S-4 signal feeds each of the 10 USB audio outputs (and where the 10 USB inputs go), with presets: "Tracks first" puts tracks 1-4 on USB 1-8 and the main mix on 9-10. A boot service keeps the routing in place whenever the S-4 app or JACK restarts. Also has an optional USB audio click fix (xHCI host mode) for USB interfaces plugged into the S-4. See below |
| Hotkeys | Button chords (for example PROJECT + CONFIG + PERFORM = back to the Launcher) that switch apps or run app actions, also inside the S-4 app. See below |
| Terminal | A root shell (`/bin/sh -l`) on screen, typed on a USB keyboard. Turning SELECT scrolls back. Hold CIRCLE for 1 s or type `exit` to quit. VT102 emulation with colours, enough for `vi` and `top` |

## Separate apps

Not bundled with the Launcher; built with `tools/make-app.sh ID` (into `dist/apps/ID/`) and installed from the `apps/`
folder of a USB drive (**Install from USB** in the menu).

| App | |
|---|---|
| MIDI Routing | Bluetooth (BLE) MIDI devices such as the OP-1 Field played into the S-4 app, through its DIN or USB MIDI input. Needs Launcher 1.3.0. See below |

## Audio Routing

The table lives in `/opt/launcher/data/audio-routing/routing.conf`: `out N PORT` (USB out N to the computer is fed
by PORT only), `in N PORT` (USB in N goes to PORT only), `-` for silence. Channels without a line are left as the
S-4 app connects them, so a fresh install changes nothing.

`audio-routing-service` (started by `/etc/init.d/S29zaudio-routing`, after jackd) is a JACK client without audio ports,
so it adds no realtime load. It reacts to port and connection changes, puts the table back about 150 ms after the
S-4 app (re)connects, retries a connection that fails because a port has only just appeared (0.25 s, backing off to
5 s), waits for and reconnects to jackd, and backs off for 5 s if another program keeps undoing the table (more than
300 changes in 10 s; replugging an interface causes about 120). Log: `/tmp/audio-routing.log`, status:
`/tmp/audio-routing.status`.

The factory JACK graph (observed 2026-11-29): `mix:out_1/2` main L/R, `mix:out_3..10` tracks 1-4 L/R after the
mix, `trackN:out_1/2` each track before the mix; `usb-in` 1-8 feed `trackN:in_3/4`, 9-10 feed `mix:in_11/12`; the
codec's channels are swapped (`system:capture_2` / `playback_2` are the left jacks).

**Better interface audio** (on by default; `bridge factory` in `routing.conf` turns it off): the factory bridge
(`S4-jack-utils` → `alsa_in` / `alsa_out -c 10 -q 1`) uses zero-order-hold resampling (quality 1 in this build), so an
interface at another rate sounds crushed: with the OP-1 Field (44.1 kHz only) 8% of the samples were repeats, while
`arecord` straight from the device was clean. For external interfaces (any card except the S-4's `UAC2Gadget`), the
service waits until the factory bridge has run for 2 s (`mdev` runs `S4-jack-utils` once per PCM node, so usually
twice), then restarts both directions, output first, with `-q 2` (sinc), the device's channel count and rate per
direction (`-c`, `-r`) and `-p 512 -n 3`. The OP-1 Field's 8-channel mode is 8 in / 2 out at 44.1 kHz. Measured on
recordings of the OP-1's input: no repeated samples, no xruns, about 0.1 click events/s (the same as a direct
recording: transients in the music); JACK-sized `-p 256 -n 2` gave about 4 clicks/s from USB-side underruns, without
any JACK xruns. JACK DSP load goes from about 45% to 60% with 8 channels in. Confirmed by ear in both directions
(2026-11-29).

Four more things mattered, each found by recording the OP-1's input through the bridge and comparing it with a direct
`arecord` recording taken at the same time (`tools/jackpeak.cpp` records a JACK port; a click event is a jump in the
second difference over 30 times its median):
- **Start order:** `alsa_out` started while `alsa_in` runs left the input with about 13 clicks/s; output first is clean.
  `S4-jack-utils` starts input first. The service also restarts a pair whose input started before its output.
- **No polling of the sound card:** reading `/proc/asound/cardN/stream0` every second disturbed the stream; channel
  counts are read only when a bridge is replaced.
- **Clean launch:** bridges are started from a child with no inherited files or signal state (not `system()`).
- **The device's rate (`-r`):** without it `alsa_out` converted as if the OP-1 ran at 48 kHz (ratio 1.0 instead of
  0.919) and its drift correction sat about 260 frames off target, overfilling the device; with `-r 44100` it settles to
  0 within seconds. (`alsa_in` finds the rate itself.) The service uses 48 kHz if the device offers it, else its rate.

The S-4's own USB connection to a computer keeps the factory bridge. Turning the setting off restarts the factory
bridge. Code: `src/Bridge.cpp`.

**Keep S-4 sound cards first** (`usbmode.sh cards pin|unpin`): writes `/etc/modprobe.d/audio-routing.conf`
(`options snd-usb-audio index=-16,...`: a mask meaning "first free card from 4 up"), so USB audio interfaces always
come after the S-4's own cards (0 serial MIDI, 1 codec, 2-3 the USB audio and MIDI gadgets in gadget mode). A fixed
number does not work: in gadget mode card 3 is taken and the kernel then creates no card at all. Without it, an
interface plugged in at power-on can take card 0 and push the codec from card 1 to 2; `S29jackd` (hard-coded `hw:1`)
then fails and the S-4 app hangs waiting for JACK (seen 2026-11-29 with a miniDSP USBStreamer in xHCI mode). This
happens most reliably in xHCI mode, and in gadget mode the boot order has caused it sometimes too, which is why
interfaces were usually plugged in after the app started. The setting applies at once if no interface is in use,
otherwise after a restart. The click fix needs it, so turning the fix on also turns it on.

**USB audio click fix** (`usbmode.sh`, after a community write-up of the dwc2 / xHCI problem): sets `otg_mode=1` in place of
`dtoverlay=dwc2,dr_mode=otg` in `config.txt` on the booted boot slot (backup: `config.txt.audio-routing.bak`), so
an external USB audio interface is driven by the xHCI controller. While on, the S-4 is no USB device for a computer.
`/usr/bin/msd` is wrapped (original: `/usr/bin/msd.factory`), so choosing USB mass storage restarts the S-4 in gadget
mode for one session; after eject the boot service switches back to xHCI and restarts. It also turns on *Keep S-4
sound cards first*. Removing the app undoes all of it.

Tested: the `config.txt` edit round-trips byte for byte; switching on and off from the app and restarting from its
prompt work; interfaces (USBStreamer, OP-1 Field) run on xHCI. Whether xHCI removes clicks is still open: the
USBStreamer still clicked in xHCI mode with one cable and was much better with another cable in gadget/dwc2 host mode,
and those tests predate the bridge fixes above, which were a large part of the bad sound. Not tested: the mass-storage
round trip. In one test the xHCI controller stopped responding ("HC died", 2.6 s after "RT throttling activated")
while the bridge was being restarted over and over; rebinding the driver revived it without a reboot
(`echo fe9c0000.xhci > /sys/bus/platform/drivers/xhci-hcd/unbind`, then the same to `.../bind`).

**Routing slots** (MOD + CIRCLE › Slots, or the actions `load-slot-1..3`): `audio-routing-ctl save|load|show N` keeps the
routing table, the bridge setting, keep-cards-first and the USB port mode in `slotN.conf`. Loading applies the table
at once; if the slot changes the USB port mode it asks on screen (through `s4-overlay`): **Restart**, **Next start**
(the change waits in `config.txt` until the next restart) or **Cancel** (the default after 30 s).

## Overlays, prompts and the panel mirror

`lib/Overlay.h` defines `/dev/shm/s4-overlay`: an overlay image (the 920×592 canvas, premultiplied ARGB) and a mirror
of the front panel. Whichever program reads the panel publishes the raw SPI bytes on every read, hides "captured"
buttons from itself (they read as released) and applies "injected" presses. The overlay image goes on a spare DRM
plane above the app, from a background thread, so the app never redraws for it. If the overlay's owner dies, the
publisher drops its image and capture within a second.

- **s4ui apps** (Launcher, Wireless Setup, Terminal, Audio Routing, Hotkeys) do this in `Display` and `Panel`.
- **The S-4 app** gets it from `lib/libs4hook.so`, preloaded when `/opt/launcher/hook.enabled` exists (the Hotkeys app
  sets it; the Launcher's S-4 entry exports `LD_PRELOAD` for `S4-service`, and `S4` inherits it). The hook acts only
  in the process named `S4`: it wraps `ioctl` for the 6-byte SPI reads and learns the display from the first DRM page
  flip. No factory file is changed; without the flag the S-4 app runs as shipped. It logs to `/tmp/s4hook.log`.

`s4-overlay` (in `bin/`) is the command-line side:

```sh
s4-overlay toast "Routing: Tracks first" -s 2
s4-overlay prompt "Load slot 3?" -m "Needs a restart." -o ",Next start,Restart,Cancel" -t 30 -d Cancel   # prints the label
s4-overlay switcher                      # task switcher over the app in front
s4-overlay inject PROJECT+CONFIG 700     # press panel buttons (testing, automation)
s4-overlay status | clear
```

Prompts capture the four shape buttons and the select encoder (select press = HEXAGON), dim the app behind them, and
exit 3 if no app publishes the panel (nobody could answer). Toasts step aside for prompts and for newer toasts.

## Hotkeys

`hotkeysd` (boot service `S31hotkeys`) watches the panel mirror and runs an action when exactly a chord's buttons have
been held for 0.4 s (once per press). Chords are in `/opt/launcher/data/hotkeys/hotkeys.conf`, edited in the Hotkeys
app: `CHORD = launcher:home | launch:APPID | APPID:ACTIONID`, the last from an app's `action:` lines
(`docs/app-format.md`). Each hotkey shows a short "Hotkey: …" toast. The offered chords use buttons that only change
views in the S-4 app (PROJECT, CONFIG, PERFORM, the device buttons), so the worst side effect there is a page change.
Defaults: CONFIG + PERFORM = test message, PROJECT + CONFIG + PERFORM = task switcher, PROJECT + CONFIG + MATERIAL /
GRANULAR / FILTER = routing slots 1-3. While choosing an action the editor uses the whole row, and names that still
don't fit scroll.

**Task switcher** (`launcher:switcher`, `s4-overlay switcher`): a full-screen overlay over the app in front, which
keeps running underneath (the S-4 app keeps playing). It lists the apps (back to the app in front, the Launcher menu,
every other app) and every app action available now. Actions run at once; switching apps ends the app in front, after
a confirmation that says unsaved changes may be lost. While it's open it captures all buttons and the select encoder
(not the parameter encoders: hiding quadrature bits could look like turns to the app), and it closes after 60 s
without input. Going to the Launcher or another app always ends the app in front: two apps can't share the display
and panel. Hotkeys work wherever the panel is published: s4ui apps and the S-4
app with the hook.

`launcher-ctl home | launch ID` switches apps from anywhere: it sends the request to a running Launcher (SIGUSR1 +
`/var/run/launcher.request`, ending a foreground app), or stops a background app (the S-4 app) and starts the Launcher
(`launcher --launch ID`).

## MIDI Routing

```bash
tools/make-app.sh midi-routing     # dist/apps/midi-routing/; put it in apps/ on a USB drive
```

The S-4's Bluetooth radio is off at the factory (`dtoverlay=disable-bt` in `config.txt`). The **Bluetooth** row
(`btmode.sh set on|off`) comments that line out on the booted boot slot, marked `#midi-routing-off# ` so it can be
undone exactly (backup: `config.txt.midi-routing.bak`), and asks through `s4-overlay`: **Restart**, **Next start** or
**Cancel**. It only turns Bluetooth off again if this app turned it on; removing the app does that (`btmode.sh
restore`). With Bluetooth on, the Linux console moves to the other UART by itself and serial MIDI keeps working (the
DIN card is then called `SerialMIDI-1`).

`ble-midid` (boot service `S32midi-routing`, only when `hci0` exists) is a BLE MIDI central. The S-4 has no BlueZ or
D-Bus, so it talks to the kernel directly: the management socket (`HCI_CHANNEL_CONTROL`) to power the controller on
and scan, and an L2CAP socket on the ATT channel (CID 4) as a GATT client. It finds the BLE MIDI service
(`03B80E5A-…`) and its characteristic (`7772E5DB-…`), turns on notifications (retrying with encryption if the device
asks for it), decodes BLE MIDI packets and passes the messages on. Settings: `/opt/launcher/data/midi-routing/ble.conf`
(`enabled=1`, `target=auto|NAME|ADDRESS`); SIGHUP reloads it, SIGUSR1 reconnects. Status: `/tmp/ble-midi.status`;
BLE MIDI devices seen: `/tmp/ble-midi.devices`; log: `/tmp/ble-midi.log` (`BLE_DEBUG=1` logs every device seen).

The S-4 app reads only the raw MIDI device files of its DIN card (`/dev/snd/midiC0D0`) and the USB gadget
(`midiC3D0`); it ignores ALSA sequencer ports and extra (virmidi) cards. So `libs4midi.so` is preloaded into it (a
link in `/opt/launcher/hooks/`, see below) and splices the BLE messages into the reads of one of those files
(`data/midi-routing/s4-input`: `din`, `usb` or `off`; takes effect at once). The S-4 app reads its input in ALSA's
framed mode (32-byte frames with a timestamp, see `docs/platform-notes.md`), with blocking reads; the hook builds
frames, inserts messages only between the real stream's messages, repairs running status, and wakes a blocked read
when a BLE message arrives. It never holds its lock across a blocking call. Diagnostics: `/tmp/s4midi.log`.

Actions (Hotkeys, task switcher): BLE MIDI on / off, reconnect, show status, into the S-4 as DIN / as USB.

Limits: input only (the S-4's MIDI output doesn't go to BLE yet); one BLE device at a time; incoming MIDI isn't
filtered (the hook could do it: it sees every read of the MIDI inputs). Works only when the Launcher starts the S-4
app (it preloads the hook).

## On the S-4

| Path | |
|---|---|
| `/etc/init.d/S30s4` | Starts `launcher --boot` instead of `S4-service` (marked `LAUNCHER_INIT`). `stop` also stops the running app |
| `/opt/launcher/bin/launcher` | The menu (C++, DRM display, SPI panel, I²C LEDs) |
| `/opt/launcher/bin/launcher-pkg` | Package tool: `install PKG`, `remove ID [LIB...]`, `stop-current`, `list` |
| `/opt/launcher/bin/launcher-ctl`, `s4-overlay` | App switching; toasts, prompts and button injection |
| `/opt/launcher/lib/libs4hook.so`, `/opt/launcher/hook.enabled` | The S-4 app hook, and the flag that makes the S-4 entry preload it |
| `/opt/launcher/hooks/*.so` | More libraries the S-4 entry preloads into the S-4 app (from Launcher 1.3.0), put there by apps (MIDI Routing's `libs4midi.so`). Like `libs4hook.so`, they act only in the process named `S4` |
| `/opt/launcher/apps/<id>/` | Installed apps and libraries |
| `/opt/launcher/data/<id>/` | Per-app data |
| `/opt/launcher/launcher.conf` | Default app, timeout, fast boot, server, order |
| `/opt/launcher/S30s4.factory` | The device's own stock init script, saved by the installer and put back by `uninstall.sh` (Options › Restore factory boot). If the script had already been changed by something else, the package's stand-in `S30s4.stock` (written for the Launcher, not Torso's file) is used instead. `uninstall.sh --purge` also removes all apps and `/opt/launcher` |
| `/opt/launcher/log/` | `launcher.log` (menu + package actions; rotated at 256 KB) and `install.log` |
| `/var/run/launcher.app` | The app the Launcher last started (for `stop`) |

## USB installer

```bash
tools/make-usb.sh                     # builds everything: dist/launcher-usb/ and dist/launcher-usb-vVERSION.zip
```

Copy the contents of `dist/launcher-usb/` (`s4diagnostics`, `launcher/`, `apps/`, `README.txt`), or unzip the zip, to
the root of a FAT32 drive and plug it into the running S-4. The factory system runs `s4diagnostics` from any inserted drive
(`/etc/mdev/mount.sh` → `S4-test`), with the S-4 app stopped. The stub holds the optional Wi-Fi settings and calls
`launcher/install.sh`, which:

1. checks that this is an S-4 and verifies `SHA256SUMS`;
2. if `WIFI_SSID` / `WIFI_PASS` are set and aren't the placeholders, saves the network (an unchanged network is
   left alone) and logs the IP address once it connects. It also installs `authorized_keys` from the drive, if
   present;
3. stops if the same version is already installed (logged as "nothing to do"), or if a newer one is installed (put
   a file named `FORCE` in `launcher/` to reinstall or downgrade);
4. installs the binaries, saves the stock `S30s4` once, and installs the new `S30s4`;
5. installs each bundled app once, and afterwards only updates it, so an app the user removed stays removed
   (`/opt/launcher/bundled.list`);
6. shows progress and the result on the screen from its first step, and writes `launcher-install.log` on the drive
   and `/opt/launcher/log/install.log`.

Installing takes about a minute: the S-4 reads USB drives at only about 40 KB/s, so verifying the 1.2 MB package
alone takes 30-40 s, after the S-4 app has taken about 14 s to stop. Don't unplug the drive or restart in the meantime.
Tested from a real USB drive on S-4 OS 2.2.0 (2026-11-30).

Every step and error is logged with a `RESULT:` line at the end. The S-4 has no clock battery, so timestamps
start at 1970 until the network sets the time.

Because `S4-test` stops the running app whenever a drive with `s4diagnostics` is inserted, use a drive without
`s4diagnostics` to carry apps only. The Launcher notices drives being plugged in or removed while its menu is
showing.

## Build and test

```bash
toolchain/dbuild sh -c 'cmake -S . -B build/launcher -G Ninja && ninja -C build/launcher'
toolchain/check-compat build/launcher/launcher
```

The build runs in an arm64 Debian container matching the S-4's libraries (`toolchain/README.md`). `check-compat`
compares a binary's libraries and symbol versions with the S-4's over ssh (`root@buildroot.local` by default).

`lib/` is `s4ui`, the shared static library the apps link: display, canvas and FreeType text, the panel, USB
keyboards and widgets. The Launcher's own sources are in `src/`, and each app's sources are in `apps/<id>/src/`.

Testing without touching the panel:
- `tools/s4keys.cpp` types on the S-4 through a virtual uinput keyboard (`s4keys down enter S-F3 text:hello`; run
  `modprobe uinput` after a reboot).
- `tools/drmgrab.cpp` saves whatever is on the screen to a PPM (any app's, including the factory app's).
- `tools/jackpeak.cpp` shows peak levels and xruns of JACK ports, listen-only; `JACKPEAK_REC=file` records the first
  port as raw float32.
- `LAUNCHER_USB=/some/dir launcher` treats a directory as a USB drive, and `LAUNCHER_ROOT` moves `/opt/launcher`.

Tested on the S-4 (2026-11-29) with the virtual keyboard and screen grabs:
- the USB installer: fresh install, same-version no-op, FORCE reinstall, a downgrade over a newer version;
- install from USB, including a requirement chain (app → library), a boot service, a single-file installer, `.tar.gz`
  packages (`app.sh` stored plain or as `./app.sh`; busybox `tar` has no `-z`, so they are piped through `gunzip`), a
  failing install and a missing-requirement error;
- the update prompt, both with its timeout and accepted;
- remove with library cleanup, set default, rearrange, the Options views;
- Launcher self-update, Restore factory boot, fast boot;
- Wireless Setup's list, on-screen keyboard and `wifi.sh`, the latter on a copy of the config;
- Terminal (shell, `top`, `vi`);
- Audio Routing: presets, editing, the service with the factory app starting, restarting and jackd restarting;
- overlays (2026-12-01, with injected presses and plane-blending screen grabs): toasts and prompts over the Launcher
  and over the S-4 app via the hook; a prompt's buttons hidden from the app underneath (checked against the same
  press without a prompt); hotkeys inside the S-4 app (test toast, routing slot prompt with Cancel and Next start,
  back to the Launcher), `launcher-ctl launch` from the menu, the home chord from a foreground app; the upgrade from
  1.0.0 to 1.1.0 through the USB installer; the task switcher over the S-4 app (an action run while it keeps
  playing, the switch confirmation, cancel) and scrolling names in the Hotkeys editor (1.2.0).

Used on the device with the physical controls: the Launcher menu (including rearrange), Audio Routing's settings and
restart prompt, and the OP-1 Field and USBStreamer through the managed bridge (clean both ways by ear).

MIDI Routing (2026-12-05): installed from a real USB drive into Launcher 1.3.0; Bluetooth on through the app and its
restart; the OP-1 Field's keyboard notes and sequencer clock played into the S-4 app as DIN MIDI. As USB MIDI it was
checked only in the hook's log (messages delivered to the USB input), not by ear.

Not yet tested: hotkeys and prompts with the physical buttons, the app scan from a real USB drive, holding CIRCLE at power-on, joining a new
network from Wireless Setup, a real USB keyboard, the mass-storage round trip in xHCI mode, and switching the OP-1's
channel mode while it is connected.

## Work in progress

Unreleased work lives on `wip/*` branches and stays out of `main`'s builds until it is ready. This is the
`wip/sonobus` branch:
- `wip/sonobus`: SonoBus 1.7.2 (wireless audio) running on the S-4 with its own window on the screen, through a
  bundled virtual X server. It works, but setting up a connection with the panel is too awkward for now.

`apps/sonobus/` and `toolchain/sonobus/`: SonoBus is built from source (`third_party/sonobus`, cloned by
`apps/sonobus/build.sh`) in the `sonobus-build` image and bundled with a Debian Xvfb (its `xkbcomp` path patched to
`/tmp/sbx`). `sonobus-view` copies Xvfb's screen file to the display and turns the panel, a USB mouse and a USB
keyboard into XTest input; `sonobus-ctl` starts and stops SonoBus, which keeps running in the background. Tested
2026-12-03: decent sound, about 136 MB of memory, JACK ports `SonoBus:in_1/2` and `out_1/2`. Build it with
`tools/make-app.sh sonobus` (about 40 MB).

Audio Routing on this branch has no SonoBus rows (they were removed with 1.2.1), so SonoBus connects itself to the
S-4's input and output jacks.

## License

MIT (see `LICENSE`). Torso and S-4 are names of Torso Electronics, used here only to say which device this is for.
The Launcher runs alongside the S-4's own software but contains none of it.

**SonoBus (this branch only).** SonoBus is not part of this repository and not covered by its MIT license.
`apps/sonobus/build.sh` downloads its source (https://github.com/sonosaurus/sonobus, GPLv3, which includes the JUCE
framework under its GPLv3 option). The built SonoBus package also contains Debian's Xvfb, `xkbcomp`, keyboard data
and libraries, each under its own license (MIT/X11 and other permissive licenses, LGPL); `bundle.sh` copies their
license files into `share/licenses/`, and SonoBus's into `LICENSE-SonoBus`. Anyone who shares a built package must
follow those licenses; in particular, GPLv3 requires offering SonoBus's source code with it. The code written here
for it (`sonobus-view`, `sonobus-ctl`, the build scripts) is MIT like the rest.
