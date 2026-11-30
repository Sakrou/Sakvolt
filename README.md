# Sakvolt

Batterie du casque, de la souris et de la manette affichée directement dans la barre des tâches Windows 11, à gauche de la flèche « Afficher les icônes cachées ».

```
 🎧 30%   🖱 93%   🎮 70%   ^
```

## Objectif : consommer le moins possible

- C++ / Win32 pur : pas de framework, pas de STL, pas d'exceptions, aucune DLL hors système. L'exe fait environ 50 Ko.
- Deux threads. Le thread UI ne fait que dessiner. Le thread worker lit les batteries toutes les 60 s, puis dort.
- Réveil immédiat quand un appareil HID est branché ou débranché.
- Le widget n'est redessiné que si une valeur change. GDI uniquement, aucun usage GPU.
- La mémoire inutilisée est rendue au système après chaque lecture.

## Appareils gérés

| Appareil | Méthode |
| --- | --- |
| Logitech G PRO / PRO X Wireless / PRO X 2 (dongle Lightspeed) | HID++ : tension convertie en % avec la courbe de décharge de G Hub |
| Scyrox V6 / V8 (VID 3554) et V6S / V8S (VID 395A), dongle 8K | Protocole constructeur (rapport 0x08) |
| Manette Xbox en Bluetooth, et tout appareil Bluetooth (classique ou LE) connu de Windows | Propriété PnP de batterie (la valeur de Paramètres > Bluetooth) |
| Autres appareils Bluetooth LE | Service GATT Battery (0x180F) |
| Manette Xbox (repli) | XInput, niveau approximatif (`~70%`) |

## Utilisation

- **Clic gauche ou droit** sur le widget : menu (appareils et %, afficher/masquer chacun, Actualiser, Lancer au démarrage, Quitter). Les cases à cocher ne referment pas le menu.
- **Survol** : infobulle avec le détail (en charge, en veille).
- Valeur grisée : appareil en veille, dernière valeur connue.
- Valeur rouge : 15 % ou moins.
- Éclair : en charge.

Si le widget n'est pas exactement à la bonne place, crée la valeur DWORD `OffsetX` (en pixels, négatif pour aller à gauche) dans `HKCU\Software\Sakvolt`, puis redémarre l'appli.

## Compiler

- Windows, [w64devkit](https://github.com/skeeto/w64devkit) : lance `sh build.sh` depuis son shell.
- Windows, Visual Studio : ouvre « x64 Native Tools Command Prompt », puis lance `build.bat`.
- Linux, mingw-w64 : lance `./build.sh`.

L'exe est autonome (lié en statique, aucune DLL hors système) : il suffit de copier `Sakvolt.exe`.

## Crédits des protocoles

- Logitech HID++ : [Sapd/HeadsetControl](https://github.com/Sapd/HeadsetControl) ; calibrage : courbe de décharge publiée par Logitech G Hub
- Scyrox : [zzy6-a/ScyroxTray](https://github.com/zzy6-a/ScyroxTray), [ApidriuC/BateriaPerifericos](https://github.com/ApidriuC/BateriaPerifericos)
