# natiflink

[English](README.md)

![Interface de natiflink](docs/interface.png)

Client Steam Remote Play natif pour Linux (C, SDL3, FFmpeg/VAAPI, OpenGL ES).
Il remplace l'application Steam Link et parle directement au Steam de l'hôte.
L'image décodée par VAAPI passe en DMABUF à OpenGL ES, sans copie et sans Vulkan.

## Installer

Arch Linux, CachyOS et dérivés : télécharger le paquet de la
[dernière version](https://github.com/Rosh4an/natiflink/releases/latest), puis
`sudo pacman -U ./natiflink-*.pkg.tar.zst`. Ailleurs, compiler.

## Compiler

```sh
cmake -S . -B build -G Ninja && cmake --build build
```

Il faut SDL3, FFmpeg, libva, libdrm, EGL/GLES, Opus et OpenSSL 3.

## Application

`cmake -S . -B build -DCMAKE_INSTALL_PREFIX=$HOME/.local && cmake --build build && cmake --install build`
ajoute « natiflink » au menu (interface Material 3 dans `ui/`, il faut Quickshell).

- **Jeu déjà lancé** : `ui/etat.py` le cherche par SSH sur l'hôte (plus de 300 Mo de mémoire
  vidéo et du dessin 3D). Le bouton principal reprend alors le bureau (`--desktop on`) au lieu
  d'ouvrir Big Picture. Sans accès SSH par clé, le jeu n'est pas détecté.
- Au premier lancement, l'application prend la première machine Steam du réseau local.
- `reveil` dans `ui.json` : commande facultative qui allume l'hôte, proposée quand il est éteint.
- Cliquer sur le nom de l'hôte permet d'en changer. Réglages : `~/.config/natiflink/ui.json`.

## Utiliser en ligne de commande

```sh
build/natiflink                 # cherche l'hôte, l'associe si besoin, ouvre Big Picture
build/natiflink --host mon-pc   # hôte hors du réseau local (Tailscale, VPN)
build/natiflink --desktop on     # le bureau au lieu de Big Picture
build/natiflink probe           # décodage matériel disponible
```

Au premier lancement, un code à 4 chiffres s'affiche : le saisir dans Steam sur l'hôte.
`natiflink --help` liste les options. Elles vont aussi dans `~/.config/natiflink/config`,
une par ligne, sans tirets (`host mon-pc`).

Hôte en 1440p ou plus : `--size 2560x1440 --bitrate 50000` donne une image plus fine, même
sur un écran 1080p (couleurs transmises en demi-définition : 2,2 dB de mieux sur du texte).

Pendant le flux, `Ctrl+Alt+Maj` + `Q` quitter, `F` plein écran, `M` souris relative,
`S` statistiques, `V` coller le texte du presse-papiers.

## Connexion à l'hôte

1. **Découverte** : UDP 27036, en diffusion puis en direct vers les adresses connues.
2. **Association** : échange de clés X25519, masqué par SHA-256 du PIN. La clé obtenue est
   propre à chaque hôte (`~/.local/share/natiflink`, mode 0600).
3. **Demande de flux** : l'hôte renvoie un port UDP et une clé de session chiffrée.
4. **Session** : poignée de main, preuve HMAC-SHA256, négociation des codecs.
   Contrôle et entrées passent sur un canal fiable en AES-CBC + HMAC-MD5.
5. **Média** : un canal vidéo et un canal audio ; en cas de perte, demande d'image clé.

## État

| Fonction | État |
|---|---|
| Association, flux HEVC 1080p et 1440p à 60 i/s, Big Picture, reprise d'un jeu | validé sur un vrai Steam (Linux, 23/12/2026) |
| H.264, HEVC, HEVC 10 bits, AV1 (VAAPI et logiciel) | testé, hôte simulé |
| Son Opus stéréo, 5.1, 7.1, avec masquage des pertes | testé, hôte simulé ; ordre des canaux 5.1/7.1 à confirmer |
| Association, chiffrement, statistiques, reprise après perte | testé, hôte simulé |
| Clavier, souris, manettes Xbox | validé sur un vrai Steam |
| Autres manettes, vibrations, tactile | écrit, non confirmé |
| HDR10 converti en SDR | conversion testée, négociation non testée |
| FEC réseau | demandée à l'hôte, réparation testée par la suite IHSlib |
| Découpage AV1 et couleurs du curseur du vrai Steam | supposés |
| PyroWave, relais Valve (SDR), microphone | absents |

AV1 est à demander avec `--codec av1` tant qu'il n'est pas validé sur un vrai hôte.

## Images figées à travers un VPN

Un VPN met tout le flux dans une seule connexion. La file `fq` de Linux la limite à 100 paquets, ce qui
coupe les grosses images. Sur l'hôte (Linux), remplacer `eth0` par sa carte réseau :
`sudo tc qdisc replace dev eth0 root fq flow_limit 2000` (jusqu'au redémarrage).

## Tests

```sh
cmake -S . -B build -DNATIFLINK_FAKE_HOST=ON && cmake --build build
tests/run.sh build fichier.ivf [canaux] [perte toutes les n images] [options]
```

`-DNATIFLINK_PROTOCOL_TESTS=ON` compile la suite d'IHSlib. Cinq de ses tests exigent SDL2
et ne compilent pas ici.

## Licence

GPL-3.0 ou ultérieure ; le code de `third_party` garde sa licence.
Projet indépendant, sans lien avec Valve. Steam et Steam Link sont des marques de Valve Corporation.

## Origine

- `third_party/ihslib` : [IHSlib](https://github.com/mariotaku/ihslib), variante
  [kxn/ihslib](https://github.com/kxn/ihslib), LGPL-3. Ajouts : OpenSSL, AV1, HDR,
  espaces de couleur, fréquence d'image dans la demande.
- `third_party/protobuf-c` : protobuf-c 1.5.2, BSD.
- Messages : [SteamDatabase/Protobufs](https://github.com/SteamDatabase/Protobufs).
