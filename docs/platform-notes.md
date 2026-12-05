# S-4 platform notes

Findings about the S-4's own system (S-4 OS 2.2.0, Buildroot 2025.08.3, kernel 6.1.77-rt24) that the Launcher's apps
rely on. The factory app's JACK graph and the USB audio findings are in the README's Audio Routing section.

## MIDI (investigated 2026-12-02)

Used by the MIDI Routing app (README).

- ALSA cards: 0 `SerialMIDI` (DIN in/out on a UART; `SerialMIDI-1` when Bluetooth is on), 1 the codec, 2 `UAC2Gadget`
  (USB audio), 3 `S4MIDI` (the USB MIDI gadget, `f_midi`).
- The S-4 app opens only the raw MIDI device files `/dev/snd/midiC0D0` (DIN) and `midiC3D0` (USB), read and write,
  through libremidi and alsa-lib (which open them with `__open64_2` and wait with `__poll_chk`). A virmidi card and an
  ALSA sequencer port were both ignored, so the only way in is through those files' reads (an `LD_PRELOAD` hook).
- Its input runs in ALSA's **framed timestamped mode** (`/proc/asound/cardN/midi0` shows "Framing: tstamp", clock type
  none): every `read()` returns 32-byte frames `{u8 type = 0, u8 length, u8 reserved[2], u32 tv_nsec, u64 tv_sec,
  u8 data[16]}`. Plain bytes in a read are dropped. Frames with a zero timestamp are accepted.
- It reads with blocking `read()` calls (no `poll` on these files), so injected data has to wake a read that is
  already waiting.
- The S-4 follows MIDI clock and start/stop only with SYNC IN on, and a track plays notes only on its own MIDI
  channel (the OP-1 Field sends its keyboard on channel 1 and its sequencer on channel 4).

## Bluetooth (investigated 2026-12-02)

- The CM4's radio (BCM4345C0) is turned off by `dtoverlay=disable-bt` in `config.txt`. Commenting that line out and
  restarting brings up `hci0`; the kernel console moves to `ttyS0` by itself (`cmdline.txt` uses `serial0`), and DIN
  MIDI keeps working.
- There is no BlueZ (`bluetoothd`, `bluetoothctl`) and no D-Bus. The kernel's management socket
  (`HCI_CHANNEL_CONTROL`) can power the controller, set LE and scan, and an L2CAP socket on CID 4 talks ATT/GATT, so a
  BLE central needs no extra software (`ble-midid`).
- The OP-1 Field is a BLE MIDI peripheral with a random address, MIDI characteristic value handle `0x0021`, and needs
  no pairing. Connecting takes about 2 s.


## X11 (tried 2026-12-03, for SonoBus)

There is no X server or X client library. A Debian trixie Xvfb with its libraries runs (`xkbcomp` must be found: its
directory is compiled into Xvfb), and `-fbdir` keeps the screen in a file another program can map and copy to the
display. SonoBus 1.7.2 (JUCE) ran against it with JACK; it needs about 136 MB, and with the S-4 app running about
240 MB stayed available.
