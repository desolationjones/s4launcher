# Development notes

How the Launcher and its apps work inside, how to build and test them, and what has been tested. For using them, see
[README.md](README.md); for writing a new app, [DEVELOPING_APPS.md](DEVELOPING_APPS.md). Findings about the S-4's own
system are in [docs/platform-notes.md](docs/platform-notes.md), and the package format in
[docs/app-format.md](docs/app-format.md).

## Repository layout

| Path | |
|---|---|
| `src/` | The Launcher (`Launcher.cpp`), the package catalog (`Packages.cpp`), `s4-overlay` (`Overlay.cpp`) and the S-4 app hook (`Hook.cpp` → `libs4hook.so`) |
| `lib/` | `s4ui`, the static library every app links: display, canvas and FreeType text, the front panel and LEDs, USB keyboards, footer, dialogs, on-screen keyboard, the overlay/panel-mirror protocol (`Overlay.h`) |
| `apps/<id>/` | One folder per app: `app.sh` (manifest), scripts, `init.d/` boot services, `src/` |
| `knobs/` | Encoder curves: the library, its installer `s4-knobs`, and the standalone USB patch (`usb/`) |
| `scripts/` | What goes on the S-4: `install.sh`, `uninstall.sh`, `S30s4` (the boot script), `launcher-pkg`, `launcher-ctl`, `s4diagnostics` (the USB autorun stub) |
| `tools/` | `make-usb.sh`, `make-app.sh`, `make-knobs.sh`, and test tools (`s4keys`, `drmgrab`, `jackpeak`) |
| `toolchain/` | The arm64 build container (`dbuild`) and `check-compat` |
| `docs/` | Package format, platform notes, the README that goes on the USB drive |

## Bundled apps

Every app in `apps/` is bundled with the Launcher: `tools/make-usb.sh` assembles each one with `tools/make-app.sh`
(build once, then `NO_BUILD=1 make-app.sh ID OUTDIR` per app). Its `NOT_BUNDLED` list holds exceptions, used only
after agreeing to keep an app out. An app's binaries must be listed in `make-app.sh`'s `case`, or the app brings a
`build.sh`. `tools/make-app.sh ID` alone builds `dist/apps/ID/`, a package to install or update from a USB drive's
`apps/` folder.

The installer installs each bundled app once and afterwards only updates it, so an app the user removed stays removed
(`/opt/launcher/bundled.list`). It skips a Launcher version that is already installed, so a change to the bundle needs
a new Launcher version (`VERSION`).

Internals of the smaller apps:
- **Wireless Setup** stores networks in `/persistent/wpa_supplicant.conf` (survives OS updates) through
  `apps/wifi-setup/wifi.sh` (`scan`, `saved`, `add SSID [hidden]` with the password in `$WIFI_PASS`, `forget`, `apply`, `status`).
  The screen runs every `wifi.sh` call on a worker thread (one at a time) and shows a dialog CIRCLE cancels, so a stuck
  `wpa_cli` can't freeze it (1.1.0); Sample Server's screen does the same with `sample-server-ctl`. `wpa_cli` prints
  SSIDs escaped (`\xNN` for every byte outside printable ASCII); `wifi.sh` decodes them in `scan` and `status`, or
  names like an iPhone's "Name’s iPhone" were saved as the escaped text (and their key derived from it) (1.2.0).
  Wi-Fi region (1.2.0): the S-4 has no `regulatory.db`, so the kernel ignored the config's `country=` and used world
  rules (`00`, no 5 GHz on most channels). The package carries the signed wireless-regdb file (`regdb/`, ISC; the
  kernel trusts its `wens` key and checks the signature), and `S20wifi-region` (before `S21init` starts
  `wpa_supplicant`) runs `region.sh apply`: it points `/sys/module/firmware_class/parameters/path` at `regdb/` for the
  moment of nl80211 `RELOAD_REGDB`, puts the path back, then `REQ_SET_REG` with the config's country, through
  `s4-regdom` (`src/s4-regdom.c`; the S-4 has no `iw`). `wifi.sh apply` runs it too. Changing access point while
  connected once left `brcmfmac` refusing scans ("Connecting: status (7)") until `wpa_cli disconnect` + `reconnect`,
  which is why the region is applied before the first connection. Band (1.2.0): `wifi.sh band SSID any|2.4` sets or
  removes the network block's `freq_list` (channels 1-14); `add` keeps it, `bands` lists it, and the screen toggles
  it with MOD + SQUARE. `freq_list` alone does nothing lasting: the chip's firmware picks the access point itself,
  when joining and when roaming, and went back to 5 GHz after a restart. So `region.sh band` (at boot, before the
  first connection, and on `wifi.sh apply`) sets the firmware's own band (`WLC_SET_BAND` through brcmfmac's nl80211
  vendor command, `s4-regdom band`) while any saved network is limited (1.2.1). It is one setting for all networks.
  Turning off firmware roaming (`roam_off`) isn't enough: the first join still chose 5 GHz.
- **Link Clock** (`apps/link-clock`, 0.3.3, `wip/midi-hub`): `link-clock` joins an Ableton Link session and drives the
  S-4 app's clock through the MIDI hub (`S4MidiClient.h`): it owns the clock, sends 24 PPQN `F8` on Link's timeline
  (also while stopped, so the tempo shows), Start on a bar line of the session and Stop from Link's start/stop sync;
  with "follow" the S-4's own Start/Stop (from the output tap) starts/stops the session. It links Link (GPL-2.0+, so
  `link-clock` is GPL; the rest stays MIT), so `build.sh` fetches Link 4.1.1 and builds it outside CMake and the
  package carries `licenses/`. `link-clock-ctl on` registers `link-clock` as a hub user, turns Wi-Fi power saving off
  (it drops the multicast Link discovers peers with), and starts the service; `S42link-clock` starts it at boot if it
  was left on (`data/link-clock/link.conf`). Status: `/tmp/link-clock.status` (peers, tempo, playing, `hub=0` when
  the S-4 app doesn't have the hub yet), log `/tmp/link-clock.log`. Link discovery is UDP multicast (224.76.78.75):
  routers that filter it leave Link with no peers; the screen says so. Two traps found on the test router (0.1.1):
  with IGMP snooping, a group joined before Wi-Fi finished connecting (boot) or before a reconnect is never
  announced again (Linux reports on join and on queries only), so `link-clock` turns Link off and on, which rejoins,
  5 s after the network changes and every 30 s while it has no peers; and its 5 GHz radio passed no multicast
  between two of its clients at all (S-4 and Mac both on it: 0 of 100 packets either way, rejoined or not), while
  S-4 on 2.4 GHz and Mac on 5 GHz worked, hence Wireless Setup's 2.4 GHz option. The ctl's actions show
  `s4-overlay` toasts (Hotkeys, task switcher); the screen sets `LINK_QUIET=1`.
  Start goes out just before the bar line's own clock tick, because the first `F8` after `FA` is beat 1 (before
  0.2.0 it came one tick late, 21 ms at 120 BPM).
  The S-4's own Play button starts it at once, wherever the session's bar is, and from beat -2, -1, 0, 1 or 2 depending
  on its state, with or without external clock: from -2 it sounds the first hit for about 0.25 s, is silent for two
  beats, then plays (measured on the JACK ports `clock:out_1` = position in the beat, `clock:out_2` = beat number). A
  MIDI Start always begins at beat 0. So while the S-4 is stopped, Link Clock claims PLAY from the input service and
  sends Start on the session's next bar line; Play again before that cancels (0.3.0). It claims only while SYNC IN and
  Start/Stop are on (`/data/settings.json`), and if a Start gets no answer within 1.5 s it passes the press on
  and leaves the button alone. Without the service or the hook it answers the S-4's own Start (seen on the output tap)
  with Stop, within about 6 ms, which can be heard as a click. The S-4 sends clock only while it plays, but also single
  ticks while stopped (after MOD + PLAY), so two close together count as playing and 1 s of silence as stopped.
  With SYNC OUT off it sends nothing, so Link Clock reads the light of the Play button from the light controller instead
  (`/dev/i2c-6`, chip 0x33, `PlayLight`), only while the input service says the S-4 app is in front. The light is steady
  while stopped and fades once per beat while playing. The fade stretches with the tempo: the longest steady stretch
  seen while playing was 0.14 s (30 and 120 BPM, also with other buttons held). Stopped means steady for 0.4 s plus a
  tenth of a beat, or 0.13 s plus that right after a press of Play. When the tempo drops, the S-4 waits for the slower
  clock and the light freezes mid-fade for up to a beat (1.5 s from 120 to 40 BPM), which first looked like a stop and
  stopped the session. So it has to be steady at the level it had when last stopped, or for 3 beats more at another
  level or after a tempo drop. That takes 0.2 s, so a press of Play alone (from the input service) stops the Link session
  at once and the light only checks it; if the S-4 still plays 0.4 s later it is sent a Stop.
  Phase, measured on the S-4 at 120 BPM against a second Link instance there (JACK ports, light, hub tap): with the clock
  sent on Link's beat, the S-4's beat reaches the audio output 11.8 ms late (10.7 ms is JACK's playback latency, 2 x 256
  frames). So Link Clock sends everything 10 ms early (`--lead`, or `lead=MS` in `link.conf`), which gives 0.0 ms on
  average (-3.2 to +1.9). The converter's own delay isn't included. The S-4's MIDI clock output then runs 7.5 ms before
  Link's beat, as it leaves about 2 ms after the clock comes in and doesn't wait for the audio. The Play light lags the
  beat by about 30 ms (18 to 47), so it is only used for playing or stopped, never for timing. Without peers it
  puts Link's bar line 30 ms later instead of waiting. The S-4 repeats a Start it receives on its output, at
  once or beats later (two beats seen), so timing can't tell the repeat from the button: a Start counts as its own
  only if it was stopped (its Play button sends Stop while it runs). With a time limit instead, 0.2.1 stopped and
  restarted the S-4 every bar (0.2.2).
  With LINK AUDIO BRIDGE's Link app installed (`apps/link`), Link Clock steps aside while that app syncs: the ctl
  refuses when `data/link/midi.enabled` exists (its tempo sync is on), and a running `link-clock` releases the clock
  and pauses while `/tmp/s4-link.clock-owner` is fresh.
- **Terminal** runs `/bin/sh -l` on a pty with a VT102 emulator (`apps/terminal/src/Vt.cpp`).
- **Hotkeys and Encoders** (id `hotkeys`) turns hotkeys inside the S-4 app on with `/opt/launcher/hook.enabled` (set on first install).

## Encoders in the S-4 app

Measured on OS 2.2.0 (2026-12-30) by forcing P5 and P8 line by line through the panel mirror (`inject` pulls a line low,
`capture` holds it high, waiting for the next panel read after each change) while reading the parameter in the app's
memory. Same results with the transport stopped and playing.
- The panel is read every 0.5 ms (99% within 2.7 ms, longest seen 3.3 ms).
- One step (0.001 of FEEDBACK's and DECAY's range) per 4 line changes, counted from where the knob stood when the app
  started: from there the first change back counts at once, forward the 4th. There is no fixed edge (an earlier note
  said so). The knobs rest in all four line states, so they don't seem to have clicks; `Panel` counts 2 changes as one.
- The app accelerates by "heat", kept per knob and regardless of direction: a count moves floor(1 + heat) steps and adds
  6.25; heat drains by 0.106 per ms. Jumps reach at least 60. This gives nearly every single jump from 8 to 58 ms per
  cycle, evenly spaced or in bursts. At a steady speed above 17 cycles per second the heat never stops growing.
- So steps are exact when cycles are at least 64 ms apart (16 ms per line change; about 15 steps/s): 325 of 325 steps.
  A cycle every 56 ms keeps the heat where it is, so a chosen gain can be held.
- Both lines changing between two reads is ignored. One line changing (a careless block or release) costs at most one
  step. Hiding a knob properly means keeping the app's own line state and continuing from it.
- `inject` keeps its mask after it expires: extending `injectUntilMs` without clearing it presses the old buttons again.

### Encoder curves

`knobs/src/Knobs.cpp` (`libs4knobs.so`, with `lib/Feel.h`) changes how the encoders feel without touching the app. It
reads the real turns, works out from the turning speed how many steps they are worth, and gives the app line changes of
its own: always 4 in a row (one count, wherever the app counts), started when the app's next jump, from the same heat
model, fits what is still owed. Turning back drops what is still owed. Large amounts settle in up to 0.35 s, as big jumps
have to cool down first.
- **One component, two packages.** Hotkeys and Encoders (`knobs/` in its package) and the standalone patch
  (`tools/make-knobs.sh` → `dist/s4-encoder-curves-vVERSION.zip`) both install to `/opt/s4-knobs` with `knobs/s4-knobs`,
  each marked by an `owner.*` file. The newer library stays, the settings are kept, and the folder goes with its last
  owner. So there is one library and one `knobs.conf`, and curves can't be applied twice (`s4knobs_owner` in the library
  guards against that as well). A change to the library needs a new `knobs/VERSION`.
- **Loading.** With the Launcher, its S-4 entry puts the library first in `LD_PRELOAD`, so `libs4hook.so`'s mirror sees
  the real turns. Without it, the patch adds one marked line to the stock `S30s4`, and to the Launcher's saved copy
  (`S30s4.factory`) if there is one, so "Restore factory boot" keeps the patch. On a Launcher before 1.5.2 it links the
  library in `/opt/launcher/hooks/`.
- **Settings** (`knobs.conf`): `params = on|off SLOW FAST SLOW_AT FAST_AT MAX_JUMP`, and the same for `main`. The library
  picks up a change within a second. Also `s4-input feel [params|main on|off|NUMBERS]`, and `s4-knobs set`. The limits are
  in both `valid()` (Feel.h) and `check` (s4-knobs). The app installs with both off, the patch sets what its
  `s4diagnostics` says each time the drive is plugged in, and its uninstaller turns both off.
- `tools/test-knobs.sh` runs the real installers in containers in every order: patch, app, both ways round, Launcher
  removed, older Launcher, newer library, bad numbers, damaged drive.
- Measured on the S-4 (P5, P7; 1.5 to 10 cycles per second and up to 40): within 2 steps of the prediction, up and down.
- After a fast turn, a leftover part of a step is dropped, so that the next slow click counts.
- **Main knob:** the app uses the same rule for the
  volume on MIX (about 0.09 dB per step at -24 dB) and the tempo (1 BPM per step), one click being one cycle. Ten clicks
  at 20 ms each gave 23 dB and 192 BPM; with `1 6 8 30 25` they give 5 dB and 54 BPM. Lists move one item per click at
  any speed, and a shaped knob would lose items there. So the shape only applies while the picture shows the metronome
  next to the tempo, or the symbol of MIX (`lib/S4Screen.h`: looked at every 80 ms, under 1% of a core). The
  button lights can't tell: a page's light stays on in its file browser. Not checked: the page symbols with SYNC IN on.
- `tools/test-feel.cpp` checks the curves against a model of the app. Only the S-4 app is affected, not s4ui apps. Parameters
  that pick from a list (SCALE) don't speed up in the app, so with a curve they move less than intended on fast turns.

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
A mass-storage hook (`launcher-msd replace audio-routing usbmode.sh`, see *USB mass storage hooks*) makes choosing USB
mass storage restart the S-4 in gadget mode for one session; after eject the boot service switches back to xHCI and restarts. It also turns on *Keep S-4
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

## Input service

`s4-input daemon` (`src/Input.cpp`, Launcher 1.5.0) lets apps watch, claim and press panel buttons without undoing each
other; rules and protocol are in `docs/app-format.md`. The Launcher starts it (a second one exits, as the socket is
taken), and it stays when the Launcher ends. It is the only writer of the claims and held buttons in
`/dev/shm/s4-input` (`lib/Input.h`); the `Reader` in the program in front applies them on every panel read, inside
`publishPanel`, and never waits for the service. Presses come back through a ring of events and a futex.
- The service writes a heartbeat every 250 ms. After 1.5 s without it the reader drops all claims and held buttons, so
  the panel works if the service hangs or dies. Nothing restarts it before the Launcher menu runs again; clients
  reconnect.
- Prompts and the task switcher still use the `capture` mask of the overlay (one owner, with a lock), which counts as
  the step above claims. `/dev/shm/s4-overlay` is unchanged because apps built with an older `s4ui` recreate it; for the
  same reason such an app in front ignores claims.
- `s4-overlay inject` goes through the service. The old `inject` mask has one slot: two programs overwrite each other.
- The program in front is named after `/proc/self/exe`: the S-4 app's process name becomes `GUI`.
- **Turning** (1.5.3): turns are counted in line changes, 4 to a step (`lib/Encoders.h`). `Reader::turns()` decides per
  line change (P1..P8) or click (select knob) who gets it. A claimed knob's lines stand still for the app in front and go on
  from there later: P1..P8 rest in any state, so jumping back to the real one could count as a step. Sources carry running
  totals; the reader takes the difference from the last table, and a client that has gone stays in the table for 0.2 s.
- Sent turns aren't made from panel lines in the reader. s4ui apps get turn events. The S-4 app's hook hands them to
  `libs4knobs.so` (`s4knobs_turn`), which makes them with its heat model but past the curves (without it, the hook does so
  itself). By default one count at a time, each when the heat is gone. In jumps (`fast`), SCALE fell short: +4 gave
  DORIAN, 4 single steps LYDIAN. So parameters that pick from a list move one item per count, like menus. Measured on
  the S-4 (jumps): 100 steps of a track level at once and one by one gave the same -4.042 dB, and back 0 dB; tempo 25 up
  gave 120 to 145 and back; 4 clicks in the CONFIG menu moved 4 items.
- The S-4 app's heat drains up to 0.5% differently from the model. That added up over long sent turns (30 down and 30 up left
  a track level at -0.568 dB), so the heat has to be gone for certain now and then (`cold` in `lib/Feel.h`). Since then:
  30, 100 and 200 down and up gave 0.000 dB. In the model, 0.15% of long `fast` turns still end up a step off.
- For a prompt or the task switcher, which read the panel mirror, the reader turns the select knob's lines there.
- Apps built with an older `s4ui` ignore claims on turning, and turns sent to them.
- Test: `tools/test-input.cpp` runs the real service against a made-up panel in a container (it prints each check).

### Following the S-4 app

`follow` (1.5.4, `lib/S4Status.h`) reads everything from outside, in a thread of `s4-input daemon`; nothing is added to the S-4 app.
- **Page:** the button of the page is lit (green 1530, the others 1071 with the backlight on). A read of one light takes
  up to 3 ms, as the bus is shared with the S-4 app, so only the page's own light is read, and all 12 after a change.
- **Tempo and track:** the picture on the display, every 0.1 s. The digits stand in fixed cells and were drawn the same to
  the pixel in every capture; the closest two differ by 89 pixels, 20 are allowed. A value counts when read twice.
- **Playing:** the light of the Play button, as in Link Clock (`lib/PlayLight.h`, shared). SYNC IN doesn't change the header.
- The display is opened without keeping DRM master, or the next program in front couldn't show anything. Tested: the
  S-4 app restarted while being followed.
- With an external clock the S-4 itself shows odd values for a moment (4.8 at first), and they are passed on.
- Measured: page, track and start within 0.1 to 0.35 s, stop 0.3 s after a press of Play; 0.9% of a core.
- `tools/test-status.cpp` checks the readers, also with pictures from the S-4; `tools/test-input.cpp` the protocol.

### The transport role

`transport` (1.5.5) gives one app the S-4 app's clock and the right to claim Play. `s4-input daemon` claims the clock for
it the way `ClockOwner` does (the lock file, and the app's pid in `/tmp/s4midi-clock-owner`), so the MIDI hub didn't have
to change, and apps that claim the clock directly still exclude each other with those that use the role.
- It is refused while another app claims Play alone in the S-4 app, or any program has the clock. Those refused are asked
  again every 250 ms at most, in the order they came.
- When the service ends it leaves the clock file in place. The lock goes with the process, so the app can take it directly
  and the clock goes on. If the app has the lock when it asks for the role again, that counts as its own.
- LINK AUDIO BRIDGE's claim (`/tmp/s4-link.clock-owner`) can't be refused, so the holder loses the role while it is fresh.
- Link Clock asks for the role as long as it runs and falls back to `ClockOwner` without the service or with an older one. If
  another app only claimed Play, it used to send clock anyway; now it waits, and its screen names that app.

## Hotkeys

`hotkeysd` (boot service `S31hotkeys`) watches the panel mirror and runs an action when exactly a chord's buttons have
been held for 0.4 s (once per press). Chords are in `/opt/launcher/data/hotkeys/hotkeys.conf`, edited in the Hotkeys
app: `CHORD = launcher:home | launch:APPID | APPID:ACTIONID`, the last from an app's `action:` lines
(`docs/app-format.md`). Each hotkey shows a short "Hotkey: …" toast. The offered chords use buttons that only change
views in the S-4 app (PROJECT, CONFIG, PERFORM, the device buttons), so the worst side effect there is a page change.
Default (fresh installs only; 1.1.1 dropped the others): PROJECT + CONFIG + PERFORM = task switcher. While choosing an action the editor uses the whole row, and names that still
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

The hook is also a MIDI hub for other apps (protocol: `docs/app-format.md`, "MIDI in and out of the S-4 app";
client: `src/S4MidiClient.h`):
- Output tap: the S-4 app opens its MIDI devices for writing too (`midiC0D0` DIN); `write()` on those fds is
  passed through, then copied (non-blocking `sendto`) to subscribers of `@s4-midi-out`, which renew every ≤2 s and
  expire after 5 s. The subscriber list is serviced at most every 200 ms on the write path; nothing blocks.
- Clock owner: `/tmp/s4midi-clock-owner` (a pid), re-read every 250 ms and ignored once the process is gone
  (`kill(pid, 0)`). While set, `F8 FA FB FC` are removed from real reads (whole frames left empty are dropped; a
  read that would return only clock reads again, or returns `EAGAIN` when non-blocking) and from datagrams whose
  sender (`SO_PASSCRED`) isn't the owner. `S4MidiClient.h` takes a lock (`.lock` beside it) first, so a second
  program can't take a clock that is owned. Subscriptions to the output tap are also handled while the S-4 app
  sends nothing (1.1.2): before, the queue filled up while it was stopped and a new subscriber missed the first Start. LINK AUDIO BRIDGE's own claim (`/tmp/s4-link.clock-owner`: pid and
  monotonic µs, stale after 3 s) counts too when nobody holds ours.
- Loading: `btmode.sh hook` links the hook while Bluetooth is set on or `data/midi-routing/hub-users` lists an
  installed app (`midi-routing-ctl hub-user add|remove ID`).

Tested on the S-4 (`wip/midi-hub`): an Ableton Link peer on a Mac drove the S-4 app's clock through `link-clock`
(24 PPQN at 100 and 140 BPM, start on the bar, stop; no clock lost); a second sender's clock was dropped while its
notes passed; a killed owner's stale lease was ignored; the hub-user registry linked and unlinked the hook.

LINK AUDIO BRIDGE 0.2.27 (another project) ships its own build of this library and points `hooks/libs4midi.so` at it
while its tempo sync is on, checking every second. Tested with it (2026-12-29, only its `apps/link` installed): with
our hub loaded it drives the S-4 app's clock and start/stop from Link, and Link Clock pauses; it reports "Waiting MIDI
out" because it learns the S-4's own Start/Stop from a file its library writes, not from the output tap. With its
library loaded, `@s4-midi-out` is missing (how `link-clock-ctl hub` tells them apart). Turning its sync off, and
removing it, put our link back. Its Sample Browser app (a hook in `hooks/`) loads beside ours; its installer looks for
the text `/opt/launcher/hooks/*.so` in `apps/factory/app.sh`, so keep that line.

Actions (Hotkeys, task switcher): BLE MIDI on / off, reconnect, show status, into the S-4 as DIN / as USB.

Limits: the S-4's MIDI output doesn't go to BLE yet (the tap makes it possible); one BLE device at a time; incoming MIDI isn't
filtered (the hook could do it: it sees every read of the MIDI inputs). Works only when the Launcher starts the S-4
app (it preloads the hook).

## Sample Server

The S-4 kernel has the in-kernel SMB server (`ksmbd.ko`, kernel 6.1), so the app ships only its user-space tools:
`ksmbd.tools` from Debian trixie's `ksmbd-tools` 3.5.3 (one binary that acts as `ksmbd.mountd`, `ksmbd.adduser` and
`ksmbd.control` depending on the name it is called by; `sample-server-ctl` makes the links), with GLib, PCRE2 and
libatomic in `lib/` (the S-4 has libnl). `apps/sample-server/build.sh` copies them from the build image, with their
license files in `licenses/` (ksmbd-tools is GPL-2.0, GLib LGPL-2.1+). About 2.6 MB in all.

`sample-server-ctl start` loads `ksmbd`, writes `/tmp/sample-server/ksmbd.conf` from `data/sample-server/server.conf`
(`enabled`, `password=on|off`, `pass`), creates the user `s4` in a fresh `ksmbdpwd.db` when a password is required,
and starts `ksmbd.mountd`. The share `S-4` is `/data` (the FAT partition USB mass storage exports: `SAMPLES`,
`PROJECTS`, `settings.json`) with `force user = root` (FAT has no owners). Guest access is `map to guest = bad user`
plus `guest ok = yes`. It also publishes `_smb._tcp` through the S-4's Avahi (`/etc/avahi/services/sample-server.service`,
mode 644 because avahi-daemon runs as its own user; removed when sharing stops), so the Finder lists it under Network.
`stop` runs `ksmbd.control -s` and unloads the module. Password changes restart the server: ksmbd takes its global settings (the guest mapping) only at start, so `ksmbd.control -r` is not enough. Sharing is
always off after a restart, so nobody shares the S-4's files without choosing to: the boot service
`S41sample-server` only clears state at power-on (and a leftover `enabled=1` from earlier builds) and stops sharing
cleanly at shutdown.

**Load `ipv6` before `ksmbd`.** ksmbd's network-device notifier opens an IPv6 socket while holding the kernel's
network locks; if that has to load the `ipv6` module, `inet6_init` waits on the same locks and the kernel deadlocks:
Wi-Fi never connects and anything that touches the network (`ip addr`, `wpa_supplicant`, Wireless Setup's scan) hangs
in D state. At power-on nothing has loaded `ipv6` yet (Avahi, `S50`, normally does), so a development build that resumed
sharing at power-on hung every boot. `start` now runs `modprobe ipv6` first. The Sample Server screen runs its commands on a worker
thread, so a stuck network shows "not responding" instead of freezing the screen.

`/data` is mounted with `iocharset=ascii`, so names outside ASCII can't be stored. Measured over Wi-Fi from a Mac: about
3.7 MB/s writing (the partition is mounted `sync,dirsync,flush`).

## USB mass storage hooks

The factory `/usr/bin/msd` (run when the user chooses USB mass storage) unmounts `/data` and exports the partition
through the USB gadget. It doesn't check the result: if something holds a file open on `/data`, the unmount fails and
the partition is exported while still mounted, which can corrupt it. A file server must let go first.

`launcher-msd` (Launcher 1.4.0) lets apps hook in. `launcher-msd add NAME SCRIPT` runs `sh SCRIPT msd-pre` before and
`sh SCRIPT msd-post` after mass storage; `launcher-msd replace NAME SCRIPT` runs `sh SCRIPT msd-run ARGS` instead of
the factory script (one app at a time; Audio Routing in xHCI mode). Hooks are files in `/opt/launcher/msd.d/`. While
any exist, `/usr/bin/msd` is a three-line wrapper calling `launcher-msd run`, and the factory script is
`/usr/bin/msd.factory`; removing the last hook puts it back. If `/opt/launcher` is gone, the wrapper runs the factory
script. Hook output goes to stderr, because msd's stdout is shown on the S-4's screen by `S4-splash`. Audio Routing
1.2.1 and older replaced `/usr/bin/msd` themselves; 1.2.2 moves that onto a hook on install (`usbmode.sh msd-sync`),
and `launcher-msd` keeps the factory copy those versions saved.

Sample Server hooks in only while sharing is on (so a fresh install leaves `/usr/bin/msd` alone). Its `msd-pre` stops
the server and unloads `ksmbd`, which closes every file it had open (tested with a Mac holding a file open: the module
unloaded). `msd-post` starts it again.

## On the S-4

| Path | |
|---|---|
| `/etc/init.d/S30s4` | Starts `launcher --boot` instead of `S4-service` (marked `LAUNCHER_INIT`). `stop` also stops the running app |
| `/opt/launcher/bin/launcher` | The menu (C++, DRM display, SPI panel, I²C LEDs) |
| `/opt/launcher/bin/launcher-pkg` | Package tool: `install PKG`, `remove ID [LIB...]`, `stop-current`, `list` |
| `/opt/launcher/bin/launcher-ctl`, `s4-overlay`, `s4-input` | App switching; toasts and prompts; the input service and its command line |
| `/opt/launcher/bin/launcher-msd`, `/opt/launcher/msd.d/` | USB mass storage hooks; `/usr/bin/msd` is a wrapper (factory script: `/usr/bin/msd.factory`) only while an app has a hook |
| `/opt/launcher/lib/libs4hook.so`, `/opt/launcher/hook.enabled` | The S-4 app hook, and the flag that makes the S-4 entry preload it |
| `/opt/s4-knobs/` | Encoder curves, shared with the standalone patch (see "Encoder curves") |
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

**Safe mode** (Launcher 1.4.1): `bin/launcher-safemode` asks the factory `ctrl-button-check` once per boot and keeps the
answer in `/tmp/launcher-safemode` (tmpfs), so the Launcher's `S30s4` and every app's boot service decide the same way
whichever runs first (`S29zaudio-routing` usually). On a factory S-4, CTRL at power-on doesn't just skip the S-4
app: `S25recovery` starts Torso's recovery mode (`S4-recovery`: a splash, "Waiting for USB connection...", then
`msd` for S-4 OS updates, or `install-update` if `/data/S-4-OS*` exists). In safe mode `launcher-msd run` calls
`msd.factory` directly, so no app hook gets involved. With Audio Routing's click fix on, the USB-C port is in host
mode from `config.txt`, so recovery mode can't see a computer: turn the fix off (or use the removal stick) first.
Before 1.4.1 only `S30s4` checked CTRL, so app services still
started in "start nothing" mode.

**Removal stick** (`dist/launcher-remove/`, `launcher-remove-vVERSION.zip`, from `scripts/remove/s4diagnostics` and
`S30s4.stock`): saves `launcher-report.txt` (processes, stuck tasks with kernel stacks, modules, `dmesg`, the Launcher
log) to the drive, runs `uninstall.sh --purge` with a 120 s limit, then cleans up whatever is left directly: the stock
`S30s4` (the saved original, else the stand-in), every `/etc/init.d` script marked "(Launcher app)", each app's own
`uninstall:` step (30 s each; these undo `config.txt` changes), the msd wrapper, Sample Server's Avahi file and
`/opt/launcher`. Every command has a time limit, so a stuck network or driver can't stop it. `S4-test` starts the stock
`S30s4` afterwards, so the S-4 app comes back at once.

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

Sample Server and Launcher 1.4.0 (2026-12-05): the installer upgrading 1.3.1 (Audio Routing 1.2.1 to 1.2.2, Sample
Server installed, `/usr/bin/msd` left alone while sharing is off); sharing on and off from the control script (the
msd wrapper added and removed with it); guest access, password access (guest refused) and writing from a Mac
(`mount_smbfs`); the share listed by `dns-sd -B _smb._tcp`; `/usr/bin/msd` with no computer attached (hooks before
and after the factory step, which exits at its USB check); `msd-pre` while a Mac held a file open (`ksmbd` unloaded);
the screen and the password keyboard (screen grabs). 2026-12-06: files copied off the S-4 in Finder as guest; a
restart with sharing on (after the `ipv6` fix: on Wi-Fi and sharing 23 s into boot, guest login from the Mac); Wireless
Setup 1.1.0 with a scan made to take 30 s (stuck message after 10 s, CIRCLE cancels, CIRCLE exits) and a normal scan.
Not tested yet: Windows Explorer, a real USB mass-storage session while sharing, and the click fix's mass storage
through the new hook.

Launcher 1.4.1 (2026-12-06): the upgrade from 1.4.0 (every changed app updated, the user's settings kept); safe mode
with the CTRL answer set by hand (all four app services and `S30s4` print "not started"), then a real CTRL press at
power-on (Torso's recovery mode on screen, `/tmp/launcher-safemode` = 1, none of the Launcher's processes running); Sample Server off after a restart, its mass-storage hook gone with it; the removal stick from a
copied drive (`launcher-remove.log`: every app uninstalled, the stock `S30s4` back, only factory boot scripts left, the
factory `/usr/bin/msd`, no `/opt/launcher`, the S-4 app started), then a fresh install (no msd wrapper, only the task
switcher chord), the user's settings put back and a restart with Bluetooth on. README screenshots by `drmgrab`.

Not yet tested: hotkeys and prompts with the physical buttons, the app scan from a real USB drive, holding CIRCLE at power-on, joining a new
network from Wireless Setup, a real USB keyboard, the mass-storage round trip in xHCI mode, and switching the OP-1's
channel mode while it is connected.

## Work in progress (`wip/*` branches)

Unreleased work lives on `wip/*` branches and stays out of `main`'s builds until it is ready. Ideas not started yet
are in [ROADMAP.md](ROADMAP.md).
- `wip/midi-hub`: `libs4midi.so` as a MIDI hub for any app (output tap, clock owner, `hub-users`; MIDI Routing
  1.1.2), instead of apps preloading their own MIDI library (s4launcher PR #2); Link Clock 0.3.0, which follows an
  Ableton Link session with the S-4 app's clock; Wireless Setup 1.2.1 (5 GHz via the Wi-Fi region, names with
  non-ASCII characters). Survives a reboot on the test S-4; Link Clock checked by ear (2026-12-20: the S-4 follows LinkHut's
  tempo, starts on the bar and stops); the output tap works. Before a release: decide whether a GPL binary (Link Clock) goes in the
  default bundle.
- `wip/sonobus`: SonoBus 1.7.2 (wireless audio) running on the S-4 with its own window on the screen, through a
  bundled virtual X server. It works, but setting up a connection with the panel is too awkward for now.
