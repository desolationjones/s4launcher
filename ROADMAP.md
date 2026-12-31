# Roadmap

Ideas and planned work that aren't built yet, with what is known about each. Nothing here is promised or scheduled.
When an item is built, move what was learned to [NOTES.md](NOTES.md) and remove it here. Unfinished code lives on
`wip/*` branches (see NOTES.md, "Work in progress").

## Controls

### Alternative inputs: keyboard, gamepad, MIDI

**Status:** idea; not started.

Let a USB keyboard, a gamepad or a MIDI controller stand in for the front panel's buttons and encoders, in the S-4 app
as well as the Launcher's apps.

How it could work:
- The input service already lets other programs press panel buttons (`hold`, see `docs/app-format.md`), each with its own
  held buttons, and whichever program reads the panel (s4ui apps, or the S-4 app through `libs4hook.so`)
  applies them to its 6-byte SPI reads. A new daemon (for example `inputd`, as a boot service like `hotkeysd`) reads
  the other devices and injects through the same path. The S-4 app needs no change.
- **Encoders:** built in Launcher 1.5.3 (`turn`, see `docs/app-format.md`). The original plan: injection only held bits down.
  The select encoder is two quadrature bits (A, B) in the same 6
  bytes, so a turn means stepping the A/B pattern over successive reads. The mirror would get a small queue of encoder
  steps rather than a fixed mask. P1–P8 are in the same read; turning them this way works, with exact steps up to about
  15 per second (NOTES.md, "Encoders in the S-4 app").
- **Keyboard and gamepad:** read `/dev/input/event*` (evdev) directly; there's no libinput or udev on the S-4. Hot-plug
  by watching `/dev/input` (mdev creates the nodes). Gamepads: buttons to shape buttons, D-pad to select, sticks or
  shoulder buttons to encoder steps.
- **MIDI controllers:** map notes and CCs to buttons and encoders (relative CC modes for endless knobs). They can arrive
  on the DIN input, USB, or BLE (`ble-midid`). Messages used for control should be taken out of what the S-4 app
  hears. That's the same hook feature as "Filtering incoming MIDI" below.
- **USB devices** need the S-4's USB port in host mode, as Audio Routing's external interfaces do. In gadget mode
  (connected to a computer) only BLE MIDI would work.
- **Mappings:** a Launcher app ("Controllers") with a learn mode: press a key or move a control, then press the panel
  control it should act as. One profile per device, saved in the app's data. s4ui apps already read USB keyboards
  directly (arrows, Enter, Esc, F1–F4); the daemon must not double them, for example by injecting only while the S-4
  app is in front.

Open questions: the panel's held-button chords (MOD + shape, CTRL combinations) and long presses need timing that a
key press doesn't have. Hold keys map naturally, but MIDI notes may need a "hold while the note is on" rule.

## MIDI Routing

### Ableton Link as a sync source

**Status:** evaluated 2026-12-06, looks feasible. On `wip/midi-hub` as the Link Clock app 0.1.0 (2026-12-20):
`link-clock` drove the S-4 app's clock from a Link peer on a Mac (24 PPQN at 100 and 140 BPM, start on the bar, stop,
nothing lost), through the MIDI hub's clock-owner interface, and starts again by itself after a reboot. Checked by
ear: the S-4 follows LinkHut's tempo and tempo changes, starts on the bar and stops. After a router restart, Link
found its peer again with the S-4 on 2.4 GHz and the Mac on 5 GHz. The interface below was the plan; Link Clock is its own app instead of part of MIDI Routing, because
it is GPL (it links Link).

Join a Link session over Wi-Fi and turn its tempo, beat and start/stop into MIDI clock for the S-4 app. Live isn't
needed: Link is an open library, and many other apps and devices join the same session.

How it would work:
- A small program in MIDI Routing (like `ble-midid`) joins the Link session and keeps Link's shared beat timeline.
- A real-time thread (`SCHED_FIFO`; the S-4's kernel is PREEMPT_RT) sends MIDI clock (`0xF8`, 24 per beat) at the
  times the timeline gives. The clock goes through the same path as BLE MIDI: the `@s4-midi-inject` socket of
  `libs4midi.so`, into the DIN or USB input. Real-time bytes can go anywhere in the stream, so they aren't held back
  until a message ends. The S-4 app is set to follow external clock.
- Clock ticks are made on the S-4 from Link's timeline, so Wi-Fi jitter doesn't reach the clock. Link filters the
  network timing itself.
- Start/stop sync (Link 3 and later): when a peer starts, send Start (`0xFA`) at the next bar (Link's quantum, default
  4 beats) so the S-4 lands on the downbeat. Send Stop (`0xFC`) when a peer stops.

Licence: Link is dual-licensed, GPLv2+ or a proprietary licence from Ableton (link-devs@ableton.com). Under the GPL, the
Link program and its source are released under GPL-2.0-or-later. That works next to the MIT code, as Sample Server
already does with the GPL `ksmbd-tools`. Read Link's `LICENSE.md` for any rules about the "Ableton Link" name before
using it in the interface.

Library: C++, header-only (`include/ableton/Link.hpp`), needs `asio-standalone` (a git submodule of the Link repo).
Builds on Linux with GCC 10+ or Clang 13+ and CMake 3.18+, so it should work in the trixie toolchain image. aarch64
isn't listed but should be an ordinary Linux build. Latest stable 4.1.1 (5.0 is in beta as of 2026-11).

To solve:
- **Latency:** the S-4's audio comes out about 11 ms after the clock arrives (JACK 256 × 2 at 48 kHz), plus whatever
  the S-4 adds internally. Send ticks that much early, with a timing offset setting to trim it by ear. Link's guidance:
  add the output latency to the host time before asking Link for the beat.
- **Two clocks:** the Link clock is mixed into the DIN or USB input. If a real clock arrives there too, the S-4 gets
  both. Warn about it, or let the hook drop the real clock while Link is on (see filtering below).
- **Answered:** the S-4 app follows tempo changes and Start from MIDI clock by ear against LinkHut.
- **Network:** discovery uses UDP multicast (224.76.78.75:20808), and that is the weak point. On the test network it
  worked once, then after a power-down the S-4 and the Mac got none of each other's multicast (0 of 100 packets
  either way, on 2.4 GHz and on the same 5 GHz radio), while unicast worked, until the router was restarted. The screen must say when no peers are
  found that the router may be filtering multicast (IGMP snooping), and the S-4 being on 2.4 GHz while everything
  else is on 5 GHz makes it worse on some routers (see Wi-Fi region under System).

Interface: on the MIDI Routing screen, Link on or off, the bar length that starts align to, the timing offset and
start/stop sync. It also shows the session's tempo and how many apps are in it. Hotkey actions: Link on / off, start
/ stop.

Later: the S-4 setting the tempo for the session. That needs the S-4's own MIDI clock output, which the hook could read
from the app's writes.

Testing without Live: build the Link repo's LinkHut example on the Mac (`cmake` with Xcode). It's a Link peer with
tempo, start/stop and a metronome click. Free iPhone apps that support Link work too.

### Filtering incoming MIDI

`libs4midi.so` sees every read of the S-4 app's MIDI inputs, so it could drop or remap messages before the app gets
them: by channel or by type (clock, notes, CC). Set aside for a later update.

### BLE MIDI output

BLE MIDI is input only: the S-4's MIDI output doesn't go to BLE. The GATT client in `ble-midid` would write to the MIDI
characteristic, and the hook would capture the app's MIDI writes. Set aside for a later update.

### More than one BLE device

`ble-midid` connects to one BLE MIDI device at a time.

## Audio

### Chains with plugin slots (replacing Audio Routing's table)

**Status:** idea; not started.

Replace Audio Routing's fixed table (`out N PORT` / `in N PORT`) with chains in the style of Audiobus: **source →
slot → slot → … → destination**. Each slot holds a plugin (effect, analyser, utility) that can be bypassed. A chain
with no slots is today's direct route, so existing `routing.conf` files convert one-to-one.

Approach:
- **Sources and destinations** are JACK ports, as now: the S-4 mix and the track outputs, USB from the computer, the
  codec inputs, an external interface through the bridge, and on the other side USB to the computer, the codec
  outputs and the S-4's track inputs. Check whether the S-4 app connects `trackN:out` to `mix:in` through JACK. If so,
  chains can also be per-track inserts before the mix, not just on the edges.
- **Plugin host:** LV2 is the realistic plugin format on Linux/aarch64. `mod-host` (from MOD Audio: headless, JACK,
  LV2, controlled over a TCP socket, built for aarch64 pedals) fits well: one process hosts every slot, and its
  commands map directly to add, remove, connect, bypass, parameter and preset. The alternative is a small host of our
  own on `lilv`, which is more work but keeps the S-4 app's JACK graph under our control. Carla is too heavy here.
- **The routing service** (`audio-routing-service`) keeps wiring the graph and already puts it back when the S-4 app
  reconnects. It would also start the host and load the chains. Keep its rule: a fresh install changes nothing.
- **Plugins as packages:** LV2 bundles installed as Launcher packages (for example a "Plugins: basics" pack with an EQ,
  compressor, delay, reverb and tuner from GPL/ISC projects such as x42 and Dragonfly), each with its licence. Only
  plugins without a custom UI are usable, since there's no X server (`wip/sonobus` aside).
- **Editing on the panel:** a generic editor that lists a plugin's parameters, with P1–P8 for the eight on the current
  page, plus presets per slot and per chain. Hotkey actions to bypass a slot or switch chain presets, like Audio
  Routing's slots and prompts now.

Constraints:
- **CPU:** the S-4 app's own DSP load comes first. JACK runs 256 frames × 2 at 48 kHz (5.3 ms per cycle), and one slow
  plugin causes xruns for everything. Measure with the CPU meter (see System) before choosing a slot budget. Consider
  running the host at a lower real-time priority than the S-4 app, with a load guard that bypasses slots on xruns.
- **Latency:** plugins in the same JACK cycle add none, except ones with lookahead. Report what each plugin adds.
- **Sync:** tempo-synced effects (delays) want the S-4's tempo, from MIDI clock or Ableton Link (see MIDI Routing).

### Wireless audio streaming

SonoBus works on the S-4 (`wip/sonobus`), but setting up a connection with the panel was too awkward. Streaming audio
was tabled for now. Revisit with a simpler way to connect, for example fixed peers or a group name typed once.

## System

### Wi-Fi region (5 GHz)

**Status:** built in Wireless Setup 1.2.0 on `wip/midi-hub` (2026-12-20): the region is applied at boot and survives
a reboot. Still to do: the country picker. The plan as written:

The S-4 ships without `regulatory.db`, so the kernel stays on world rules (`00`) although `wpa_supplicant.conf` says
`country=US`, and the S-4 joins only 2.4 GHz. The kernel already trusts wireless-regdb's signing keys (`wens`,
`sforshee`), so the official signed file is enough, without touching the root filesystem:
- ship `regulatory.db` and `regulatory.db.p7s` (wireless-regdb, kernel.org; ISC licence) in `/opt/launcher/firmware`;
- at boot, before Wi-Fi connects: `echo -n /opt/launcher/firmware > /sys/module/firmware_class/parameters/path`,
  then nl80211 `RELOAD_REGDB` and `REQ_SET_REG` with the country from `wpa_supplicant.conf` (the S-4 has no `iw`:
  `apps/wifi-setup/src/s4-regdom.c` does both in ~150 lines);
- Wireless Setup: a country picker (it's a legal setting: wrong values can use channels that aren't allowed).
- Done: a per-network "2.4 GHz only" option (MOD + SQUARE), because the test router's 5 GHz radio passed no
  multicast between its clients, which broke Link once the S-4 could use 5 GHz.

Tested: the country became `US` and the S-4 joined the router's 5 GHz radio (channel 149). Changing access point
while connected left `brcmfmac` stuck refusing scans ("Connecting: status (7)") until `wpa_cli disconnect` +
`reconnect`, so apply the region before the first connection.

### Pi Utilities (managing the CM4)

**Status:** idea; not started. Facts below are from this S-4 (2026-12-06).

One Launcher app for looking after the S-4's computer: storage, a restore point, overclocking and a CPU meter. Every
step that writes to disk or `config.txt` asks first through `s4-overlay` and logs what it did.

**Storage layout** (MBR): `p1` `/persistent` (FAT, 32 MB), `p2`/`p3` boot slots (64 MB each, chosen by `autoboot.txt`
with `tryboot_a_b=1`), extended `p4` holding `p5`/`p6` root file systems and `p7` `/factory` (1 GB each), and `p8`
`/data` (a 4.8 GiB partition holding a 4.1 GiB FAT32 file system, 85% full). This eMMC is **29 GiB, and about 21 GiB after `p8` is unallocated**. The factory
`factory-reset` recreates `p8` ending at sector 15269887 (written for an 8 GB eMMC), so units may differ: read the
real size each time.

- **Expand `/data`:** grow the extended `p4` and then `p8` to the end of the disk (`parted resizepart`; `parted` and
  `fatresize` are on the S-4 already), then grow the FAT32 file system with `fatresize`. `/data` must be unmounted,
  so stop the S-4 app (and Sample Server) first, as USB mass storage does. It must stay FAT32: the factory
  `migrate-filesystem` treats anything else as needing migration, and mass storage exports the partition as is. A
  factory reset shrinks it back to the factory size (and erases it anyway). Do a backup of `/data` first, offered by
  the app, to a USB drive or over Sample Server. Power loss during the resize can corrupt the file system, so refuse
  to run on battery or below a charge level, if the battery level can be read.
- **Check and repair:** `fsck.fat` for `/data` and `/persistent` (unmounted, with a read-only check first and a summary
  of what a repair would change), and `e2fsck -n` for the root file systems. Scanning for bad sectors (`badblocks`) is
  of little use on eMMC, whose controller remaps blocks itself. Instead show the eMMC's own wear estimate:
  `/sys/block/mmcblk0/device/life_time` (`0x01 0x01` = 0–10% used here) and `pre_eol_info` (`0x01` = normal).
- **Restore point:** copy the booted slot (boot partition plus its root file system) to the other slot, fix the
  copy's `cmdline.txt` `root=` and its `fstab`, and make it bootable as a fallback (the factory has
  `set-boot-partition`). It includes the Launcher and its apps, since they live on the root file system. Note that the
  next S-4 OS update writes to the inactive slot and replaces the restore point. Say so in the app, and show the date
  of the restore point. A backup of both slots and `/persistent` to a USB drive as an image is the sturdier option.

**Overclocking:** the CM4 runs at 1.5 GHz with the `performance` governor (about 43 °C idle). Raise `arm_freq` (1.8
to 2.0 GHz), with `over_voltage` as needed, in the booted slot's `config.txt`. Use the same marked-line editing as
MIDI Routing's `btmode.sh`, with a backup and an exact undo. To be safe, try it with the Pi's one-shot `tryboot`
on the restore-point slot: if it doesn't boot, a power cycle returns to the normal slot. Keep it only after the S-4
has run for a while without xruns or throttling. Watch heat inside the case (the CPU meter's temperature), battery
life, and whether the S-4 app's audio stays clean. Offer a few named levels rather than raw numbers.

**CPU meter:** per-core CPU from `/proc/stat`, temperature from `/sys/class/thermal/thermal_zone0/temp`, frequency from
`cpufreq`, and throttling, if the firmware's `get_throttled` is exposed (there is no `vcgencmd`). JACK's DSP load and
xrun count come from `jack_cpu_load()` through a JACK client. `audio-routing-service` is one already, without audio
ports. Show it on the app's screen, and as a Hotkey action that shows a toast such as "CPU 34% · DSP 41% · 52 °C ·
1.5 GHz". An optional small corner meter could stay on the overlay plane, refreshed once a second over the S-4 app.

Order: the CPU meter first (cheap, and needed for plugin chains and overclocking), then checks and the restore point,
and expansion and overclocking last, since they depend on the restore point.

## Sample Server

Still to test: Windows File Explorer, a real USB mass-storage session while sharing, and Audio Routing's mass-storage
step through the new hook. Possible additions: show who is connected; a read-only option.
