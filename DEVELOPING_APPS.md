# Developing apps for the S-4 Launcher

A guide for anyone, person or coding agent, adding an app or a feature to this repository. The second half is a
style guide. Following it keeps every app working the same way, whoever wrote it, so someone who knows one app
already knows how to use the next.

Read these as well:
- [docs/app-format.md](docs/app-format.md): the reference for `app.sh` headers, package forms and the variables an app
  gets.
- [NOTES.md](NOTES.md): how the existing apps work, the build and test tools, and what has been tested.
- [docs/platform-notes.md](docs/platform-notes.md): what is known about the S-4's own system.

## What an app is

An app is a folder in `apps/<id>/` with an `app.sh` whose header tells the Launcher its name, version, how to start
it, the background services it adds and the actions it offers to Hotkeys. Most apps are a C++ program built on `s4ui`
(`lib/`), the library that draws the screen, reads the front panel and USB keyboards, and provides the header,
footer, dialogs and on-screen keyboard. Every app in `apps/` is bundled with the Launcher.

Only one app has the screen and panel at a time. A **foreground** app runs until it exits, then the Launcher menu
returns. The S-4 app is the one **background** app: the Launcher starts it and steps aside. Background work (a daemon,
a routing service) belongs in a boot service, not in the screen app.

## Quick start

1. **Create the folder:** `apps/my-app/app.sh` (copy the template in [docs/app-format.md](docs/app-format.md)) and
   `apps/my-app/src/main.cpp`. Start from the smallest existing app that resembles yours: `apps/midi-routing`
   (settings list with a service and actions) or `apps/wifi-setup` (list plus on-screen keyboard).
2. **Add a build target** to `CMakeLists.txt`:

   ```cmake
   add_executable(my-app apps/my-app/src/main.cpp)
   target_link_libraries(my-app PRIVATE s4ui)
   ```

3. **List its binaries** in the `case` in `tools/make-app.sh` (`my-app) cp "$B/my-app" "$OUT/" ;;`), or give the app
   a `build.sh` that builds into the folder it is given.
4. **Build and check:**

   ```bash
   toolchain/dbuild sh -c 'cmake -S . -B build/launcher -G Ninja && ninja -C build/launcher'
   toolchain/check-compat build/launcher/my-app      # libraries and symbol versions the S-4 has
   tools/make-app.sh my-app                          # dist/apps/my-app/
   ```

5. **Try it on an S-4:** copy `dist/apps/my-app` over ssh and run
   `/opt/launcher/bin/launcher-pkg install /tmp/my-app`, or put it in `apps/` on a USB drive and install it from the
   menu. `tools/s4keys` presses keys and `tools/drmgrab` grabs the screen without touching the S-4 (see NOTES.md).
6. **Document it:** a section in README.md (template below), its internals in NOTES.md, and the tests you ran.
7. **Ship it with the Launcher:** it is bundled automatically. Raise the Launcher's `VERSION` when the bundle changes,
   or S-4s that already have that version won't get it.

## Style guide: the screen

The S-4's visible screen is 920 × 592 pixels (the canvas; the bezel hides the rest). Use the `s4ui` pieces rather
than drawing your own, so every app looks alike:

```
┌──────────────────────────────────────────────────────────────┐
│ App Name                                    status (colored) │  drawHeader: title left, status right
├──────────────────────────────────────────────────────────────┤
│ SECTION HEADER                                               │  dim, upper case, not selectable
│ [Selected row                                       value] │  highlighted (kHiBg / kHiFg)
│     Another row                                      value   │
│     Row with factory value                         factory   │  dim when unchanged from the factory
│                                                              │
│ One line describing the selected row, or what it will do.   │  dim, just above the footer
│ [△ UP]       [□ DOWN]      [⬡ CHANGE]      [○ EXIT]          │  drawFooter: the four shape buttons
└──────────────────────────────────────────────────────────────┘
```

- **Header:** the app's name on the left. On the right, its state in one short phrase: `kGreen` when working
  (`connected: OP-1`, `service running`), `kAmber` while busy or needing attention (`scanning`, `after restart`),
  `kRed` for errors, `kDim` when off or idle. A toast from the app itself can briefly take that place, in `kFg`.
- **Rows:** a title on the left and its current value on the right. Values are short and lower case (`on`, `off`,
  `as DIN MIDI`, `factory`). A value still at the factory setting is drawn dim.
- **Section headers** group rows. They are dim and upper case, and the selection skips them.
- **Description line:** one dim line above the footer explains the selected row: what it does, what the choice
  means, and when it takes effect. While editing, it describes the highlighted choice.
- **Dialogs** (`drawDialog`) for confirmations and errors: a title that asks or states one thing, one to three short
  paragraphs, and the answers on the footer. Use `kAmber` for the title when the action has a cost, `kRed` for
  errors.
- **Theme only:** colors from `s4::theme`, sizes `kTitlePx`, `kItemPx`, `kSmallPx`, and the font `s4ui` loads. No new
  colors or fonts.

## Style guide: controls

The same control always does the same kind of thing, in every app:

| Control | Role | Typical labels |
|---|---|---|
| Select knob, turn | Move the selection (or change the value while editing) | |
| Select knob, press | Same as HEXAGON | |
| TRIANGLE | Up / previous | `Up`, `Previous` |
| SQUARE | Down / next | `Down`, `Next` |
| HEXAGON | The main action for the selected row | `Edit`, `Change`, `Connect`, `Load`, `Done`, `Run` |
| CIRCLE | Leave: exit the app, go back, cancel | `Exit`, `Back`, `Cancel`, `OK` |
| MOD held | Shows a second set of functions on the same four buttons | `Presets`, `Reset row`, `Rescan`, `Reconnect` |
| P1-P8 knobs | Continuous values, or fine movement (the on-screen keyboard uses P1 / P2) | |

- **The footer tells the truth.** Every shape button that does something has a label, and a button without a label
  does nothing. While MOD is held the footer shows the MOD functions. Call `scr_.footerLeds(labels, modHeld)` so the
  buttons with a function light up.
- **Editing a value** uses `Previous` / `Next` / `Done` / `Cancel`, and the row shows `<  value  >` with an outline.
  Cancel puts the old value back.
- **Settings that need a restart** never restart without asking (see below).
- **Destructive or costly things** (reset everything, remove, a mode that disables USB) go behind MOD or a
  confirmation dialog, with CIRCLE as the safe answer.
- **Holding** a button is only for leaving an app whose buttons are otherwise taken (Terminal: hold CIRCLE for 1 s).
- **USB keyboard:** map arrows to TRIANGLE / SQUARE, Enter to HEXAGON, Esc to CIRCLE, F1-F4 to the four shape
  buttons and Shift + F1-F4 to MOD + shape. Text fields take typing directly.
- **Leave the Hotkeys chords alone:** PROJECT, CONFIG, PERFORM and the device buttons (MATERIAL ... SPACE) are used for
  chords, and the Hotkeys service sees them in every app.

## Style guide: words

- **Plain language, from the user's side.** Say what happens, not how: "Bluetooth MIDI goes into the S-4 app as DIN
  MIDI", not "splice frames into midiC0D0". Leave file names, daemons and protocols to NOTES.md.
- **Short labels.** Footer labels are one or two words, verbs where possible. Row titles name the thing (`Bluetooth`,
  `Connect to`). Sentence case everywhere; button names in upper case (`HEXAGON`, `MOD + TRIANGLE`).
- **Say when it takes effect:** "at once", "after a restart", "the next time the S-4 app starts".
- **Name the factory state** `factory`, and make it the starting value: a fresh install changes nothing until the
  user changes something.
- **Errors say what to do next:** "Could not connect. Check the password (forget the network and add it again)."

## Using front-panel buttons from the background

A service or action that needs a button while another app is in front asks the input service for it (`docs/app-format.md`,
"Buttons and knobs of the front panel"). It tells apps when a button is taken and makes sure a crash never leaves one blocked.

## Style guide: feedback, prompts and restarts

Messages and questions from scripts and actions go through `/opt/launcher/bin/s4-overlay`, so they appear over any app,
including the S-4 app.

- **Toasts** confirm an action that has no screen of its own (a hotkey, a script): `s4-overlay toast "BLE MIDI on" -s
  2.5`. Keep them under about 40 characters, starting with the subject (`Routing slot 2 loaded`, `SonoBus stopped`).
- **Prompts** ask a question with up to four answers: `s4-overlay prompt TITLE -m TEXT -o "A,B,C,D" -t 30 -d SAFE`.
  An empty answer leaves that button free. Always give a timeout and a safe default (`Cancel`), and handle exit
  status 3 (nobody could answer, for example while no app shows the panel).
- **Restarts:** a setting that needs one asks **Restart** / **Next start** / **Cancel** (the answers on SQUARE,
  HEXAGON and CIRCLE, Cancel after 30 s), and the row shows `on after restart` until then. `midi-routing-ctl
  bluetooth` and `audio-routing-ctl load` are examples.

## Style guide: hotkey actions

Anything a user may want while playing, without opening the app, should be an action (`# action:` lines in
`app.sh`). Hotkeys and the task switcher list them.

- Put the work in one script, `<app>-ctl`, used by both the app's screen and its actions, so they can't drift apart.
- **Ids** are short and stable (`load-slot-1`, `ble-on`): hotkeys refer to them as `APPID:ACTIONID`.
- **Labels** read well after the app's name, as the task switcher shows them: `MIDI Routing: Reconnect BLE MIDI`,
  `Audio Routing: Load slot 2`.
- Use `always` unless the action only makes sense while the app is open (`running`).
- Every action ends with a toast saying what happened, or a prompt if it needs an answer.
- Provide pairs rather than toggles when the state matters on stage (`BLE MIDI on`, `BLE MIDI off`); a toggle is fine
  in addition.

## Style guide: being a good guest on the S-4

The S-4 app is a realtime instrument with about 250 MB of memory to spare. The Launcher's promise is that it never
makes the S-4 worse for someone who doesn't use a feature.

- **Off until asked:** a fresh install leaves the S-4 behaving exactly as before. New services do nothing, and
  libraries stay out of the S-4 app, until the user turns the feature on. (MIDI Routing loads its library into the S-4
  app only while Bluetooth is on.)
- **Undo everything** in `uninstall:` that was changed outside the app's folders, and keep a backup of any system file
  you edit, with a marker so the change can be undone exactly (`btmode.sh`, `usbmode.sh`).
- **Never ship or copy Torso's files.** Write your own scripts; don't commit files from the S-4's system, not even
  modified.
- **Light background work:** no busy loops or frequent polling, especially of sound cards (polling
  `/proc/asound/.../stream0` was enough to make USB audio click). React to events, sleep otherwise.
- **Inside the S-4 app** (libraries in `/opt/launcher/hooks/`): act only in the process named `S4`, never hold a lock
  across a call that can block, and keep the S-4 app working if your code finds something unexpected. See
  [docs/app-format.md](docs/app-format.md).
- **Files on `/data`** (samples, projects): an app that keeps them open must hook USB mass storage with
  `launcher-msd`, so it closes them before the S-4 hands the partition to a computer (see docs/app-format.md).
- **Safe mode:** a service's `start` first runs `/opt/launcher/bin/launcher-safemode` and does nothing if it exits 0
  (CTRL held at power-on), so one broken app can't keep the S-4 from starting:
  `/opt/launcher/bin/launcher-safemode 2>/dev/null && { echo "myapp: CTRL held at power-on, not started"; exit 0; }`
- **Services:** `init.d/S##name` with `start-stop-daemon` and a pid file in `/var/run/`; a status file in
  `/tmp/<app>.status` (key=value) for the screen app; a log in `/tmp/<app>.log`; SIGHUP reloads settings.
- **Settings** live in `$APP_DATA` as small key=value files, written atomically (write a `.tmp`, rename, `sync`).

## Documenting an app

Each app has a section in README.md written for users, with exactly these four parts:

```markdown
## App Name

### Overview

Two or three sentences: what it does for the user, and anything they must know first (for example "needs a USB
keyboard", "Bluetooth is off until you turn it on here").

### Controls

| Control | Does | With MOD held |
|---|---|---|
| Select knob | Turn: ... Press: ... | |
| TRIANGLE | ... | ... |
| SQUARE | ... | ... |
| HEXAGON | ... | ... |
| CIRCLE | ... | ... |

Other modes (editing, on-screen keyboard) in a sentence or two below the table.

### Features

- **Each setting or feature in bold:** what it does, the choices, and when it takes effect.

### Hotkey actions

Label · Label · Label (or "None.")
```

Internals (files, services, protocols, measurements, what was tested and how) go in a section of NOTES.md.

## Versions, branches and commits

- **App versions** (`# version:`): the last number for fixes, the middle one for new features. The Launcher only offers
  higher versions as updates, so to go back to older code, release it with a higher number.
- **The Launcher's `VERSION`** goes up whenever the bundle changes (a new app, an updated app, Launcher changes).
- **`main` is always releasable.** Unfinished work lives on a `wip/<name>` branch until it is ready, and stays out of
  `main`'s builds.
- **No secrets or personal details** in the repository: no Wi-Fi passwords, keys or host keys (`*.local` files are
  ignored for that), and commits under a public identity.
- Keep the build free of warnings (`-Wall -Wextra`), and run `check-compat` on every new binary.

## Checklist

- [ ] `app.sh` header: id, name, version, description, exec, `requires: launcher>=…`, services, install / uninstall
- [ ] Binaries listed in `tools/make-app.sh` (or a `build.sh`); builds without warnings; `check-compat` passes
- [ ] Screen uses the `s4ui` header, rows, description line, footer and LED calls; nothing off-theme
- [ ] Controls follow the table above; MOD functions shown in the footer; USB keyboard mapped
- [ ] Fresh install changes nothing until the user turns something on; uninstall undoes everything
- [ ] Restarts ask Restart / Next start / Cancel; actions end with a toast
- [ ] Hotkey actions for what users want while playing, sharing one `<app>-ctl` script with the screen
- [ ] README section (Overview, Controls, Features, Hotkey actions); NOTES.md section with internals and tests
- [ ] Tested on an S-4: install, use, update over the previous version, remove
- [ ] Launcher `VERSION` raised if the bundle changed
