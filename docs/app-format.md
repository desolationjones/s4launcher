# Launcher app packages

An app (or a library it needs) is described by a header block at the top of a shell script named `app.sh`. The
Launcher reads the header to list the app. `launcher-pkg` reads it to install, update and remove the app.

## The header

```sh
#!/bin/sh
# === LAUNCHER APP ===
# id: audio-routing
# name: Audio Routing
# version: 1.2.0
# description: Reorder the S-4's USB audio channels.
# author: Someone
# exec: ./audio-routing
# mode: foreground
# requires: launcher>=1.0.0, jack-tools>=0.2
# services: S31audio-routing
# install: sh app.sh install
# uninstall: sh app.sh uninstall
# === END ===
```

The block starts at `# === LAUNCHER APP ===` and ends at `# === END ===` or at the first line that doesn't start with
`#`. Each line has the form `# key: value`. If a key is unknown, the Launcher ignores it, so newer fields don't break
older Launchers.

| Key | Required | Meaning |
|---|---|---|
| `id` | yes | Unique name: `a-z 0-9 - _ .`. It is also the install folder: `/opt/launcher/apps/<id>/` |
| `name` | yes | Shown in the list |
| `version` | yes | Dotted numbers (`1.2.0`). A higher version on USB shows a green update dot |
| `type` | | `app` (default) or `library`. Libraries are hidden from the list. They are installed for apps that need them and appear under Options › Installed libraries |
| `description` | | One line, shown under the list. Repeated `description:` lines are joined |
| `exec` | apps | A shell command that starts the app. It runs in the app's folder. See *Running* below |
| `mode` | | `foreground` (default): the Launcher waits and comes back when the app exits. `background`: the command starts the app and returns, and the Launcher exits (like the S-4 factory app) |
| `stop` | | A command that stops a `background` app. `/etc/init.d/S30s4 stop` runs it, which also happens when a USB installer is run |
| `requires` | | A comma-separated list of `id` or `id>=version`. `launcher>=X` requires a Launcher version. A missing requirement is installed first from the same folder or from any USB `apps/` folder |
| `services` | | Init scripts the package adds to boot, each named `S##name`. Each file must be in the package as `init.d/S##name`. It is copied to `/etc/init.d/` and started on install, then stopped and deleted on removal. The list appears under Options › Boot services |
| `install` | | A command run after the files are in place. If it fails, the install is undone and the previous version is kept |
| `uninstall` | | A command run before the files are deleted. It must undo anything `install` changed outside the app folder |
| `source` | | A URL of a `.tar.gz` that is downloaded and unpacked into the app folder at install (online installer) |
| `sha256` | | The checksum of the `source` download |
| `size`, `homepage` | | Informational |
| `action` | | Repeatable. Something other tools (the Hotkeys app) can trigger: `id \| Label \| command \| running\|always`. The command runs in the app folder with the variables below. `running`: only while this app is the one the Launcher started; `always` (default): any time. Keep ids stable: hotkeys refer to `APPID:ACTIONID` |
| `system` | | `yes` only for the built-in S-4 (factory) entry: always listed first, and can't be removed |

## Package forms

| Form | What it is | Good for |
|---|---|---|
| **Folder** `apps/<id>/` with `app.sh` + files | The full package. Everything is copied to `/opt/launcher/apps/<id>/` | Apps with binaries. This is the normal case and works without Wi-Fi |
| **Archive** `apps/<id>.tar.gz` with `app.sh` at its root | The same files in one archive | Downloads and sharing |
| **Single script** `apps/<id>.sh` | `app.sh` is the whole package. It can do its own work in `install:` (for example `sh app.sh install`) | Small tools, and installers that only change settings |
| **Online installer**: a single script or small folder with `source:` | The header comes from the script, and the payload is downloaded at install. `sha256:` guards the download | Large payloads, and the future app server. Needs Wi-Fi at install time |

Only a higher version is offered as an update. To take an app back to older code, publish that code with a new,
higher version number (Audio Routing 1.2.1 is 1.1.1's code).

For the apps in this repository, `tools/make-app.sh ID` builds the app and assembles its folder package in
`dist/apps/ID/` (`app.sh`, `init.d/`, its `*.sh` and `*-ctl` scripts and its binaries; an app with its own
`build.sh` builds itself into that folder).

Lightweight (online) and full packages work the same way after install: both end up as a folder with `app.sh`. Full
packages are the default because they work on a fresh S-4 with no Wi-Fi. An app server can serve both forms; the
Launcher would just treat it as another place to scan, like a USB drive.

## Running

The Launcher starts `exec` with `/bin/sh -c`, in the app folder, with these variables:

| Variable | Value |
|---|---|
| `APP_DIR` | `/opt/launcher/apps/<id>` (replaced on update) |
| `APP_DATA` | `/opt/launcher/data/<id>`. Settings and user data go here. It survives updates and is deleted on removal |
| `APP_ID` | the id |
| `LAUNCHER_ROOT` | `/opt/launcher` |

The `install:` and `uninstall:` commands get the same variables, plus `OLD_VERSION` (empty on a first install).
Hook output goes to `/opt/launcher/log/launcher.log`.

A foreground app owns the display, front panel, LEDs and USB keyboards while it runs. The Launcher releases them
before it starts the app and takes them back afterwards. If the app exits with a status other than 0, the Launcher
shows an error. C++ apps can use the Launcher's `s4ui` library (`launcher/lib`: display, canvas and text, panel, USB
keyboard, footer labels, dialogs, on-screen keyboard), as Wireless Setup and Terminal do. Apps should follow the
footer convention: TRIANGLE / SQUARE / HEXAGON / CIRCLE labels at the bottom, with MOD showing alternate functions.

**Messages and questions** from scripts and actions go through `/opt/launcher/bin/s4-overlay` (`toast`, `prompt`; see
NOTES.md). They appear over whatever app is in front, including the S-4 app when the hook is enabled.
`prompt` exits 3 if nobody could answer (no app reads the panel), so have a safe default.

When copying, `launcher-pkg` makes scripts (`#!`) and ELF binaries executable, so files from FAT drives work.

## Code inside the S-4 app

From Launcher 1.3.0 the S-4 (factory) entry preloads every `/opt/launcher/hooks/*.so` into the S-4 app (together
with `lib/libs4hook.so` when the Hotkeys app has turned that on). An app adds a library by linking it there in
`install:` and removes the link in `uninstall:`, and declares `requires: launcher>=1.3.0`:

```sh
  install)   mkdir -p "$LAUNCHER_ROOT/hooks"; ln -sf "$APP_DIR/libmine.so" "$LAUNCHER_ROOT/hooks/libmine.so" ;;
  uninstall) rm -f "$LAUNCHER_ROOT/hooks/libmine.so" ;;
```

The library is loaded into `S4-service` (python) and everything it starts, so it must do nothing outside the process
named `S4` (check `/proc/self/exe`, or `/proc/self/comm` while loading: the S-4 app renames its main thread later), must not block or hold locks across the app's own calls, and takes effect the
next time the S-4 app starts. MIDI Routing's `libs4midi.so` is an example.

Only one library should handle the S-4 app's MIDI: for MIDI, use the hub below rather than preloading your own.

## MIDI in and out of the S-4 app

MIDI Routing's `libs4midi.so` is a MIDI hub inside the S-4 app that any app can use, without code of its own in the
S-4 app. Copy [`apps/midi-routing/src/S4MidiClient.h`](../apps/midi-routing/src/S4MidiClient.h) (MIT, header-only)
into your app; it implements all of this. Requires MIDI Routing 1.1.2 or later (check that
`$LAUNCHER_ROOT/apps/midi-routing/app.sh` exists and say so if it doesn't).

- **Load it.** The hub is loaded only while something needs it. Register your app while your feature is on, and
  unregister it when the feature is turned off and in `uninstall:` (an app that is removed is dropped automatically):

  ```sh
  sh "$LAUNCHER_ROOT/apps/midi-routing/midi-routing-ctl" hub-user add my-app      # or remove
  ```

  Like any hook, this takes effect the next time the S-4 app starts.
- **Into the S-4 app.** Send complete MIDI messages, one per datagram, to the abstract unix datagram socket
  `@s4-midi-inject`. They go into the S-4 app's DIN or USB input (MIDI Routing's setting), between the messages of
  the real stream.
- **Out of the S-4 app.** Bind your own (autobound) datagram socket and send any datagram to `@s4-midi-out` at least
  every 2 s; while you do (5 s grace), every write of the S-4 app to a MIDI port is copied to you as
  `[1][source: 'd' DIN, 'u' USB, '?'][u64 CLOCK_MONOTONIC ns, little-endian, taken before the write][the bytes]`.
  Copies are dropped, never queued, if you fall behind; the S-4 app never waits for you.
- **Owning the clock.** Write your pid to `/tmp/s4midi-clock-owner` (atomically; remove it when done). While that
  process lives, the hub drops MIDI clock, start, continue and stop (`F8 FA FB FC`) from the S-4's physical MIDI
  inputs and from every other sender to `@s4-midi-inject` (it knows the sender's pid), so the S-4 app follows only
  you. A stale file (the process is gone) is ignored. One owner at a time: hold an
  exclusive `flock` on `/tmp/s4midi-clock-owner.lock` while you own it, and if you can't get the lock, tell the user
  which app syncs the S-4 instead of sending (`ClockOwner` in the header does the locking). From Launcher 1.5.5, ask
  for [the transport role](#the-transport-role) instead: it does this for you, together with the Play button.

## Buttons and knobs of the front panel

From Launcher 1.5.0 an app can watch, claim or press front-panel buttons through the input service, while another app
(the S-4 app or any app made with `s4ui`) is in front. Don't write your own hook for this: two programs hiding or
pressing buttons in their own way undo each other. In the S-4 app it needs the hook the Hotkeys app turns on.

A press goes through these steps. Who gets it is decided when the button goes down and doesn't change until it is up.

1. The panel, and presses that apps send.
2. Hotkeys watches. No claim can keep a press from it, so the task switcher always works.
3. A prompt or the task switcher, if one is open.
4. A claim that matches. The app in front doesn't see the press.
5. The app in front.

Talk to it over the abstract `SOCK_SEQPACKET` socket `@s4-input`, one text line per packet; C++ apps can copy
[`lib/InputClient.h`](../lib/InputClient.h) (MIT, header-only). Closing the connection, or a crash, drops all your
claims and lets go of the buttons you hold. If the service restarts, connect again and repeat your claims.

| Send | |
|---|---|
| `hello NAME` | Your app's name, shown to others. Answer: `ok hello 1` (the protocol version), then `front NAME` now and whenever another program comes to the front (`S4`, `launcher`, `none`) |
| `watch` | Get every press: `down PLAY to=front from=panel ms=…`, `up PLAY …`. `to` is `front`, `prompt` or the claiming app; `from` is `panel` or the app that sent it |
| `claim N BUTTONS [any\|with=BUTTONS] [front=NAME]` | Take presses of these buttons; `N` is your number for the claim. Matches only while nothing else is held, or exactly the `with` buttons, or `any`. Answer: `ok N`, or `busy N BUTTONS APP` if another app has them. Then you get `down PLAY claim=N from=panel ms=…` and `up PLAY claim=N …` |
| `release N` | Give a claim up |
| `hold BUTTONS [below]` | Hold these buttons down until the next `hold`; `hold -` lets go. They add to the panel and to other apps' presses. Your own presses don't match your own claims. `below` goes past claims to the app in front (not past an open prompt), to pass on a press you claimed |
| `turn KNOB AMOUNT [below] [fast]` | Turn a knob (Launcher 1.5.3; see below) |
| `follow` | What the S-4 app shows and does, now and at every change (Launcher 1.5.4; see below) |
| `transport`, `release transport` | The S-4 app's clock and its Play button together (Launcher 1.5.5; see below) |
| `status` | The program in front, who has the transport role, all claims and held buttons, then `end` |

`BUTTONS` are names joined with `+`: `PROJECT CONFIG MOD TRIANGLE SQUARE HEXAGON CIRCLE MATERIAL GRANULAR FILTER COLOR
SPACE PLAY COPY CLEAR CTRL TRACK SCENE MIX PERFORM TEMP`, and `SELECT P1 … P8` for pressing a knob.

**Turning knobs** (from Launcher 1.5.3; an older service answers `turn` with `error unknown command`). `SELECT` is the main
knob. Amounts are in clicks of the main knob; for `P1 … P8`, 1 is one step of a value in the S-4 app, turned slowly.
Positive is clockwise.
- **Watch:** `watch` also reports `turn P1 +0.75 to=front from=panel ms=…`. `P1 … P8` come in quarters, added up over about
  10 ms; `SELECT` in whole clicks.
- **Claim:** `claim N TURN_P1+TURN_SELECT with=MOD front=S4`, alone or together with buttons. You get
  `turn P1 +0.75 claim=N from=panel ms=…`, and the app in front sees the knob stand still. Unlike a press, who gets it is
  decided anew all the time: for each click of `SELECT`, and each quarter of `P1 … P8`. Turning can't be used in `with=`.
- **Send:** `turn P1 +20` (up to 500 at a time, in quarters; whole clicks for `SELECT`). It adds to what is still being
  turned, and other apps' claims come first unless you add `below`. While a prompt or the task switcher is open, `SELECT`
  goes there. The S-4 app gets exactly this many steps, past the user's encoder curves, one at a time: about 15 per second.
- **`fast`** makes them in jumps, about 150 steps per second. Use it only for values (a level, a cutoff): a parameter that
  picks from a list (SCALE) moves one item per jump and would fall short. A long turn can, rarely, end up a step
  off. It has no effect on `SELECT`.

**Following the S-4 app** (from Launcher 1.5.4, OS 2.2.0). After `follow` you get `ok follow`, one line for each of these,
and from then on a line whenever one changes. It is read-only: following claims nothing and changes nothing.

| Line | |
|---|---|
| `state tempo 120.0` | As shown on the screen. In menus, which don't show it, it stays what it was |
| `state playing yes` | `yes` or `no`, about 0.2 s after a start and 0.3 to 0.6 s after a stop: not for timing |
| `state page FILTER` | The page, by the name of its button (without `TEMP` and `CTRL`). A menu or browser opened from a page counts as that page |
| `state track 1` | The track last shown: `MIX`, `SCENE` and menus don't show one |
| `state clock link-clock` | The program that drives the S-4 app's clock through the MIDI hub, or `-` |
| `state transport Link Clock` | The app that has the transport role, or `-` (Launcher 1.5.5) |
| `claimed BUTTONS … by APP`, `released BUTTONS … by APP` | Who has which controls, in the form `status` uses |

- `-` means unknown: the S-4 app isn't in front, hasn't shown it yet, or looks different (another OS version or theme). Be
  ready for it at any time, and ignore `state` lines you don't know.
- It costs about 1% of one core while anyone follows, and nothing otherwise: close the connection when you don't need it.

### The transport role

An app that syncs the S-4 app to something needs both its clock and its Play button. From Launcher 1.5.5 it asks for them
with one line, `transport`, and gets both or neither. One app has the role at a time. An older service answers
`error unknown command`; claim the clock directly then ("Owning the clock" above).

| You get | |
|---|---|
| `ok transport` | You have the role, until you send `release transport` or disconnect |
| `busy transport APP` | `APP` has the role, the clock or the Play button. You are in the queue: `ok transport` follows when all of it is free, and another `busy transport` if the name changes. `release transport` leaves the queue |
| `lost transport APP` | `APP` took the clock without asking (LINK AUDIO BRIDGE does). Stop sending; you are in the queue again |

While you have it:
- **Clock:** the MIDI hub takes clock, start, continue and stop only from your process. Send them to `@s4-midi-inject` from
  the process that is connected to the service. The hub re-reads the owner every 250 ms.
- **Play:** nobody else can claim `PLAY` on its own in the S-4 app; they get `busy N PLAY` and your app's name. The press still
  goes to the S-4 app until you claim it (`claim N PLAY front=S4`), so claim it only while you need it. Combinations such
  as `PLAY with=MOD` stay free for all.
- **Play from other apps:** a remote control or gamepad sends `hold PLAY`, and it reaches your claim like a press on the
  panel. It doesn't need the role.

Release your claim on `PLAY` along with the role, or the next app keeps waiting for the button. If the service goes away, the
S-4 app keeps following your process. Claim the clock directly meanwhile (`ClockOwner`), connect again and repeat
`transport`: a clock you already own counts as yours. `apps/link-clock/src/link-clock.cpp` does all this.

Rules for claims:
- Claim as little as possible: name the program (`front=S4`), leave out `any`, and release the claim whenever your
  feature doesn't need the button.
- Never leave a button dead. If what the press should do doesn't happen, pass it on with `hold … below`.
- Tell the user when a claim is `busy`, naming the app that has it.
- Read your socket: a client that stops reading is disconnected.

This keeps apps from getting in each other's way; it is not a security boundary, since every app runs as root.

From a shell or for testing (`/opt/launcher/bin/s4-input`):

```sh
s4-input status                      # who is in front, and who claims what
s4-input watch                       # print presses
s4-input state                       # tempo, playing, page, track, clock, transport: once
s4-input follow                      # the same, and every change
s4-input press PROJECT+CONFIG 100    # press buttons for 100 ms
s4-input claim PLAY front=S4         # hold a claim and print its presses, until Ctrl-C
s4-input transport                   # hold the transport role (or wait for it), until Ctrl-C
s4-input turn P1 -20 fast            # turn a knob
s4-input claim TURN_P8 front=S4      # take a knob and print its turns
```

## USB mass storage

When the user chooses USB mass storage, the S-4 unmounts `/data` and hands the partition to a computer. An app that
keeps files on `/data` open (a file server, a recorder) must close them first, or the partition can be corrupted. From
Launcher 1.4.0, register a hook while the app has files open, and remove it when it no longer does:

```sh
/opt/launcher/bin/launcher-msd add my-app "$APP_DIR/my-app-ctl"     # runs: sh my-app-ctl msd-pre / msd-post
/opt/launcher/bin/launcher-msd remove my-app
```

`msd-pre` must not return until the files are closed. `launcher-msd replace` swaps the whole mass-storage step for an
app's own (Audio Routing uses it in USB host mode). See NOTES.md.

## Rules for apps that change the system

- Undo every change outside `APP_DIR` / `APP_DATA` in `uninstall:` (patched system files, `config.txt` lines,
  symlinks). Keep a backup of anything you modify, and restore it.
- An OS update replaces the root filesystem (A/B slots), which removes `/opt/launcher` and its apps. Only
  `/persistent` and `/data` survive. To get the Launcher back afterwards, run the USB installer again.
- Boot services start in `S##` order with the factory scripts (`S29jackd` starts JACK, `S30s4` starts the Launcher).
  Each must skip starting when `/opt/launcher/bin/launcher-safemode` exits 0 (CTRL held at power-on; Launcher 1.4.1).

## Template

```sh
#!/bin/sh
# === LAUNCHER APP ===
# id: my-app
# name: My App
# version: 0.1.0
# description: What it does, in one line.
# exec: ./my-app
# requires: launcher>=1.0.0
# install: sh app.sh install
# uninstall: sh app.sh uninstall
# === END ===
case "$1" in
  install)   echo "installing into $APP_DIR (was: ${OLD_VERSION:-new})" ;;
  uninstall) echo "cleaning up" ;;
esac
exit 0
```
