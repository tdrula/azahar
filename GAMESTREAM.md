# Azahar pour Gamestream

Fork d'[Azahar](https://github.com/azahar-emu/azahar) (GPLv3) qui ajoute un seul mode : les deux écrans de la 3DS dans deux fenêtres séparées sans bordure, l'écran du haut sur la moitié gauche de l'écran du PC et l'écran du bas (tactile) sur la moitié droite. Gamestream diffuse cet écran unique et chaque appareil affiche sa moitié.

- Tout le code ajouté est dans `src/citra_qt/gamestream/`. Les fichiers officiels n'ont que quelques lignes d'appel (`citra_qt.cpp`, `configuration/config.cpp`, `CMakeLists.txt`), ce qui garde les mises à jour officielles faciles à reprendre.
- Activation : option `--gs-split` sur la ligne de commande (ou `GS_SPLIT=1`). Avec plusieurs écrans physiques, `--gs-bottom-display=auto` (ou un nom `\.DISPLAY2`) met l'écran du haut sur l'écran principal et l'écran du bas sur l'autre, chacun en entier. `--gs-display=` peut nommer l'écran Windows à utiliser (`\.\DISPLAY25`), sinon l'écran principal. La disposition « Fenêtres séparées » n'est utilisée que pour la session : celle de qt-config.ini est conservée. Sans l'option, l'émulateur se comporte exactement comme l'officiel.
- Branche `gamestream` = dernière version officielle + ces correctifs, rebasée à chaque nouvelle version officielle. Chaque poussée compile Windows (MSVC) sur GitHub Actions et publie une Release `gs-<version>-<build>`.
