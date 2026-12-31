Launcher for the Torso S-4: USB installer
=========================================

1. Copy everything in this folder (s4diagnostics, launcher/, apps/) to the root of a FAT32 USB drive
   (if you have the zip: unzip it onto the drive, so that s4diagnostics sits at the top level).
2. Optional: open s4diagnostics in a text editor and fill in WIFI_SSID / WIFI_PASS to also join a
   Wi-Fi network. Leave the placeholders to skip it. Save with Unix (LF) line endings.
3. With the S-4 switched on, plug in the drive. The S-4 stops its app (this takes a while), runs the
   installer, then starts the Launcher menu. The whole thing takes about a minute because the S-4 reads
   USB drives slowly: don't unplug the drive or switch off the S-4 until the Launcher menu appears.
4. launcher-install.log on the drive says what happened. Plugging the drive in again with the same
   version changes nothing (add a file named FORCE in the launcher folder to reinstall).

After installing, the S-4 shows the Launcher at power-on and loads the default app (S-4 factory)
after 5 seconds. Hold CTRL at power-on for the S-4's own recovery mode, with nothing from
the Launcher running (no menu, no app services). To undo: Launcher > Options (CIRCLE) > Restore factory boot, or the removal stick
(launcher-remove zip), which takes everything off even if the menu doesn't work.

Bundled apps: Wireless Setup, Sample Server (open the S-4's samples and projects from a computer over
Wi-Fi), Terminal (needs a USB keyboard), Audio Routing (USB channel order, better sound with USB audio
interfaces plugged into the S-4, three saved setups, optional USB audio click fix), Hotkeys
and Encoders (your own curves for how the S-4's encoders speed up, and button
chords that switch apps or run actions, also inside the S-4 app; for example hold PROJECT + CONFIG +
PERFORM for a task switcher over whatever is running) and MIDI Routing (Bluetooth MIDI devices such as
the OP-1 Field played into the S-4; Bluetooth stays off until you turn it on there).

Extra apps: put app packages in the apps/ folder of any USB drive; they appear under
"Install from USB" in the Launcher.
