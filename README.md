# Sakvolt

La batterie de ton casque, de ta souris et de ta manette, toujours visible dans la barre des tâches de Windows 11, juste à gauche de la flèche « ^ ».

```
 🎧 30%   🖱 93%   🎮 70%   ^
```

Plus besoin d'ouvrir le logiciel de chaque marque pour savoir s'il faut recharger.

## Télécharger

1. Va dans **Releases** (à droite de cette page) et prends la dernière version.
2. Télécharge `Sakvolt.exe` et range-le où tu veux.
3. Double-clique dessus. C'est tout : rien à installer.

Au premier lancement, Windows peut afficher « Windows a protégé votre ordinateur » (le programme n'est pas signé). Clique sur **Informations complémentaires**, puis **Exécuter quand même**.

## Ultra léger

- Un seul fichier de 55 Ko, aucune installation.
- Environ 2 Mo de mémoire, processeur à 0 % : il lit les batteries une fois par minute puis dort.
- N'utilise pas la carte graphique.

## Appareils compatibles

| Appareil | Exemples |
| --- | --- |
| Casques Logitech sans fil (dongle Lightspeed) | G PRO, G PRO X Wireless, G PRO X 2 |
| Souris Scyrox (dongle 8K) | V6, V8, V6S, V8S |
| Manettes Xbox en Bluetooth | Manette Xbox Series, Xbox One |
| Appareils Bluetooth connus de Windows | Ceux dont Windows affiche la batterie dans Paramètres > Bluetooth |

D'autres marques arrivent dans les prochaines versions.

## Utilisation

- **Clic sur le widget** : la liste de tes appareils avec leur batterie. Coche ou décoche ceux à afficher.
- **Survol** : le détail (en charge, en veille).
- **Gris** : l'appareil est en veille, c'est la dernière valeur connue.
- **Rouge** : 15 % ou moins, pense à recharger.
- **Éclair** : en charge.
- **Lancer au démarrage** : dans le menu, pour l'avoir à chaque allumage du PC.

## Le widget n'est pas bien placé ?

Ouvre l'Éditeur du Registre, va dans `HKEY_CURRENT_USER\Software\Sakvolt`, crée une valeur DWORD `OffsetX` avec le décalage en pixels (négatif pour aller à gauche), puis relance Sakvolt.

## Désinstaller

Décoche « Lancer au démarrage », clique sur **Quitter**, puis supprime `Sakvolt.exe`.

## Merci

Protocoles batterie grâce à [HeadsetControl](https://github.com/Sapd/HeadsetControl), [ScyroxTray](https://github.com/zzy6-a/ScyroxTray) et [BateriaPerifericos](https://github.com/ApidriuC/BateriaPerifericos).
