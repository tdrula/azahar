# Azahar pour Gamestream

Fork d'[Azahar](https://github.com/azahar-emu/azahar) (GPLv3) qui ajoute un seul mode : chaque écran de la 3DS dans sa propre fenêtre plein écran, sur son propre écran Windows, pour que Gamestream envoie l'écran du haut à un appareil et l'écran du bas (tactile) à un autre.

- Tout le code ajouté est dans `src/citra_qt/gamestream/`. Les fichiers officiels n'ont que quelques lignes d'appel (`citra_qt.cpp`, `configuration/config.cpp`, `CMakeLists.txt`), ce qui garde les mises à jour officielles faciles à reprendre.
- Activation : variables d'environnement `GS_TOP_DISPLAY` et `GS_BOTTOM_DISPLAY` (noms Windows des écrans, par exemple `\.\DISPLAY25`). Sans elles, l'émulateur se comporte exactement comme l'officiel.
- Branche `gamestream` = dernière version officielle + ces correctifs, rebasée à chaque nouvelle version officielle. Chaque poussée compile Windows (MSVC) sur GitHub Actions et publie une Release `gs-<version>-<build>`.
