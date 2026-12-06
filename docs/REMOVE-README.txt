Launcher removal stick for the Torso S-4
========================================

Takes the Launcher and all its apps off the S-4 and puts back the S-4's own start-up. It works even
when the Launcher's menu doesn't (for the normal way, use Launcher > Options > Restore factory boot).

1. Copy s4diagnostics and S30s4.stock to the root of a FAT32 USB drive (if you have the zip: unzip
   it onto the drive). Don't put the Launcher installer on the same drive.
2. With the S-4 switched on, plug in the drive. The S-4 stops its app, removes the Launcher, and
   starts the S-4 app again. Wait until the S-4 app is back before unplugging.
3. launcher-remove.log on the drive says what was done. launcher-report.txt records the S-4's state
   before the removal: attach it if you report a problem.

Your samples, projects and Wi-Fi networks are kept. The Launcher's own settings are deleted.

If the S-4 hangs while starting up, switch it on while holding CTRL: the S-4 starts its own recovery
mode ("Waiting for USB Connection...") and nothing from the Launcher runs. Then plug in this drive.
