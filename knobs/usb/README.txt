Encoder curves for the Torso S-4
================================

The S-4 speeds its encoders up sharply when you turn them fast. This patch replaces that with a curve you
can set yourself: one for the main encoder (tempo, and main volume on the MIX screen), one for the eight
parameter encoders. Menus and lists still move one item per click. You don't need the Launcher.

Install
1. Copy everything in the "install" folder to the top level of a FAT32 USB drive.
2. Optional: open s4diagnostics in a text editor to change the numbers, or leave a feel blank ('') to
   keep the S-4's own feel for those encoders. The file explains the numbers.
3. Save your project on the S-4, then plug in the drive while the S-4 is on. The S-4 app stops, a message
   shows the result, and the app starts again. Then unplug the drive.

To change the numbers later, edit s4diagnostics and plug the drive in again.

Uninstall
Do the same with the contents of the "uninstall" folder. All encoders get the S-4's own feel back.
Replace the install files on the drive: it can only hold one s4diagnostics at a time.

Good to know
- encoder-curves.log on the drive says what was done.
- The S-4 runs s4diagnostics every time the drive is plugged in, so don't keep it on your sample drive.
- Made for and tested on S-4 OS 2.2.0. An S-4 OS update may remove the patch: install it again.
- What it changes: it adds the folder /opt/s4-knobs and one line in the start-up script /etc/init.d/S30s4.
  The S-4 app itself is not changed. The uninstaller removes both.
- If the S-4 app doesn't start, plug in the uninstall drive.

With the Launcher
The Launcher's "Hotkeys and Encoders" app has the same curves, with a screen to edit them. You can have
both: they share one copy and one set of numbers, and the last change counts.
- Plugging in the install drive replaces the numbers set in the app. Installing the app keeps yours.
- Removing one of the two keeps the curves working for the other.
- The uninstall drive turns the curves off, and you can turn them on again in the app.
- If you install a Launcher older than 1.5.2 after this patch, plug in the install drive once more.
