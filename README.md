# Sakvolt

The battery of your headset, mouse and controller, always visible in the Windows 11 taskbar, right next to the "^" arrow.

```
 🎧 30%   🖱 93%   🎮 70%   ^
```

No need to open each brand's software to know when to recharge.

## Download

1. Open **Releases** (on the right of this page) and pick the latest version.
2. Download `Sakvolt.exe` and put it wherever you like.
3. Double-click it. That's it: nothing to install.

On first launch, Windows may show "Windows protected your PC" (the program is not signed). Click **More info**, then **Run anyway**.

## Ultra light

- A single 55 KB file, no installation.
- About 2 MB of memory and 0 % CPU: it reads the batteries once a minute, then sleeps.
- Does not use the graphics card.

## Supported devices

| Device | Examples |
| --- | --- |
| Logitech wireless headsets (Lightspeed dongle) | G PRO, G PRO X Wireless, G PRO X 2 |
| Scyrox mice (8K dongle) | V6, V8, V6S, V8S |
| Xbox controllers over Bluetooth | Xbox Series, Xbox One |
| Bluetooth devices known to Windows | Those whose battery Windows shows in Settings > Bluetooth |

More brands are coming in the next versions.

## How to use

- **Click the widget**: your devices and their battery. Tick or untick the ones to display.
- **Hover**: details (charging, asleep).
- **Grey**: the device is asleep, this is the last known value.
- **Red**: 15 % or less, time to recharge.
- **Lightning bolt**: charging.
- **Start with Windows**: in the menu, to have it every time the PC starts.

The menu is in French on a French Windows, in English otherwise.

## Widget in the wrong place?

Open the Registry Editor, go to `HKEY_CURRENT_USER\Software\Sakvolt`, create a DWORD value `OffsetX` with the shift in pixels (negative to move left), then restart Sakvolt.

## Uninstall

Untick "Start with Windows", click **Quit**, then delete `Sakvolt.exe`.

## Thanks

Battery protocols thanks to [HeadsetControl](https://github.com/Sapd/HeadsetControl), [ScyroxTray](https://github.com/zzy6-a/ScyroxTray) and [BateriaPerifericos](https://github.com/ApidriuC/BateriaPerifericos).
