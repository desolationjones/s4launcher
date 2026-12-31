# S-4 Launcher

A boot menu and a set of apps for the Torso S-4: join Wi-Fi from the S-4 itself, manage your samples from a computer
over the network, choose what goes to and comes from your computer over USB audio, play Bluetooth MIDI controllers
into the S-4, and run actions with button chords, even while the S-4 app is playing.

> **Unofficial.** The Launcher is not made or supported by Torso Electronics. It changes how the S-4 starts up, and
> it can be removed again at any time (see [Removing the Launcher](#removing-the-launcher)). Use it at your own risk.

**Contents:** [Installing](#installing) · [The Launcher menu](#the-launcher-menu) · [Wireless Setup](#wireless-setup) ·
[Sample Server](#sample-server) · [Audio Routing](#audio-routing) · [MIDI Routing](#midi-routing) ·
[Link Clock](#link-clock) · [Hotkeys and Encoders](#hotkeys-and-encoders) · [Terminal](#terminal) ·
[Messages, prompts and the task switcher](#messages-prompts-and-the-task-switcher) ·
[Installing more apps](#installing-more-apps) · [What the Launcher changes](#what-the-launcher-changes-on-the-s-4) ·
[Removing the Launcher](#removing-the-launcher) · [Troubleshooting](#troubleshooting) ·
[How it's made and tested](#how-its-made-and-tested) · [For developers](#for-developers)

## Installing

You need a USB drive formatted as FAT32 and the Launcher zip (`launcher-usb-vX.Y.Z.zip`) from the
[Releases page](https://github.com/desolationjones/s4launcher/releases).

1. Unzip it onto the root of the drive, so that `s4diagnostics`, `launcher/` and `apps/` are at the top level.
2. Optional: to join a Wi-Fi network during the install, open `s4diagnostics` in a text editor, fill in `WIFI_SSID`
   and `WIFI_PASS`, and save it with Unix (LF) line endings. You can also do this later in
   [Wireless Setup](#wireless-setup).
3. With the S-4 switched on, plug the drive in. The S-4 app stops (this takes a while), the installer shows its
   progress on the screen, and then the Launcher menu appears.

The whole install takes about a minute, because the S-4 reads USB drives slowly. **Don't unplug the drive or switch
off the S-4 until the Launcher menu appears.** The file `launcher-install.log` on the drive says what happened.

Updating works the same way with a newer zip. Your settings are kept, and an app you removed stays removed. Plugging
in a drive with the version that is already installed changes nothing.

## The Launcher menu

### Overview

At power-on the S-4 shows the Launcher menu: the S-4 app first, then the other installed apps. If you do nothing,
the default app (the S-4 app, unless you choose another) loads after 5 seconds. Any input stops the countdown.

<img src="docs/images/launcher.png" width="480" alt="The Launcher menu">

### Controls

| Control | Does | With MOD held |
|---|---|---|
| Select knob | Turn: move through the list. Press: load the app | |
| TRIANGLE | Up | Scan for USB drives again |
| SQUARE | Down | Make the app the default |
| HEXAGON | Load the app (or install it, for apps on a USB drive) | Remove the app |
| CIRCLE | Options | Hold to rearrange: move the app with the select knob or TRIANGLE / SQUARE, release CIRCLE to drop it |

The footer at the bottom of the screen always shows what the four shape buttons do, and changes while MOD is held.

**USB keyboard:** the arrow keys, Enter and Esc work everywhere in the Launcher and its apps. F1 to F4 are the four
shape buttons (TRIANGLE, SQUARE, HEXAGON, CIRCLE), and Shift + F1 to F4 are the same buttons with MOD held.

### Features

- **Default app and timeout.** Choose the app that loads by itself (MOD + SQUARE) and how long the menu waits:
  3, 5 or 10 seconds, or never (Options).
- **Fast boot** (Options): load the default app straight away, without showing the menu. Hold CIRCLE while the S-4
  starts to get the menu anyway.
- **Install, update and remove apps** from USB drives: see [Installing more apps](#installing-more-apps).
- **Options** also shows the installed libraries (and removes unused ones), the background services that apps added,
  the log, an update of the Launcher itself from a newer copy on a USB drive, and **Restore factory boot**.
- **Safe mode:** hold CTRL while the S-4 starts. The S-4 starts its own **recovery mode** (Torso's: "Recovery mode,
  Waiting for USB Connection...", for installing S-4 OS updates over USB), and nothing from the Launcher starts: not
  the menu and not any app's background service. Use it if something the Launcher added keeps the S-4 from starting
  properly, then remove the Launcher with the [removal stick](#removing-the-launcher). Switch the S-4 off and on
  again to leave recovery mode.

### Hotkey actions

Go to the Launcher · Task switcher (see [Hotkeys and Encoders](#hotkeys-and-encoders)). Every installed app can also be opened with a hotkey.

## Wireless Setup

### Overview

Joins a Wi-Fi network from the S-4 itself, with the on-screen keyboard or a USB keyboard. The S-4 remembers the
networks it has joined.

<img src="docs/images/wifi-setup.png" width="480" alt="Wireless Setup scanning for networks">

### Controls

| Control | Does | With MOD held |
|---|---|---|
| Select knob | Turn: move through the networks. Press: connect | |
| TRIANGLE | Up | Scan again |
| SQUARE | Down | A saved network: 2.4 GHz only, or any band again |
| HEXAGON | Connect to the network | Forget a saved network |
| CIRCLE | Exit (while scanning or connecting: cancel) | |

**On-screen keyboard:** turn the select knob or P1 to move through the characters, P2 to move a row at a time, and
press the select knob or HEXAGON to type a character. TRIANGLE deletes, SQUARE switches between letters, capitals and
symbols, and CIRCLE is done. With MOD held: TRIANGLE clears, SQUARE types a space and CIRCLE cancels. A USB keyboard
types directly.

### Features

- Lists the networks in range, strongest first, and marks the ones the S-4 has saved.
- Joins open and password-protected networks, and hidden networks (choose **Hidden network ...** at the end of the
  list).
- Saved networks are kept when the S-4's system is updated.
- 5 GHz networks: the S-4 now uses the country in its Wi-Fi settings (a factory S-4 ignores it and stays on 2.4 GHz
  for most networks).
- Network names with special characters, such as the apostrophe in an iPhone's "Name’s iPhone" hotspot, work.
- **2.4 GHz only** (MOD + SQUARE on a saved network): for routers whose 5 GHz radio doesn't work well with the S-4.
  While any saved network is set to it, the S-4 uses 2.4 GHz for all networks (the Wi-Fi chip has one setting).
  The list shows "2.4 GHz only" next to the network. One router passed no Link traffic to the S-4 on its 5 GHz radio;
  see [Link Clock](#link-clock).
- Scanning, saving and connecting never lock up the screen: CIRCLE cancels the wait. If Wi-Fi doesn't answer for 10
  seconds, a message says so; restart the S-4 if it keeps happening.

### Hotkey actions

None.

## Sample Server

### Overview

Wireless file sharing: open the S-4's samples and projects from a Mac or PC on the same network, and copy, rename or
delete files as if the S-4 were a network drive. No cable and no USB mass storage mode, and the S-4 app keeps running.
It is off until you turn it on.

<img src="docs/images/sample-server.png" width="480" alt="Sample Server sharing with guest access">

### Controls

| Control | Does | With MOD held |
|---|---|---|
| Select knob | Turn: move through the rows. Press: change the row | |
| TRIANGLE | Up | Make up a new password |
| SQUARE | Down | |
| HEXAGON | Change (or edit the password) | |
| CIRCLE | Exit | |

The password is typed with the on-screen keyboard (see [Wireless Setup](#wireless-setup)) or a USB keyboard.

### Features

- **Sample Server:** shares the S-4's whole data partition, the same files USB mass storage shows (SAMPLES, PROJECTS
  and the S-4's settings), as a network share called **S-4**. It is off after every restart: sharing only starts when you turn it on.
- **Connecting:** the screen shows the address. On a Mac, the S-4 appears under **Network** in the Finder, or use
  Go › Connect to Server with `smb://` and the address shown. On Windows, type `\\` and the address, then `\S-4`, in
  File Explorer's address bar.
- **Require a password** (off at first): with it off, anyone on the same network can open, change and delete the
  files (sign in as guest if asked). Turn it on for shared or public networks; then sign in as user **s4** with the
  password shown on the screen. The app makes up a password; you can change it.
- **USB mass storage** still works: sharing pauses while the S-4 is a USB drive and resumes afterwards.
- The S-4's data partition only takes plain (ASCII) file names, so files whose names have accents or other special
  characters may not copy. The S-4 app may need to reopen a folder to see new samples.

### Hotkey actions

Start sharing · Stop sharing · Start or stop sharing · Show the address.

## Audio Routing

### Overview

Chooses which S-4 signals go to each of the 10 USB audio channels to your computer, and where the 10 USB channels
from your computer go. It also improves the sound of USB audio interfaces plugged into the S-4. Your routing stays in
place whenever the S-4 app or its audio restarts.

<img src="docs/images/audio-routing.png" width="480" alt="Audio Routing">

### Controls

| Control | Does | With MOD held |
|---|---|---|
| Select knob | Turn: move through the rows. Press: edit the row | |
| TRIANGLE | Up | Presets |
| SQUARE | Down | Reset the row to factory |
| HEXAGON | Edit (or change a setting) | Reset all channels to factory |
| CIRCLE | Exit | Routing slots: save or load |

While editing a row: the select knob or TRIANGLE / SQUARE choose the signal, HEXAGON (or pressing the knob) keeps
it, and CIRCLE cancels.

### Features

- **USB out 1-10 (to the computer):** each channel can carry the main mix, one side of a track (before or after the
  mix), the S-4's input, or nothing. **Factory** leaves a channel as the S-4 app connects it, so a fresh install
  changes nothing.
- **USB in 1-10 (from the computer):** where each channel goes in the S-4.
- **Presets:** *Tracks first* (tracks 1-4 on USB 1-8, the main mix on 9-10), *Main first* (the factory layout, kept
  in place) and *Factory*.
- **Routing slots:** save the whole setup to one of three slots and load it again, from this screen or with a hotkey.
  If loading a slot needs a restart, the S-4 asks: **Restart**, **Next start** or **Cancel**.
- **Better interface audio** (on by default): USB audio interfaces plugged into the S-4 get proper sample-rate
  conversion and their real channel counts. Without it, interfaces running at 44.1 kHz (such as the OP-1 Field) sound
  crushed.
- **Keep S-4 sound cards first:** lets you leave a USB audio interface plugged in while the S-4 starts. Without it,
  the interface can take the place of the S-4's own audio, and the S-4 app starts without sound.
- **USB audio click fix:** drives the USB-C port with a different controller, which can reduce clicks with USB audio
  interfaces plugged into the S-4. While it is on, the S-4 can't be connected to a computer as a USB device (audio,
  MIDI, mass storage); choosing USB mass storage on the S-4 restarts it in the normal mode for that session. Takes
  effect after a restart. Turn it off before using the S-4's recovery mode (CTRL at power-on), which needs the port
  to reach a computer.

### Hotkey actions

Load slot 1 · Load slot 2 · Load slot 3.

## MIDI Routing

### Overview

Plays Bluetooth MIDI (BLE MIDI) devices, such as the OP-1 Field, into the S-4 app: notes, clock and start / stop
arrive as if they came in through the S-4's DIN or USB MIDI input. Bluetooth is off on a factory S-4 and stays off
until you turn it on here.

<img src="docs/images/midi-routing.png" width="480" alt="MIDI Routing">

### Controls

| Control | Does | With MOD held |
|---|---|---|
| Select knob | Turn: move through the rows. Press: change the row | |
| TRIANGLE | Up | Reconnect |
| SQUARE | Down | |
| HEXAGON | Change | |
| CIRCLE | Exit | |

### Features

- **Bluetooth:** turns the S-4's Bluetooth on or off. This needs a restart: the S-4 asks **Restart**, **Next start**
  or **Cancel**.
- **BLE MIDI:** looks for Bluetooth MIDI devices and connects to one. Switch on Bluetooth MIDI on your device; the
  header shows when it is connected.
- **Connect to:** the first Bluetooth MIDI device found, or a particular one you have seen before.
- **BLE MIDI goes into the S-4 app:** as DIN MIDI, as USB MIDI, or off. Set the S-4 track to the MIDI channel your
  device sends on, and turn on SYNC IN to follow its clock.

Limits for now: Bluetooth MIDI goes into the S-4, not out of it; one device at a time.

### Hotkey actions

BLE MIDI on · BLE MIDI off · Reconnect BLE MIDI · Show BLE MIDI status · BLE MIDI into the S-4 as DIN · BLE MIDI into
the S-4 as USB.

## Link Clock

### Overview

Syncs the S-4 with Ableton Link: Live, and the many apps and devices that join a Link session on the same Wi-Fi
network. The S-4 follows the session's tempo, starts on its next bar and stops with it. Off until you turn it on;
then it stays on after a restart until you turn it off. Needs MIDI Routing (installed with it).

### Controls

The knob or TRIANGLE / SQUARE choose a setting, the knob press or HEXAGON changes it, CIRCLE exits.

### Features

- **Link Clock:** on or off. The screen shows the session's tempo and how many Link apps are in it.
- **Play on the S-4** also waits for the session's next bar. Press Play again before the bar to cancel. Without the
  Hotkeys and Encoders app's S-4 hook you may hear a very short click when you press it.
- **S-4 Start/Stop starts Link:** when you start or stop the S-4, the Link session starts and stops with it.
- In the S-4's MIDI settings, turn on SYNC IN and Start/Stop. SYNC OUT can be on or off (off needs the Hotkeys and Encoders app's S-4
  hook). While Link Clock is on, a clock arriving on the physical MIDI inputs is ignored.
- Link Clock sends the clock 10 ms early to make up for the S-4's audio delay, so its sound lands on Link's beat.
- The first time it is turned on, open the S-4 app from the Launcher again so it can take the clock.
- Only one app can sync the S-4 at a time. If the Link app of LINK AUDIO BRIDGE has its LINK Tempo Sync on, Link
  Clock says so and sends nothing.
- If no Link apps are found although both are on the same network, the router may be blocking the multicast Link
  uses to find other apps. Some routers do this only on their 5 GHz radio: limit the network to 2.4 GHz in Wireless
  Setup (MOD + SQUARE). A phone hotspot usually works too.
- Link Clock includes Ableton Link and is licensed GPL-2.0-or-later (the rest of the Launcher is MIT).

### Hotkey actions

Link Clock on · Link Clock off · Link Clock on or off · Show Link Clock status.

## Hotkeys and Encoders

### Overview

Two things: hotkeys for apps and actions, and curves for how the S-4 app's encoders respond (see
[Encoder curves](#encoder-curves)).

A hotkey runs an action when you hold a chord of buttons together for a moment: go back to the Launcher, open the task
switcher, open an app, or run one of an app's actions. Hotkeys work in the Launcher, in its apps and inside the S-4
app, which keeps playing.

<img src="docs/images/hotkeys.png" width="480" alt="Hotkeys with a few chords set up">

### Controls

| Control | Does | With MOD held |
|---|---|---|
| Select knob | Turn: move through the chords. Press: edit | |
| TRIANGLE | Up | Run the chord's action now |
| SQUARE | Down | Clear the chord |
| HEXAGON | Edit the chord's action, change a setting, or open Encoder Curves | |
| CIRCLE | Exit | |

While choosing an action: the select knob or TRIANGLE / SQUARE move through the actions, HEXAGON keeps one, CIRCLE
cancels.

### Features

- **Chords** are held for about half a second and fire once per press. Each one shows a short message saying what it
  did. They use buttons that only change pages in the S-4 app (PROJECT, CONFIG, PERFORM and the five device
  buttons), so the worst that can happen there is a page change.
- **Default chord:** PROJECT + CONFIG + PERFORM opens the task switcher. Every other chord is yours to set up.

- **Hotkeys and overlays in the S-4 app** (on by default): lets hotkeys, messages and the task switcher work inside
  the S-4 app. Turned off, the S-4 app runs exactly as it was shipped. Takes effect the next time the S-4 app starts.

### Encoder curves

The S-4 app speeds its encoders up sharply when you turn them fast. **Customize Encoder Curves...**, at the top of the
list, replaces that with a curve of your own: one for the main encoder (tempo, and main volume on the MIX screen), one for
the eight parameter encoders. Each can be turned on and off by itself; both are off until you turn them on.

<img src="docs/images/encoder-curves.png" width="480" alt="The numbers of both encoder curves">

| Number | Means |
|---|---|
| Slow turn | Steps per turn when you turn slowly. A turn is one click of the main encoder; keep it at 1 or more there, or some clicks do nothing |
| Fast turn | Steps per turn when you turn fast |
| Slow up to | Turns per second up to which "slow" applies; above it, the speed-up begins |
| Fast from | Turns per second from which "fast" applies |
| Max jump | The largest single jump. Lower is smoother, higher follows fast turns more closely |

- The select knob or TRIANGLE / SQUARE move through the numbers, HEXAGON edits one or turns a curve on or off, CIRCLE goes
  back. MOD + TRIANGLE puts back the default numbers of that column.
- Menus and lists in the S-4 app still move one item per click. The Launcher and its apps are not affected.
- Made for and tested on S-4 OS 2.2.0.
- **Without the Launcher:** the same curves come as a separate patch on a USB drive (`s4-encoder-curves` zip, with its own
  README and uninstaller). You can have both: they share one copy and one set of numbers, and the last change counts.

### Hotkey actions

Show a test message.

## Terminal

### Overview

A command line on the S-4's screen, for people who know their way around Linux. Needs a USB keyboard.

### Controls

| Control | Does |
|---|---|
| Select knob | Scroll back through earlier output |
| CIRCLE | Hold for one second to quit |
| USB keyboard | Types into the command line (`exit` also quits) |

### Features

- A root shell with colours, enough for `top` and `vi`.

### Hotkey actions

None.

## Messages, prompts and the task switcher

Apps and hotkeys can show short **messages** at the top of the screen, and ask **questions** over whatever is on the
screen, including the S-4 app. A question shows its answers above the shape buttons; press the button for the answer
you want, or the select knob for the HEXAGON answer. If nobody answers, the question picks its safe default after a
while (for example **Cancel** after 30 seconds).

<img src="docs/images/switcher.png" width="480" alt="The task switcher over the Launcher menu">

The **task switcher** (PROJECT + CONFIG + PERFORM by default) opens over the app in front, which keeps running
underneath. It lists the apps and every action you can run now. Running an action leaves you where you are; switching
to another app or the Launcher closes the app in front, after asking first, because two apps can't share the screen.
TRIANGLE / SQUARE or the select knob move, HEXAGON opens or runs, CIRCLE closes it. It closes by itself after a minute
without input.

## Installing more apps

Put app packages in the `apps/` folder of any USB drive and plug it in while the Launcher menu is showing. The apps
appear under **Install from USB**; select one and press HEXAGON to install it. An installed app with a newer version
on the drive gets a green dot, and loading it asks whether to update first.

For a drive that only carries apps, leave out `s4diagnostics`: a drive with that file always stops the S-4 app and
runs the Launcher installer.

## What the Launcher changes on the S-4

Everything the Launcher and its apps change, and how each change is undone. Removing an app undoes its own changes;
the [removal stick](#removing-the-launcher) undoes all of them. Your samples, projects and the S-4 app's files are
never changed.

| What | When | Undone by |
|---|---|---|
| `/opt/launcher`: the Launcher, its apps, their settings and logs | Always | Removing the Launcher |
| `/etc/init.d/S30s4`, the script that starts the S-4 app, replaced so the menu starts first (the original is kept) | Always | Options › Restore factory boot |
| Boot services in `/etc/init.d`: Audio Routing (keeps the routing), Hotkeys and Encoders (listens for chords), MIDI Routing (only does anything while Bluetooth is on), Sample Server (only stops sharing at shutdown) | While each app is installed | Removing the app; skipped in safe mode (CTRL) |
| A library loaded into the S-4 app when it starts, for hotkeys, messages and the task switcher inside it (no file of the S-4 app is changed) | On by default; turn off in Hotkeys and Encoders | Turning it off, or removing the app |
| `/opt/s4-knobs`: a library loaded into the S-4 app for the encoder curves, and their numbers | While Hotkeys and Encoders is installed; does nothing while both curves are off | Removing the app (kept if the separate patch is installed too) |
| A second library loaded into the S-4 app, to add Bluetooth MIDI to its MIDI input | While Bluetooth is on in MIDI Routing | Turning Bluetooth off, or removing MIDI Routing |
| `config.txt` on the S-4's boot partition: a line commented out, or added, each marked so it can be undone exactly | Bluetooth on (MIDI Routing), USB audio click fix (Audio Routing) | Turning the setting off, or removing the app |
| `/usr/bin/msd` (USB mass storage) wrapped so apps can act around it (the original is kept as `msd.factory`) | While Sample Server is sharing, or the click fix is on | Stopping that; the original comes back by itself |
| Audio connections and the USB audio bridge | Only the channels you set in Audio Routing; the bridge for USB audio interfaces is improved by default | Audio Routing's settings, or removing it |
| The kernel's file server (`ksmbd`) and a network announcement | While Sample Server is sharing (off after every restart) | Stopping sharing |
| Wi-Fi networks in `/persistent/wpa_supplicant.conf` (a backup of the original is kept) | When you add or forget a network, or fill in Wi-Fi in the installer | Forgetting the network in Wireless Setup |
| An SSH key for `root` | Only if you put an `authorized_keys` file on the install drive | Removing it from `/persistent/authorized_keys` |

## Removing the Launcher

- **From the menu:** **Options › Restore factory boot** puts back the S-4's own start-up, so the S-4 app starts
  directly as it did before. Removing an app (MOD + HEXAGON in the menu) also undoes everything that app changed, such
  as Bluetooth or the USB audio click fix.
- **With the removal stick** (`launcher-remove-vX.Y.Z.zip` on the [Releases page](https://github.com/desolationjones/s4launcher/releases)): takes the Launcher and all
  its apps off the S-4 completely, even if the menu doesn't work. Unzip it onto a FAT32 USB drive and plug the drive
  into the running S-4. If the S-4 doesn't start properly, switch it on while holding CTRL first (recovery mode, with
  nothing from the Launcher running), then plug in the drive. Your samples, projects and Wi-Fi networks are kept; the drive gets a log, and a report of the
  S-4's state that you can attach to a bug report.

An update of the S-4's own system (S-4 OS) replaces the Launcher too; install it again afterwards with the USB drive.

## Troubleshooting

- **The S-4 app doesn't start after the menu, or starts without sound:** a USB audio interface plugged in at
  power-on can do this. Unplug it and restart, then turn on **Keep S-4 sound cards first** in Audio Routing.
- **Nothing happens when the drive is plugged in:** the drive must be FAT32 with `s4diagnostics` at its top level.
  Look at `launcher-install.log` on the drive.
- **The Launcher log** (Options › Log) records what the menu and the installer did. The S-4 has no clock battery, so
  times start at 1970 until it gets the time from a network.
- **The S-4 doesn't show up on the network:** it must be on the same Wi-Fi as the computer (Wireless Setup), and
  Sample Server must be on. Connect with the address shown on its screen if it isn't listed under Network.
- **Bluetooth MIDI doesn't connect:** check that MIDI Routing shows Bluetooth **on** (a restart is needed after
  turning it on), switch Bluetooth MIDI on at your device, and try MOD + TRIANGLE (Reconnect).

## How it's made and tested

So you can decide for yourself whether to install it:

- **Made with AI.** The Launcher and its apps were written with Claude (Anthropic's AI model) as the main programmer,
  directed and tested by one S-4 owner, and every change was tried on a real S-4. The commit history says so
  (`Co-Authored-By: Claude`).
- **Tested on one S-4,** running S-4 OS 2.2 (system build Buildroot 2025.08.3-g4e15f7c7f), mostly over SSH: screen grabs, a virtual keyboard,
  and recordings of the audio compared with and without the Launcher, plus hands-on use of the panel. What was
  tested, and what wasn't yet, is listed in [NOTES.md](NOTES.md#build-and-test).
- **Not tested:** other S-4 OS versions, other S-4 units, battery life with Wi-Fi and Bluetooth in use, and some
  physical-button paths listed in NOTES.md. A Torso update to the S-4 OS removes the Launcher; reinstalling it on a
  newer OS than the one above hasn't been tested.
- **Designed to be undone:** each change is listed in [What the Launcher changes](#what-the-launcher-changes-on-the-s-4),
  apps change nothing until you turn their features on, and the removal stick takes everything off.
- **Problems found during testing** are written up in NOTES.md with their cause and fix. One example: Sample Server
  sharing at power-on locked up the S-4's networking (a kernel deadlock), which is why sharing now never starts by
  itself.
- **Open source** (MIT; parts that use GPL libraries say so), so anyone can read exactly what it does.

## For developers

- [DEVELOPING_APPS.md](DEVELOPING_APPS.md): how to write an app for the Launcher, and the style guide that keeps all
  apps working alike.
- [NOTES.md](NOTES.md): how the Launcher and its apps work inside, how to build and test them, and what has been
  tested.
- [docs/app-format.md](docs/app-format.md): the package format reference.
- [docs/platform-notes.md](docs/platform-notes.md): findings about the S-4's own system.
- [ROADMAP.md](ROADMAP.md): ideas and planned work that aren't built yet.

## License

MIT (see [LICENSE](LICENSE)). Torso and S-4 are names of Torso Electronics, used here only to say which device this
is for. The Launcher runs alongside the S-4's own software but contains none of it.
