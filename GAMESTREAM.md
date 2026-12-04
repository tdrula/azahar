# Azahar pour Gamestream

Fork d'[Azahar](https://github.com/azahar-emu/azahar) (GPLv3) pour l'hôte de streaming Gamestream. Sans aucune des options ci-dessous, l'émulateur se comporte exactement comme l'officiel.

- Branche `gamestream` = dernière version officielle + ces correctifs, rebasée à chaque nouvelle version officielle. Chaque poussée compile Windows (MSVC) sur GitHub Actions et publie une Release `gs-<version>-<build>`.
- Le code ajouté est rangé à part : `src/citra_qt/gamestream/`, `src/common/gamestream.*`, `src/video_core/gamestream/`, `src/video_core/renderer_vulkan/vk_gamestream_share.cpp`. Les fichiers officiels n'ont que quelques lignes d'appel.
- Aucune de ces options n'est écrite dans `qt-config.ini` : les réglages forcés ne valent que pour la session.

## Écrans donnés directement à Gamestream (mode principal)

Contrat : `docs/emulator-screens.md` du dépôt Gamestream.

- `--gs-share=NOM` (`GS_SHARE`) : à chaque image, l'écran du haut et celui du bas sont rendus seuls, à la même échelle (facteur de résolution courant), et publiés : en-tête `GSSC` v1 dans la mémoire partagée `Local\NOM`, une texture D3D11 BGRA8 à keyed mutex par écran, partagée par nom (`Local\NOM-top-G`, `Local\NOM-bottom-G`). Version 1 : rendu Vulkan seulement, copie par le processeur sur un fil à part, sans attendre le GPU (une image de retard).
- `--gs-hidden` (`GS_HIDDEN=1`) : aucune fenêtre visible (hors écran, hors barre des tâches) ; le rendu continue, la pause et la coupure du son en arrière-plan sont désactivées.
- `--gs-rpc-input-only` (`GS_RPC_INPUT_ONLY=1`) : seule la requête RPC `SetInput` commande le jeu (clavier, souris et manettes ignorés) ; le serveur RPC est activé et n'écoute que 127.0.0.1.

## Deux fenêtres sur l'écran du PC (repli)

- `--gs-split` (`GS_SPLIT=1`) : deux fenêtres sans bordure, l'écran du haut sur la partie gauche de l'écran du PC (400/720 de la largeur), l'écran du bas sur la partie droite (320/720), comme la bande 720x240 du mode DS/3DS de Gamestream. Disposition « Fenêtres séparées » pour la session seulement.
- Les fenêtres restent déplaçables (Alt + glisser) et redimensionnables (Alt + glisser près d'un bord) ; leur position est retenue par disposition d'écrans dans `user/config/gamestream-windows.ini`. Elles se recalent quand l'écran change de taille.
- Plusieurs écrans physiques : `--gs-bottom-display=auto` (ou un nom Windows comme `\\.\DISPLAY2`) met l'écran du haut sur l'écran principal et l'écran du bas sur l'autre, chacun en entier. `--gs-display=` choisit l'écran principal.
