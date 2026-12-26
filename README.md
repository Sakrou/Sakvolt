# Sakvolt

The battery of your headset, mouse and controller, always visible in the taskbar of Windows 10 and Windows 11, right next to the "^" arrow.

```
 🎧 30%   🖱 93%   🎮 70%   ^
```

No need to open each brand's software to know when to recharge.

> **Still in development.** Some devices may not show up or show a wrong level. If yours doesn't work, please tell me on Twitter / X: [@sakroubtw](https://x.com/sakroubtw) (device name + what you see). Thanks!

## Download

1. Open **Releases** (on the right of this page) and pick the latest version.
2. Download `Sakvolt.exe` and put it wherever you like.
3. Double-click it. That's it: nothing to install.

On first launch, Windows may show "Windows protected your PC" (the program is not signed). Click **More info**, then **Run anyway**.

If there is no "Run anyway" and the message mentions **Smart App Control**, Windows blocks every unsigned program on that PC and allows no exception. This mostly happens on recent Windows 11 PCs. Sakvolt will run there once its releases are signed (see [Code signing policy](#code-signing-policy)).

## Ultra light

- A single file of about 100 KB, no installation.
- About 1.4 MB of memory and 0 % CPU: it reads the batteries once a minute, then sleeps.
- Does not use the graphics card.

## Supported devices

| Brand | Devices |
| --- | --- |
| Logitech headsets (Lightspeed dongle) | G PRO, G PRO X Wireless, G PRO X 2, G PRO X 3, G325, G522, G533, G535, G633, G635, G733, G933, G935 |
| Logitech mice and keyboards (Lightspeed, Unifying or Bolt receiver) | G PRO Wireless, PRO X Superlight 1 and 2, G502 / G703 / G903 Lightspeed, G305, MX Master, MX Anywhere, MX Keys... any model whose battery Logitech software shows |
| SteelSeries headsets | Arctis 1 Wireless, Arctis 7, 7X, 7P, Arctis 7+, Arctis 9, Arctis Pro Wireless, Arctis Nova 3 Wireless, Nova 5, Nova 7 (all versions), Nova Pro Wireless, Nova Pro Omni, GameBuds, GameBuds X, Nova Elite |
| ASTRO headsets | A50 Gen 4, A50 Gen 5 / A50 X, A20 X |
| HyperX headsets | Cloud II Wireless (HP and Kingston), Cloud II Core Wireless, Cloud III Wireless, Cloud III S Wireless, Cloud Flight, Cloud Flight S, Cloud Alpha Wireless, Cloud Alpha 2 Wireless, Cloud Stinger Core Wireless |
| HyperX mice | Pulsefire Haste Wireless, Haste 2 Wireless (also Mini and Core), Pulsefire Dart |
| SteelSeries mice | Aerox 3, 5 and 9 Wireless, Prime Wireless, Prime Mini Wireless, Rival 3 Wireless, Rival 650 |
| Corsair headsets | VOID Wireless family, HS70 Wireless and similar models, Void Wireless v2, HS80 RGB Wireless, HS80 MAX, Virtuoso, Virtuoso XT, Virtuoso MAX |
| Corsair mice and keyboards (Slipstream receiver) | M55, M65 RGB Ultra, M75, M75 Air, Dark Core RGB Pro, Harpoon, Ironclaw, Katar Pro, Sabre RGB Pro, Scimitar Elite, Nightsabre, Darkstar, K57, K65 Plus, K70 Pro Mini, K70 Core TKL, K100 Air (one device per receiver) |
| Asus mice | ROG Keris, Harpe, Gladius II / III, Chakram, Spatha X, Pugio II, Strix Impact II / III, Strix Carry, TUF M4 Wireless... |
| Razer wireless mice | Viper Ultimate, Viper V2 / V3 / V4 Pro, Viper V3 HyperSpeed, Viper Mini SE, DeathAdder V2 / V3 / V4 Pro, DeathAdder V3 HyperSpeed, Basilisk Ultimate, Basilisk V3 Pro, Basilisk X / V3 X HyperSpeed, Cobra Pro, Naga Pro, Naga V2 Pro, Orochi V2, Atheris, Pro Click, Mamba, Lancehead |
| Razer headsets | BlackShark V2 HyperSpeed, V2 Pro (2020), V3, V3 Pro, V3 X HyperSpeed, Kraken V4, Kraken V4 Pro, Kraken Kitty V3 Pro |
| Razer wireless keyboards | BlackWidow V3 Pro, V3 Mini and V4 wireless models, DeathStalker V2 Pro |
| Scyrox mice (8K dongle) | V6, V8, V6S, V8S |
| Asus headsets | ROG Pelta, Delta II, Cetra True Wireless SpeedNova, Cetra Open Wireless |
| Sony headsets | INZONE H5, H9 II, Buds |
| Audeze headsets | Maxwell, Maxwell 2 |
| JBL headsets | Quantum 520, 650, 850 and 950 Wireless (X versions too) |
| Other headsets | Skullcandy PLYR and Crusher PLYR 720, AKG N9 Hybrid, MCHOSE X9, FIFINE HT6, ATK N9 |
| Attack Shark mice | X3, X6, X11, V3 Pro and others on the same dongle, R3 |
| ATK, VXE, VGN, Pulsar and Lamzu mice | Models with the usual 2.4 GHz dongle of these brands |
| Glorious mice | Model O Wireless, Model O PRO Wireless, Model D 2 PRO |
| WLMouse mice | Models with the 2.4 GHz dongle of the brand |
| Other mice | Finalmouse ULX, VAXEE wireless, ZOWIE EC-CW, Ninjutso Sora V2 and Ten, Sprime PM1, Cooler Master MM712 and MM731, ROCCAT Kone Pro Air, MSI Versa 300 Elite and Clutch GM31, Redragon M602-KS and M690 Pro, some Delux, Inphic and FURYCUBE |
| Other keyboards | Asus ROG Azoth, Azoth X and Falchion, AULA and MCHOSE keyboards, Attack Shark X85, AJAZZ AK820 Pro |
| Other controllers | 8BitDo Ultimate 2 Wireless, Flydigi Vader 5 Pro, Apex 5 and Apex 6, GameSir Nova 2, Super Nova and Tarantula Pro |
| PlayStation controllers | DualSense, DualSense Edge, DualShock 4 (USB, Bluetooth, Sony wireless adapter) |
| Xbox controllers over Bluetooth | Xbox Series, Xbox One |
| Bluetooth devices known to Windows | Those whose battery Windows shows in Settings > Bluetooth |

Sakvolt only asks devices for their battery level: it never changes a setting.

I do not own all of these. Many were added from what other open-source projects have documented: if yours shows nothing or a wrong level, please tell me.

The G PRO X and other Logitech headsets do not send a percentage, only the voltage of their battery. Sakvolt turns it into a level with the same table as G Hub and smooths it, so it can differ from G Hub by a few points.

PlayStation controllers over Bluetooth: Windows only receives the battery level once an app such as Steam or DS4Windows is using the controller. Sakvolt can do it itself, but some games then stop seeing the controller until it reconnects, so this is off by default. To turn it on, create a DWORD value `PlayStationBluetooth` = `1` in `HKEY_CURRENT_USER\Software\Sakvolt`.

## How to use

- **Click the widget**: your devices and their battery. Tick or untick the ones to display.
- **Hover**: details (charging, asleep).
- **Grey**: the device is asleep, this is the last known value.
- **Red**: 15 % or less, time to recharge.
- **Lightning bolt**: charging. Some devices do not give their level then: the last one stays.
- **Start with Windows**: in the menu, to have it every time the PC starts.

The menu is in French on a French Windows, in English otherwise.

## Sakvolt does not show up, or not your device?

- **A small grey battery with a cross**: Sakvolt is running but has found no battery yet. Turn your device on; if nothing comes, it is not supported yet.
- **Nothing in the taskbar**: double-click `Sakvolt.exe` again, its menu opens. Tick **Icon next to the clock** to replace the widget with a normal icon showing the lowest level (Windows puts new icons behind the "^" arrow: drag it out to keep it visible). Sakvolt does this by itself when the taskbar has no room for the widget.
- **Still not working**: menu > **Copy diagnostics**, then paste the text in a message to [@sakroubtw](https://x.com/sakroubtw). It describes the taskbar and the USB devices plugged in: no serial number, no Bluetooth name or address.

## Widget in the wrong place?

Open the Registry Editor, go to `HKEY_CURRENT_USER\Software\Sakvolt`, create a DWORD value `OffsetX` with the shift in pixels (negative to move left), then restart Sakvolt.

## Uninstall

Menu > **Uninstall**, one click: Sakvolt no longer starts with Windows, its settings are erased and the file deletes itself.

## Code signing policy

Every release is built from this repository's source by GitHub Actions (`.github/workflows/build.yml`), never by hand.
Free code signing through the SignPath Foundation open-source programme has been requested: until it is approved, releases are not signed, which is why Windows shows the "Windows protected your PC" warning.

- Committers, reviewers and approvers: [Sakrou](https://github.com/Sakrou) (sole maintainer).
- Every signing request is approved manually by the maintainer.

## Privacy

This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it. It only talks to your own devices over USB / Bluetooth, and stores its settings in `HKEY_CURRENT_USER\Software\Sakvolt`.

## License

[MIT](LICENSE).

## Thanks

Battery protocols thanks to [HeadsetControl](https://github.com/Sapd/HeadsetControl), [HyperHeadset](https://github.com/LennardKittner/HyperHeadset), [Linux-Arctis-Manager](https://github.com/elegos/Linux-Arctis-Manager), [cloud-flight-tray](https://github.com/Tangerinero/cloud-flight-tray), [ScyroxTray](https://github.com/zzy6-a/ScyroxTray), [BateriaPerifericos](https://github.com/ApidriuC/BateriaPerifericos), [openrazer](https://github.com/openrazer/openrazer), [rivalcfg](https://github.com/flozz/rivalcfg), [G-Helper](https://github.com/seerge/g-helper), [HaloBattery](https://github.com/HeyOkay/HaloBattery), [Wireless-Device-Battery-Monitor](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor), [BatteryTray](https://github.com/qu1ncky/BatteryTray), [OpenLinkHub](https://github.com/jurkovic-nikola/OpenLinkHub), [ckb-next](https://github.com/ckb-next/ckb-next), [attackshark-battery-windows](https://github.com/daeoxide/attackshark-battery-windows), [SDL](https://github.com/libsdl-org/SDL), [Solaar](https://github.com/pwr-Solaar/Solaar) and the Linux kernel drivers `hid-playstation` and `hid-logitech-hidpp`. Their protocol facts were used; the code is Sakvolt's own.
