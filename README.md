<div align="center">

<img src="docs/images/banner.png" alt="BattRing: battery rings for AirPods, a keyboard and a mouse" width="100%">

### See your AirPods, keyboard and mouse batteries on the Windows 11 taskbar.

# [⬇ Download BattRing](../../releases/latest/download/BattRing.msi)

Free · 1 MB · no account · no administrator rights

</div>

## Install

1. **[Download](../../releases/latest/download/BattRing.msi)** and open the file.
2. If Windows shows a blue warning, click **More info**, then **Run anyway**. It appears because the app isn't signed.
3. Done. Your batteries are on the taskbar, and BattRing starts with Windows.

Had WinBatt before? This is the same app with a new name. It replaces WinBatt and keeps your choices.

## Use

<img align="right" src="docs/images/control.png" alt="The BattRing panel" width="260">

Click the small ring icon near the clock. If you don't see it, look behind the **^** arrow.

- **Tap a ring** to hide it or show it again.
- **Tap a name** to rename the device.
- **Tap a card** to choose where batteries show: on the taskbar, or next to the volume slider in Quick Settings.
- **Tap the gear** for colour, size, language and low battery alerts.

A red ring means low, a bolt means charging, and a dim ring shows the last known level.

**Works with** AirPods (left, right and case), and most Bluetooth headphones, keyboards, mice and controllers that share their battery level with Windows.

**Remove it** in Windows **Settings → Apps → Installed apps → BattRing**.

<br clear="right">

## Something wrong?

| Problem | Fix |
| --- | --- |
| No rings on the taskbar | Close fullscreen apps. Then check that the **Taskbar** card is on and the ring isn't hidden |
| A device is missing | Turn it on and wait a minute. Some devices don't share their battery level |
| AirPods differ a little from your iPhone | They only send steps of 10%, so 34% can show as 30% |

Everything stays on your PC. BattRing only goes online if you turn on **Check for updates**.

## Edit it yourself

1. Click **Code → Download ZIP** at the top of this page, and unzip it.
2. Change what you like:

   | To change | Open |
   | --- | --- |
   | Words and languages | [src/Text.h](src/Text.h) |
   | How the rings look | [src/taskbar/Rings.h](src/taskbar/Rings.h) |
   | The panel | [src/taskbar/Flyout.cpp](src/taskbar/Flyout.cpp) |
   | Which devices it reads | [src/reader](src/reader) |

3. Open PowerShell in the folder and run this. The first time, it also downloads the compiler (about 150 MB).

   ```powershell
   powershell -ExecutionPolicy Bypass -File Build.ps1
   ```

Your own installer is now in the **build** folder.

---

Made by [w2v9](https://github.com/w2v9) and [0xZHRA](https://github.com/0xZHRA) · [MIT license](LICENSE) · Adding the batteries to Quick Settings is based on [Extra Dim](https://github.com/ramensoftware/windhawk-mods/blob/main/mods/quick-settings-extra-dim.wh.cpp) by DoubleCrunch (MIT)
